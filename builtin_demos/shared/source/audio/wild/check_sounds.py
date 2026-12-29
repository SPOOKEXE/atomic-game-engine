#!/usr/bin/env python3
"""Measures the wild sounds, draws them, and exits 1 when one clips, has a seam, beeps or lies outside its band.

usage: uv run --with numpy --with scipy --with matplotlib python builtin_demos/shared/source/audio/wild/check_sounds.py [--table] [--pictures folder] [name...]

`lufs` is the whole loop, or the loudest tenth of a second of a one-shot. `low` and `high` hold 90 % of the energy between
them. `line` is the share of the strongest 1/24 octave: near 1 is a beep. `sway` is how far a loop's level moves, 5th to
95th percentile of 0.4 s steps, in dB; too much and one hears it come round. `beat` is the strongest single rate in a
loop's level between 0.2 and 2 turns a second beside the average one. `seam` compares the step and the high notes across a
loop's ends with the largest inside it: over 1 is a click. `--table` prints the rows of README.md.
"""
import subprocess
import sys
import wave
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path

sys.dont_write_bytecode = True
import numpy as np
from scipy.signal import butter, sosfiltfilt, spectrogram

from kit import RATE, loudest, loudness, true_peak
from make_sounds import LIMIT, LOOPS, OUT, SHOTS, WORKERS

# The band the real thing keeps nine tenths of its sound in, in hertz, as wide as sources and distances make it.
BANDS = {
    "wind-leaves": (150, 13000), "wind-needles": (100, 6000), "wind-grass": (500, 15000), "wind-ridge": (40, 2500), "gust": (120, 12000),
    "surf-far": (40, 2500), "surf-wash": (150, 10000), "surf-breaker": (35, 9000), "surf-hiss": (350, 14000), "surf-pebbles": (700, 9000),
    "lake": (100, 3000), "creek-small": (200, 7000), "creek": (150, 7000), "creek-big": (100, 7000), "waterfall": (40, 10000),
    "meadow": (150, 18000), "bees": (150, 6000), "crickets": (4000, 6000), "dawn": (250, 8000), "campfire": (40, 9000), "cabin": (35, 1500),
    "chaffinch": (2000, 7500), "tit": (3000, 7500), "wren": (3500, 9000), "blackbird": (1200, 8500), "robin": (1900, 9000), "cuckoo": (450, 750),
    "woodpecker": (400, 5000), "crow": (400, 4500), "pigeon": (300, 700), "gull": (600, 6000), "owl": (600, 1100),
    "foghorn": (70, 1800), "land": (35, 3000), "wade": (150, 6000), "tree-crash": (30, 11000),
}
# These are notes in life as well.
TONES = ("cuckoo", "owl", "pigeon", "tit", "crickets", "foghorn", "blackbird")


def db(x):
    return 20 * np.log10(np.maximum(x, 1e-9))


def read(path):
    if path.suffix == ".mp3":
        raw = subprocess.run(["ffmpeg", "-v", "error", "-i", str(path), "-f", "s16le", "-ac", "1", "-"], capture_output=True, check=True).stdout
        return np.frombuffer(raw, "<i2") / 32768.0
    with wave.open(str(path)) as file:
        assert (file.getframerate(), file.getsampwidth(), file.getnchannels()) == (RATE, 2, 1), path
        return np.frombuffer(file.readframes(file.getnframes()), "<i2") / 32768.0


