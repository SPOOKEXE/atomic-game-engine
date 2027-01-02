# Writes the song sheet: what the show knows of a song. `python sheet.py STEMS SONG.mp3 OUT.luau` for the song that
# `make.py` made, and `python sheet.py ANY.mp3 OUT.luau "Title" "Artist"` for a song of your own, which it listens to.
#
# For your own song: put the file in assets/audio, run this with OUT in libraries/ConcertSongs, and start the demo with the
# attribute Song set to the name of that module. Only numpy, scipy and ffmpeg.
import json
import subprocess
import sys
from pathlib import Path

import numpy as np
from scipy.ndimage import gaussian_filter1d, maximum_filter1d
from scipy.signal import find_peaks

RATE = 22050
HOP = 220  # about a hundredth of a second
LEVELS = 20  # loudness marks in a second


def listen(path):
    raw = subprocess.run(["ffmpeg", "-v", "error", "-i", str(path), "-f", "f32le", "-ac", "1", "-ar", str(RATE), "-"], capture_output=True, check=True)
    return np.frombuffer(raw.stdout, "<f4")


def bands(sound):
    """Loudness of four bands in steps of HOP: drum skins, body, voice, cymbals."""
    size = 1024
    count = (len(sound) - size) // HOP
    window = np.hanning(size)
    hertz = np.fft.rfftfreq(size, 1 / RATE)
    edges = [(30, 130), (130, 600), (600, 3200), (3200, 10000)]
    out = np.zeros((4, count))
    for first in range(0, count, 4096):
        at = np.arange(first, min(count, first + 4096))
        frames = sound[at[:, None] * HOP + np.arange(size)] * window
        power = np.abs(np.fft.rfft(frames, axis=1)) ** 2
        for k, (low, high) in enumerate(edges):
            out[k, at] = power[:, (hertz >= low) & (hertz < high)].sum(1)
    return np.sqrt(out)


def rises(level):
    """How much louder a band gets from one step to the next."""
    logs = np.log1p(level / (level.mean() + 1e-9) * 6)
    rise = np.maximum(0, np.diff(logs, prepend=logs[0]))
    return rise / (rise.std() + 1e-9)


def tempo(onset):
    """Beats a minute and the second of the first beat: the comb of even teeth that the rises fit best."""
    step = HOP / RATE
    count = len(onset)
    smooth = gaussian_filter1d(onset, 1.5)
    best = (-1, 120.0)
    turned = np.fft.rfft(smooth - smooth.mean(), 2 * count)
    same = np.fft.irfft(np.abs(turned) ** 2)[:count]
    for bpm in np.arange(72, 180, 0.25):
        period = 60 / bpm / step
        marks = np.arange(1, 9) * period
        score = np.interp(marks, np.arange(count), same).sum() * np.exp(-0.5 * (np.log2(bpm / 122) / 0.7) ** 2)
        best = max(best, (score, bpm))
    at = np.arange(count) * step

    def comb(bpm, first):
        teeth = np.arange(first, at[-1], 60 / bpm)
        return np.interp(teeth, at, smooth).mean()

    found = max((comb(bpm, first), bpm, first) for bpm in best[1] + np.arange(-0.4, 0.41, 0.02) for first in np.arange(0, 60 / bpm, 0.012))
    return found[1], found[2]


def hits(onset, least, apart=0.09):
    peaks, _ = find_peaks(onset, height=least, distance=int(apart * RATE / HOP))
    return peaks * HOP / RATE + 0.012


