"""Writes the music of the demo's show and its waveform for the timeline.

    uv run --with numpy --with scipy source/music/overture.py

`assets/audio/overture.mp3` is made here from nothing but sums of sines and noise, by the score
below: 96 beats a minute, first beat at 0.625 s, 36 bars. `libraries/FireworkShow/Tracks.luau`
gets a loudness for every tenth of a second. Another track goes in with `--track NAME FILE BPM
FIRST_BEAT`, which reads a WAV or MP3 already in `assets/audio`.
"""
import subprocess, sys
from pathlib import Path
import numpy as np
from scipy.signal import fftconvolve, butter, sosfilt

HERE = Path(__file__).resolve().parents[2]
RATE, BPM, FIRST = 44100, 96, 0.625
BEAT = 60 / BPM
BAR = 4 * BEAT
LONG = FIRST + 36 * BAR + 4.5
rng = np.random.default_rng(719)
left, right = np.zeros(int(LONG * RATE)), np.zeros(int(LONG * RATE))
wet = np.zeros_like(left)


def pitch(name):
    steps = {"C": 0, "D": 2, "E": 4, "F": 5, "G": 7, "A": 9, "B": 11}
    note = steps[name[0]] + (1 if "#" in name else -1 if "b" in name else 0)
    return 440 * 2 ** ((note + 12 * (int(name[-1]) + 1) - 69) / 12)


def put(sound, beat, loud, pan=0.0, room=0.3):
    at = int((FIRST + beat * BEAT) * RATE)
    sound = sound[: max(len(left) - at, 0)] * loud
    left[at : at + len(sound)] += sound * np.sqrt((1 - pan) / 2)
    right[at : at + len(sound)] += sound * np.sqrt((1 + pan) / 2)
    wet[at : at + len(sound)] += sound * room


def clock(seconds):
    return np.arange(int(seconds * RATE)) / RATE


def swell(t, attack, seconds, release):
    return np.minimum(t / attack, 1) * np.clip((seconds + release - t) / release, 0, 1)


def strings(hz, seconds, bright=1.0):
    """A section: seven players a little out of tune, each a saw with its top taken off."""
    t = clock(seconds + 0.7)
    out = np.zeros_like(t)
    for _ in range(7):
        tune = hz * 2 ** (rng.normal(0, 5) / 1200)
        phase = 2 * np.pi * tune * t + 0.10 * np.sin(2 * np.pi * rng.uniform(4.6, 5.6) * t + rng.uniform(0, 6)) * np.minimum(t, 1) + rng.uniform(0, 6)
        for k in range(1, 15):
            if k * hz < 9000:
                out += np.sin(k * phase) / k * np.exp(-k * hz / (2300 * bright))
    return out / 7 * swell(t, 0.13, seconds, 0.6)


def horn(hz, seconds):
    t = clock(seconds + 0.4)
    push = np.minimum(t / 0.09, 1) * (0.75 + 0.25 * np.exp(-t * 3))
    out = sum(np.sin(2 * np.pi * k * hz * t + 0.02 * np.sin(2 * np.pi * 5 * t)) * np.exp(-(k - 1) * (0.75 - 0.3 * push)) for k in range(1, 9))
    return out * push * np.clip((seconds + 0.35 - t) / 0.35, 0, 1)


def bell(hz, seconds=2.2):
    t = clock(seconds)
    parts = ((1, 1, 1.6), (2.0, 0.5, 2.4), (3.01, 0.28, 3.6), (4.2, 0.16, 5.5), (5.43, 0.1, 8))
    return sum(a * np.sin(2 * np.pi * hz * r * t) * np.exp(-t * d) for r, a, d in parts) * np.minimum(t / 0.002, 1)


def low(cut, sound):
    return sosfilt(butter(2, cut, "low", fs=RATE, output="sos"), sound)


def high(cut, sound):
    return sosfilt(butter(2, cut, "high", fs=RATE, output="sos"), sound)


def drum(hz=52, seconds=1.1):
    t = clock(seconds)
    body = np.sin(2 * np.pi * (hz * t + 26 * (1 - np.exp(-t * 28)) / 28)) * np.exp(-t * 4.2)
    return body + low(900, rng.normal(0, 1, len(t))) * np.exp(-t * 34) * 0.9