def measure(name, x):
    f = np.fft.rfftfreq(x.size, 1 / RATE)
    power = np.abs(np.fft.rfft(x)) ** 2
    part = np.cumsum(power) / power.sum()
    shares = np.bincount(np.floor(24 * np.log2(np.maximum(f, 20) / 20)).astype(int), power) / power.sum()
    peak, rms = db(true_peak(x)), db(np.sqrt(np.mean(x**2)))
    row = {"seconds": x.size / RATE, "peak": peak, "crest": peak - rms, "low": f[np.searchsorted(part, 0.05)], "high": f[np.searchsorted(part, 0.95)],
           "line": shares.max(), "dc": abs(x.mean())}
    if name not in LOOPS:
        row["lufs"] = loudest(x)
        row["ends"] = db(max(abs(x[0]), abs(x[-1])))
        return row
    row["lufs"] = loudness(x, True)
    level = np.array([loudness(np.roll(x, -s)[: int(0.4 * RATE)]) for s in range(0, x.size, int(0.1 * RATE))])
    row["sway"] = np.subtract(*np.percentile(level, [95, 5]))
    turns = np.abs(np.fft.rfft(np.concatenate([10 ** (level / 20)]) - np.mean(10 ** (level / 20))))
    rates = np.fft.rfftfreq(level.size, x.size / RATE / level.size)
    seen = (rates > 0.2) & (rates < 2)
    row["beat"] = turns[seen].max() / turns[seen].mean()
    turned = np.roll(x, x.size // 2)
    high = sosfiltfilt(butter(4, 6000, "high", fs=RATE, output="sos"), turned) ** 2
    frames = high[: high.size // 240 * 240].reshape(-1, 240).mean(axis=1)
    row["seam"] = max(abs(x[0] - x[-1]) / np.abs(np.diff(x)).max(), high[x.size // 2 - 120 : x.size // 2 + 120].mean() / frames[10:-10].max())
    return row


def faults(name, row):
    kind = name if name in BANDS else name.rsplit("-", 1)[0]
    found = []
    if row["peak"] > -0.4:
        found.append(f"peak {row['peak']:.1f} dB")
    if row["dc"] > 0.002:
        found.append("an offset")
    if kind in BANDS and not (BANDS[kind][0] <= row["low"] and row["high"] <= BANDS[kind][1]):
        found.append(f"band {row['low']:.0f} to {row['high']:.0f} Hz, wanted {BANDS[kind]}")
    if row["line"] > 0.3 and kind not in TONES:
        found.append(f"a line with {row['line']:.0%} of the sound")
    if row.get("seam", 0) > 1:
        found.append(f"seam {row['seam']:.2f}")
    if row.get("ends", -99) > -50:
        found.append(f"ends at {row['ends']:.0f} dB")
    return found


def draw(sounds, path):
    import matplotlib

    matplotlib.use("Agg")
    import matplotlib.pyplot as plt

    columns = 3
    rows = -(-len(sounds) // columns)
    figure, axes = plt.subplots(rows, columns, figsize=(18, 3.3 * rows), squeeze=False)
    for axis in axes.ravel()[len(sounds) :]:
        axis.set_visible(False)
    for axis, (name, x) in zip(axes.ravel(), sounds.items()):
        size = 2048 if x.size > 3 * RATE else 512
        f, t, s = spectrogram(x, RATE, nperseg=size, noverlap=size - max(size // 8, x.size // 1200))
        level = 10 * np.log10(s + 1e-14)
        axis.pcolormesh(t, f[1:], level[1:], vmin=level.max() - 65, vmax=level.max(), cmap="magma", rasterized=True)
        axis.set(yscale="log", ylim=(50, 20000), title=name)
        over = axis.twinx()
        over.plot(np.arange(x.size) / RATE, x, lw=0.3, color="white", alpha=0.45)
        over.set(ylim=(-1, 5), yticks=[])
    figure.tight_layout()
    figure.savefig(path, dpi=60)
    plt.close(figure)


def main():
    arguments = sys.argv[1:]
    table = "--table" in arguments and not arguments.remove("--table")
    pictures = None
    if "--pictures" in arguments:
        at = arguments.index("--pictures")
        pictures = Path(arguments[at + 1])
        pictures.mkdir(parents=True, exist_ok=True)
        del arguments[at : at + 2]
    paths = {p.stem: p for p in sorted(OUT.iterdir()) if p.suffix in (".wav", ".mp3")}
    bad = [f"{name}: missing" for name in LOOPS | SHOTS if name not in paths] + [f"{name}: nothing makes it" for name in paths if name not in LOOPS | SHOTS]
    names = [n for n in LOOPS | SHOTS if n in paths and (not arguments or any(n == a or n.startswith(a + "-") for a in arguments))]
    with ProcessPoolExecutor(WORKERS) as pool:
        sounds = dict(zip(names, pool.map(read, [paths[n] for n in names])))
        rows = dict(zip(names, pool.map(measure, names, sounds.values())))
        if pictures:
            sheets = [names[at : at + 12] for at in range(0, len(names), 12)]
            list(pool.map(draw, [{n: sounds[n] for n in sheet} for sheet in sheets], [pictures / f"sheet-{i:02}.png" for i in range(1, len(sheets) + 1)]))
    for name, row in rows.items():
        bad += [f"{name}: {fault}" for fault in faults(name, row)]
        if not table:
            print(f"{name:20}", " ".join(f"{key} {value:.3g}" for key, value in row.items()))
    if table:
        kinds = {}
        for name in names:
            kinds.setdefault(name if name in LOOPS or name == "foghorn" else name.rsplit("-", 1)[0], []).append(rows[name])
        for kind, all_ in kinds.items():
            span = lambda key: (min(r[key] for r in all_), max(r[key] for r in all_))
            seconds, lufs, peak = span("seconds"), span("lufs"), span("peak")
            text = lambda pair, form: form.format(pair[0]) if form.format(pair[0]) == form.format(pair[1]) else f"{form.format(pair[0])} to {form.format(pair[1])}"
            print(f"| `{kind}` | {len(all_)} | {text(seconds, '{:.1f}')} | {text(lufs, '{:.0f}')} | {text(peak, '{:.0f}')} | {span('low')[0]:.0f} to {span('high')[1]:.0f} |")
    total = sum(p.stat().st_size for p in paths.values())
    if total > LIMIT:
        bad.append("the pack is over 20 MB")
    print(f"{len(paths)} files, {total / 1e6:.2f} MB", file=sys.stderr)
    for line in bad:
        print("BAD", line, file=sys.stderr)
    sys.exit(bool(bad))


if __name__ == "__main__":
    main()