def parts(level, bpm, first, seconds):
    """Cuts the song where its loudness changes for long, in steps of four bars, and names each part for the show."""
    bar = 240 / bpm
    bars = max(8, int((seconds - first) / bar))
    at = lambda b: int((first + b * bar) * RATE / HOP)
    total = np.log(level.sum(0) + 1e-6)
    loud = np.array([total[at(b):max(at(b) + 1, at(b + 1))].mean() for b in range(bars)])
    loud = (loud - np.percentile(loud, 5)) / max(np.percentile(loud, 95) - np.percentile(loud, 5), 1e-6)
    blocks = [loud[b:b + 4].mean() for b in range(0, bars, 4)]
    steps = np.digitize(blocks, [np.percentile(blocks, 25), np.percentile(blocks, 65)])
    out, begin = [], 0
    for k in range(1, len(blocks) + 1):
        if k == len(blocks) or steps[k] != steps[begin] or (k - begin) * 4 >= 16:
            out.append([int(steps[begin]), begin * 4, min(bars, k * 4) - begin * 4])
            begin = k
    named, seen = [], 0
    for index, (step, start, count) in enumerate(out):
        after = out[index + 1][0] if index + 1 < len(out) else -1
        if index == 0:
            kind = "Intro" if step < 2 else "Riff"
        elif index == len(out) - 1:
            kind = "Outro"
        elif step == 0:
            kind = "Break"
        elif step == 1:
            kind = "Build" if after == 2 and count <= 8 else "Verse"
        else:
            seen += 1
            kind = "Riff" if seen % 3 == 1 else ("Solo" if seen % 5 == 0 else "Chorus")
        named.append([kind, kind, start, count])
    # The last loud part is the one with everything.
    for part in reversed(named):
        if part[1] in ("Chorus", "Riff"):
            part[0], part[1] = "Finale", "Finale"
            break
    return named


def marks(values):
    """Numbers from 0 to 1 as letters, one each: `0` for nought to `o` for one."""
    return "".join(chr(48 + int(round(float(np.clip(v, 0, 1)) * 63))) for v in values)


def loudness(level, seconds):
    whole = np.sqrt((level ** 2).sum(0))
    at = np.arange(int(seconds * LEVELS)) / LEVELS * RATE / HOP
    even = np.interp(at, np.arange(len(whole)), maximum_filter1d(gaussian_filter1d(whole, 2), 5))
    return even / np.percentile(even, 97)


def times(values):
    return "{ " + ", ".join(f"{v:.3f}".rstrip("0").rstrip(".") for v in values) + " }"


def write(out, *, title, artist, sound, seconds, bpm, first, sections, drums, strokes, tune, lines, level, voice):
    text = ["--!strict", "-- A song sheet: what the show knows of the song. Made by source/song/sheet.py. Seconds, unless it says beats or bars.", "",
            "return {", f"\tTitle = {json.dumps(title)},", f"\tArtist = {json.dumps(artist)},", f"\tSound = {json.dumps(sound)},",
            f"\tSeconds = {seconds:.2f},", f"\tBpm = {bpm:g},", "\t-- The second of the first beat.", f"\tFirst = {first:.3f},",
            "\t-- Name, what it is to the show, first bar and how many bars of four beats.", "\tSections = {"]
    text += [f"\t\t{{ {json.dumps(name)}, {json.dumps(kind)}, {begin}, {count} }}," for name, kind, begin, count in sections]
    text += ["\t},", "\tDrums = {"] + [f"\t\t{name} = {times(values)}," for name, values in drums.items()] + ["\t},"]
    text += ["\t-- Strokes of the rhythm guitars.", f"\tStrokes = {times(strokes)},"]
    text += ["\t-- The leading guitar: second, seconds long, midi note, one after another.", f"\tTune = {times(tune)},"]
    text += ["\t-- What is sung: who (Lead, All, Gang or Crowd), the words, and the sounds of the mouth with their seconds.", "\tLines = {"]
    for how, words, mouth in lines:
        text.append(f"\t\t{{ How = {json.dumps(how)}, Words = {json.dumps(words)}, At = {times([m[0] for m in mouth])}, "
                    f"Sounds = {json.dumps(chr(32).join(m[1] for m in mouth), ensure_ascii=False)} }},")
    text += ["\t},", f"\t-- Loudness of the whole and of the voice, {LEVELS} marks a second, `0` for nought to `o` for one.",
             f"\tLevel = {json.dumps(marks(level))},", f"\tVoice = {json.dumps(marks(voice))},", "}", ""]
    Path(out).parent.mkdir(parents=True, exist_ok=True)
    Path(out).write_text("\n".join(text), encoding="utf-8")
    print(f"{out}: {bpm:g} beats a minute from {first:.3f} s, {len(sections)} parts, {sum(map(len, drums.values()))} drum strokes")