def snare(seconds=0.35):
    t = clock(seconds)
    return high(900, rng.normal(0, 1, len(t))) * np.exp(-t * 17) * 0.55 + np.sin(2 * np.pi * 186 * t) * np.exp(-t * 26) * 0.6


def cymbal(seconds=3.2):
    t = clock(seconds)
    return high(4200, rng.normal(0, 1, len(t))) * np.exp(-t * 1.7) * np.minimum(t / 0.004, 1)


def rise(seconds):
    t = clock(seconds)
    return high(2500, rng.normal(0, 1, len(t))) * (t / seconds) ** 3


CHORDS = {
    "Dm": ["D3", "A3", "D4", "F4"], "Bb": ["Bb2", "F3", "Bb3", "D4"], "F": ["F2", "C4", "F3", "A3"], "C": ["C3", "G3", "C4", "E4"],
    "Gm": ["G2", "D3", "Bb3", "G4"], "A": ["A2", "E3", "A3", "C#4"], "D": ["D3", "A3", "D4", "F#4"], "G": ["G2", "D3", "B3", "G4"],
}
# Bars, their chords, and how much plays: 1 pad and bells, 2 with bass and tune, 3 with drums, 4 all.
SCORE = (
    [("Dm", 1), ("Bb", 1), ("F", 1), ("C", 1)]
    + [("Dm", 2), ("Bb", 2), ("F", 2), ("C", 2), ("Dm", 2), ("Bb", 2), ("Gm", 2), ("A", 2)]
    + [("Dm", 3), ("Bb", 3), ("F", 3), ("C", 3), ("Dm", 3), ("Bb", 3), ("Gm", 3), ("A", 3)]
    + [("Bb", 1), ("C", 1), ("Dm", 1), ("A", 1)]
    + [("Dm", 4), ("Bb", 4), ("F", 4), ("C", 4), ("Dm", 4), ("Bb", 4), ("Gm", 4), ("A", 4)]
    + [("Bb", 4), ("C", 4), ("D", 5), ("D", 0)]
)
# The tune over four bars: beat, note, beats long.
TUNE = [(0, "A4", 2), (2, "D5", 1), (3, "E5", 1), (4, "F5", 3), (7, "E5", 1), (8, "C5", 2), (10, "A4", 1), (11, "C5", 1), (12, "G4", 3), (15, "A4", 1)]
REPLY = [(0, "A4", 2), (2, "D5", 1), (3, "E5", 1), (4, "F5", 2), (6, "G5", 1), (7, "F5", 1), (8, "D5", 2), (10, "Bb4", 2), (12, "C#5", 2), (14, "E5", 2)]


def play():
    for bar, (chord, full) in enumerate(SCORE):
        at, notes = bar * 4, CHORDS[chord]
        if full == 0:
            continue
        long = 8 if full == 5 else 4
        for index, note in enumerate(notes):
            put(strings(pitch(note), long * BEAT, 0.6 + 0.15 * full), at, 0.05 + 0.012 * full, (index - 1.5) * 0.35, 0.5)
        if full != 5:
            steps = [notes[1], notes[2], notes[3], notes[2]] * 2
            for index, note in enumerate(steps):
                put(bell(pitch(note) * 2, 1.6), at + index * 0.5, 0.05 if full < 3 else 0.035, 0.5 if index % 2 else -0.5, 0.6)
        if full >= 2:
            for beat in (0, 2) if full == 2 else (0, 1.5, 2, 3.5) if full < 5 else (0,):
                put(strings(pitch(notes[0]) / (2 if pitch(notes[0]) > 90 else 1), (1.6 if full == 2 else 0.5) * BEAT, 0.5), at + beat, 0.16, 0, 0.15)
        if full >= 3:
            for beat in (0, 2, 2.5) if full == 3 else (0, 1.5, 2, 2.75) if full == 4 else (0,):
                put(drum(), at + beat, 0.34, 0, 0.2)
            if full < 5:
                for beat in (1, 3):
                    put(snare(), at + beat, 0.17, 0.1, 0.35)
        if full == 5 or (full >= 3 and bar % 4 == 0):
            put(cymbal(), at, 0.10 if full < 5 else 0.16, -0.2, 0.4)
        if bar in (11, 23, 33):
            put(rise(2 * BEAT), at + 2, 0.12, 0, 0.5)
            for index in range(8):
                put(drum(74, 0.5), at + 2 + index * 0.25, 0.06 + 0.025 * index, 0, 0.3)
    for start, tune, tone in ((4, TUNE, 1), (8, REPLY, 1), (12, TUNE, 2), (16, REPLY, 2), (24, TUNE, 3), (28, REPLY, 3)):
        for beat, note, beats in tune:
            when, long = start * 4 + beat, beats * BEAT * 0.94
            if tone == 1:
                put(strings(pitch(note), long, 1.3), when, 0.13, 0.15, 0.6)
            else:
                put(horn(pitch(note) / 2, long), when, 0.085, -0.2, 0.5)
            if tone >= 2:
                put(strings(pitch(note), long, 1.5), when, 0.10, 0.25, 0.5)
            if tone == 3:
                put(strings(pitch(note) * 2, long, 1.5), when, 0.06, -0.3, 0.6)
    for beat, note, beats in ((128, "D5", 2), (130, "F5", 2), (132, "E5", 2), (134, "G5", 2), (136, "F#5", 7)):
        put(horn(pitch(note) / 2, beats * BEAT), beat, 0.10, 0, 0.5)
        put(strings(pitch(note), beats * BEAT, 1.6), beat, 0.13, 0.1, 0.6)
    put(drum(38, 3), 136, 0.6, 0, 0.5)


