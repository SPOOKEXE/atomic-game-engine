"""The players of the music: instruments made of sums of sines and noise, the hall they play in,
and what puts a finished track where the show finds it.

A score makes a `Band`, puts sounds on beats and calls `finish`. A track from elsewhere goes in by
itself, once its WAV or MP3 lies in `assets/audio`:

    uv run --with numpy --with scipy source/music/band.py NAME FILE BPM FIRST_BEAT

`libraries/FireworkShow/Tracks.luau` gets a loudness for every tenth of a second of it, which the
timeline draws.
"""
import subprocess, sys
from pathlib import Path
import numpy as np
from scipy.signal import fftconvolve, butter, sosfilt

HERE = Path(__file__).resolve().parents[2]
RATE = 44100
rng = np.random.default_rng(719)


class Band:
    """`bars` of four beats at `bpm`, the first beat at `first` seconds, and `tail` to ring out."""

    def __init__(self, bpm, first, bars, tail):
        self.bpm, self.first, self.beat = bpm, first, 60 / bpm
        size = int((first + bars * 4 * self.beat + tail) * RATE)
        self.left, self.right, self.wet = np.zeros(size), np.zeros(size), np.zeros(size)

    def put(self, sound, beat, loud, pan=0.0, room=0.3):
        at = int((self.first + beat * self.beat) * RATE)
        sound = sound[: max(len(self.left) - at, 0)] * loud
        self.left[at : at + len(sound)] += sound * np.sqrt((1 - pan) / 2)
        self.right[at : at + len(sound)] += sound * np.sqrt((1 + pan) / 2)
        self.wet[at : at + len(sound)] += sound * room

    def finish(self, name, title, file):
        """Adds the hall, brings it to level, writes the MP3 and its row in `Tracks.luau`."""
        t, echo = clock(2.8), []
        for _ in range(2):
            tail = low(5200, rng.normal(0, 1, len(t))) * np.exp(-t * 2.3)
            echo.append(fftconvolve(self.wet, tail / np.sqrt(np.sum(tail**2)))[: len(self.wet)])
        mix = np.stack([high(28, self.left + 0.55 * echo[0]), high(28, self.right + 0.55 * echo[1])], 1)
        mix *= 0.8 / np.percentile(np.abs(mix), 99.5)
        mix = np.tanh(mix) * 0.72
        mix[-RATE:] *= np.linspace(1, 0, RATE)[:, None] ** 2
        raw = (mix * 32767).astype("<i2").tobytes()
        subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "s16le", "-ar", str(RATE), "-ac", "2", "-i", "-", "-b:a", "160k", HERE / "assets/audio" / file], input=raw, check=True)
        track(name, title, file, self.bpm, self.first, mix)


def pitch(name):
    steps = {"C": 0, "D": 2, "E": 4, "F": 5, "G": 7, "A": 9, "B": 11}
    note = steps[name[0]] + (1 if "#" in name else -1 if "b" in name else 0)
    return 440 * 2 ** ((note + 12 * (int(name[-1]) + 1) - 69) / 12)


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


def pluck(hz, seconds=0.6):
    """Strings struck short: its high parts die first."""
    t = clock(seconds)
    return sum(np.sin(2 * np.pi * k * hz * t) / k * np.exp(-t * (5 + 2.2 * k)) for k in range(1, 9) if k * hz < 9000) * np.minimum(t / 0.003, 1)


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
    "Bm": ["B2", "F#3", "B3", "D4"], "Am": ["A2", "E3", "A3", "C4"],
}


def track(name, title, file, bpm, first, samples):
    """Puts a track, or puts it anew, in `Tracks.luau`: two hex digits for each tenth of a second."""
    step = RATE // 10
    mono = np.abs(samples).max(1) if samples.ndim == 2 else np.abs(samples)
    peaks = np.array([mono[i : i + step].max() for i in range(0, len(mono), step)])
    bars = "".join(f"{int(round(255 * p)):02x}" for p in peaks / max(peaks.max(), 1e-6))
    row = f'\t{{ Id = "{name}", Name = "{title}", Sound = "demoassets/Fireworks/audio/{file}", Bpm = {bpm:g}, First = {first:g}, Seconds = {len(mono) / RATE:.2f}, Peaks = "{bars}" }},\n'
    module = HERE / "libraries/FireworkShow/Tracks.luau"
    lines = [line for line in module.read_text().splitlines(True) if f'{{ Id = "{name}"' not in line]
    # The list ends with its brace, one line above the mark.
    lines.insert(lines.index("-- </tracks>\n") - 1, row)
    module.write_text("".join(lines))


if __name__ == "__main__":
    name, file, bpm, first = sys.argv[1], sys.argv[2], float(sys.argv[3]), float(sys.argv[4])
    raw = subprocess.run(["ffmpeg", "-v", "error", "-i", HERE / "assets/audio" / file, "-f", "f32le", "-ac", "2", "-ar", str(RATE), "-"], check=True, capture_output=True).stdout
    track(name, name, file, bpm, first, np.frombuffer(raw, "<f4").reshape(-1, 2))