def ours(stems, song, out):
    """The sheet of the song `make.py` made, from its notes."""
    import band
    import score
    sound = listen(song)
    seconds = 96 * score.BAR + score.TAIL
    drums = {}
    for beat, what, _ in band.drum_hits():
        drums.setdefault(what.capitalize(), []).append(beat * score.BEAT)
    strokes = [(bar * 4 + beat) * score.BEAT for bar in range(96) for beat, _, _ in band._strokes(bar)]
    tune = score.notes(score.HOOK, score.START["Fanfare"]) + score.notes(score.HOOK[4:], score.START["Return"])
    tune += score.notes(score.SOLO_LINES, score.START["Solo"])
    tune += [(b, l, n + score.LIFT) for b, l, n in score.notes(score.HOOK, score.START["Last chorus"] + 8)]
    tune = [number for b, l, n in sorted(tune) for number in (b * score.BEAT, l * score.BEAT, n)]
    lines = []
    for name in ("lead", "gang"):
        for _, how, words, mouth in json.load(open(f"{stems}/{name}.json")):
            lines.append((how, words, mouth))
    lines.sort(key=lambda item: item[2][0][0])
    voice = np.abs(np.load(f"{stems}/lead.npy", mmap_mode="r")).max(0)
    step = 44100 // LEVELS
    voice = voice[: len(voice) // step * step].reshape(-1, step).max(1)
    write(out, title="Hold Till Morning", artist="Atomic Legion", sound="demoassets/Concert/audio/hold-till-morning.mp3", seconds=seconds,
          bpm=score.BPM, first=0, sections=score.SECTIONS, drums=drums, strokes=strokes, tune=tune, lines=lines,
          level=loudness(bands(sound), seconds), voice=voice / np.percentile(voice, 98))


def theirs(song, out, title, artist):
    """The sheet of any song, by ear."""
    sound = listen(song)
    seconds = len(sound) / RATE
    level = bands(sound)
    skin, body, voice, plate = (rises(band_) for band_ in level)
    bpm, first = tempo(skin + 0.7 * body + 0.5 * plate)
    # Bars begin on the beat of every four where the deep drums are strongest.
    beat = 60 / bpm
    at = np.arange(len(skin)) * HOP / RATE
    strong = [np.interp(np.arange(first + k * beat, seconds, 4 * beat), at, gaussian_filter1d(skin, 2)).mean() for k in range(4)]
    first += beat * int(np.argmax(strong))
    kicks = hits(skin, 2.0, 0.1)
    snares = [t for t in hits(0.6 * voice + 0.8 * plate, 2.2, 0.16)]
    crash = hits(maximum_filter1d(plate, 3), 5.0, 1.2)
    middle = gaussian_filter1d(level[2], 4) / (level.sum(0) + 1e-9)
    steps = np.arange(int(seconds * LEVELS)) / LEVELS * RATE / HOP
    write(out, title=title, artist=artist, sound=f"demoassets/Concert/audio/{Path(song).name}", seconds=seconds, bpm=round(bpm, 3), first=first,
          sections=parts(level, bpm, first, seconds), drums={"Kick": kicks, "Snare": snares, "Crash": crash}, strokes=hits(body, 1.6, 0.1),
          tune=[], lines=[], level=loudness(level, seconds), voice=np.interp(steps, np.arange(len(middle)), middle / np.percentile(middle, 95)))


if __name__ == "__main__":
    if Path(sys.argv[1]).is_dir():
        ours(*sys.argv[1:4])
    else:
        theirs(sys.argv[1], sys.argv[2], *(sys.argv[3:5] or [Path(sys.argv[1]).stem]), *([""] if len(sys.argv) < 5 else []))