def room():
    t = clock(2.8)
    sides = []
    for _ in range(2):
        tail = low(5200, rng.normal(0, 1, len(t))) * np.exp(-t * 2.3)
        sides.append(tail / np.sqrt(np.sum(tail**2)))
    return [fftconvolve(wet, side)[: len(wet)] for side in sides]


def track(name, title, file, bpm, first, samples):
    """Puts a track, or puts it anew, in `Tracks.luau`: two hex digits for each tenth of a second."""
    step = RATE // 10
    mono = np.abs(samples).max(1) if samples.ndim == 2 else np.abs(samples)
    peaks = np.array([mono[i : i + step].max() for i in range(0, len(mono), step)])
    bars = "".join(f"{int(round(255 * p)):02x}" for p in peaks / max(peaks.max(), 1e-6))
    row = f'\t{{ Id = "{name}", Name = "{title}", Sound = "demoassets/Fireworks/audio/{file}", Bpm = {bpm:g}, First = {first:g}, Seconds = {len(mono) / RATE:.2f}, Peaks = "{bars}" }},\n'
    module = HERE / "libraries/FireworkShow/Tracks.luau"
    lines = [line for line in module.read_text().splitlines(True) if f'{{ Id = "{name}"' not in line]
    lines.insert(lines.index("-- </tracks>\n") - 1, row)
    module.write_text("".join(lines))


if __name__ == "__main__":
    if len(sys.argv) > 1 and sys.argv[1] == "--track":
        name, file, bpm, first = sys.argv[2], sys.argv[3], float(sys.argv[4]), float(sys.argv[5])
        raw = subprocess.run(["ffmpeg", "-v", "error", "-i", HERE / "assets/audio" / file, "-f", "f32le", "-ac", "2", "-ar", str(RATE), "-"], check=True, capture_output=True).stdout
        track(name, name, file, bpm, first, np.frombuffer(raw, "<f4").reshape(-1, 2))
    else:
        play()
        echo = room()
        mix = np.stack([left + 0.55 * echo[0], right + 0.55 * echo[1]], 1)
        mix = np.stack([high(28, mix[:, 0]), high(28, mix[:, 1])], 1)
        mix *= 0.8 / np.percentile(np.abs(mix), 99.5)
        mix = np.tanh(mix) * 0.72
        mix[-RATE:] *= np.linspace(1, 0, RATE)[:, None] ** 2
        raw = (mix * 32767).astype("<i2").tobytes()
        subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "s16le", "-ar", str(RATE), "-ac", "2", "-i", "-", "-b:a", "160k", HERE / "assets/audio/overture.mp3"], input=raw, check=True)
        track("Overture", "Night Field Overture", "overture.mp3", BPM, FIRST, mix)
