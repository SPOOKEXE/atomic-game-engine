#!/usr/bin/env python3
"""Measures the sounds beside it and draws them. Exits 1 when a file clips, a loop has a seam or the pack is too big.

usage: uv run --with numpy --with scipy --with matplotlib python builtin_demos/IceThrone/source/audio/check_sounds.py <folder for pictures> [name...]

`seam` is the step across a loop's ends beside the largest step inside the file (under 1 is no click); `seam hf` is the
energy above 6 kHz in the 5 ms round the seam beside the loudest such 5 ms elsewhere. `ends` is the level of a one-shot's
first and last sample. `line` is the share of the energy in the strongest 1/24 octave: near 1 is a beep.
"""
import sys
import wave
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np
from scipy.signal import butter, resample_poly, sosfiltfilt, spectrogram

HERE = Path(__file__).resolve().parents[2] / "assets/audio"
LOOPS = ("air-hall", "air-throne", "wind-door", "crystal-hum", "brazier")


def db(x):
    return 20 * np.log10(np.maximum(x, 1e-9))


def read(path):
    with wave.open(str(path)) as file:
        assert (file.getframerate(), file.getsampwidth()) == (48000, 2), path
        data = np.frombuffer(file.readframes(file.getnframes()), "<i2").reshape(-1, file.getnchannels())
    return data / 32768.0


def weighted(x):
    from scipy.signal import sosfilt
    return sosfilt([[1.53512485958697, -2.69169618940638, 1.19839281085285, 1, -1.69065929318241, 0.73248077421585],
                    [1, -2, 1, 1, -1.99004745483398, 0.99007225036621]], x)


def measure(name, x):
    loop = name in LOOPS
    padded = np.concatenate([x[-64:], x, x[:64]]) if loop else np.concatenate([np.zeros(64), x, np.zeros(64)])
    peak, rms = np.abs(resample_poly(padded, 4, 1)).max(), np.sqrt(np.mean(x**2))
    y = weighted(np.concatenate([x, x]))[x.size :] if loop else weighted(x)
    f = np.fft.rfftfreq(x.size, 1 / 48000)
    power = np.abs(np.fft.rfft(x)) ** 2
    slots = np.floor(24 * np.log2(np.maximum(f, 20) / 20)).astype(int)
    shares = np.bincount(slots, power) / power.sum()
    row = {"seconds": x.size / 48000, "peak": db(peak), "rms": db(rms), "lufs": -0.691 + 10 * np.log10(np.mean(y**2) + 1e-12),
           "crest": db(peak) - db(rms), "centre": (f * power).sum() / power.sum(), "line": shares.max(), "dc": abs(x.mean())}
    if loop:
        row["seam"] = abs(x[0] - x[-1]) / np.abs(np.diff(x)).max()
        turned = np.roll(x, x.size // 2)
        high = sosfiltfilt(butter(4, 6000, "high", fs=48000, output="sos"), turned) ** 2
        frames = high[: high.size // 240 * 240].reshape(-1, 240).mean(axis=1)
        middle = high[x.size // 2 - 120 : x.size // 2 + 120].mean()
        row["seam_hf"] = middle / frames[10:-10].max()
        short = np.sqrt((weighted(np.concatenate([x, x]))[x.size :] ** 2)[: x.size // 4800 * 4800].reshape(-1, 4800).mean(axis=1))
        row["sway"] = np.ptp(db(short))
    else:
        row["ends"] = db(max(abs(x[0]), abs(x[-1])))
    return row


def draw(names, sounds, path):
    rows = (len(names) + 1) // 2
    figure, axes = plt.subplots(2 * rows, 2, figsize=(15, 4.4 * rows), squeeze=False, gridspec_kw={"height_ratios": [1, 3] * rows})
    for axis in axes.ravel():
        axis.set_visible(False)
    for i, name in enumerate(names):
        x = sounds[name]
        shape, picture = axes[2 * (i // 2), i % 2], axes[2 * (i // 2) + 1, i % 2]
        shape.set_visible(True), picture.set_visible(True)
        shape.plot(np.arange(x.size) / 48000, x, lw=0.4)
        shape.set(xlim=(0, x.size / 48000), ylim=(-0.75, 0.75), title=name)
        size = 4096 if x.size > 100000 else 1024
        f, t, s = spectrogram(x, 48000, nperseg=size, noverlap=size - max(size // 8, x.size // 1500))
        level = 10 * np.log10(s + 1e-16)
        picture.pcolormesh(t, f, level, vmin=level.max() - 85, vmax=level.max(), shading="auto", cmap="magma")
        picture.set(yscale="log", ylim=(40, 20000))
    figure.tight_layout()
    figure.savefig(path, dpi=62)
    plt.close(figure)


def main():
    out = Path(sys.argv[1])
    out.mkdir(parents=True, exist_ok=True)
    names = sys.argv[2:] or sorted(path.stem for path in HERE.glob("*.wav"))
    sounds, faults = {}, []
    print(f"{'name':17}{'s':>7}{'kB':>7}{'peak':>7}{'rms':>7}{'LUFS':>7}{'crest':>6}{'centre':>8}{'line':>6}  seams or ends")
    for name in names:
        x = read(HERE / f"{name}.wav")
        assert x.shape[1] == 1, f"{name} is not mono"
        sounds[name] = x = x[:, 0]
        r = measure(name, x)
        last = f"seam {r['seam']:.2f}, hf {r['seam_hf']:.2f}, sway {r['sway']:.1f} dB" if name in LOOPS else f"ends {r['ends']:.0f} dB"
        size = (HERE / f"{name}.wav").stat().st_size / 1000
        print(f"{name:17}{r['seconds']:7.2f}{size:7.0f}{r['peak']:7.1f}{r['rms']:7.1f}{r['lufs']:7.1f}{r['crest']:6.1f}{r['centre']:8.0f}{r['line']:6.2f}  {last}")
        if r["peak"] > -2.9 or r["dc"] > 0.002:
            faults.append(f"{name}: peak {r['peak']:.2f} dB, dc {r['dc']:.4f}")
        if name in LOOPS and (r["seam"] > 1 or r["seam_hf"] > 1 or abs(r["lufs"] + 24) > 0.2):
            faults.append(f"{name}: seam {r['seam']:.2f}, hf {r['seam_hf']:.2f}, {r['lufs']:.1f} LUFS")
        if name not in LOOPS and r["ends"] > -60:
            faults.append(f"{name}: ends at {r['ends']:.0f} dB")
    total = sum(path.stat().st_size for path in HERE.glob("*.wav"))
    print(f"{len(list(HERE.glob('*.wav')))} files, {total / 1e6:.2f} MB")
    if total >= 9e6:
        faults.append("over 9 MB")
    for start in range(0, len(names), 6):
        draw(names[start : start + 6], sounds, out / f"sheet-{start // 6 + 1}.png")
    print("\n".join(faults) or "no faults")
    sys.exit(bool(faults))


main()
