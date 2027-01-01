"""Makes every sound of Bellbreaker from sines and noise. Run: uv run --with numpy source/sounds.py"""

import pathlib
import wave

import numpy as np

RATE = 44100
OUT = pathlib.Path(__file__).resolve().parent.parent / "assets" / "audio"
rng = np.random.default_rng(7)


def clock(seconds):
    return np.arange(int(seconds * RATE)) / RATE


def band(seconds, low, high):
    """Noise between two frequencies, its loudest sample at 1."""
    count = int(seconds * RATE)
    spectrum = np.fft.rfft(rng.standard_normal(count))
    hertz = np.fft.rfftfreq(count, 1 / RATE)
    spectrum *= np.clip((hertz - low * 0.7) / (low * 0.3 + 1), 0, 1) * np.clip((high * 1.4 - hertz) / (high * 0.4), 0, 1)
    sound = np.fft.irfft(spectrum, count)
    return sound / np.abs(sound).max()


def fall(t, seconds):
    return np.exp(-t / seconds)


def swell(t, rise, end, out):
    return np.clip(t / rise, 0, 1) * np.clip((end - t) / out, 0, 1)


def thump(t, start, stop, drop):
    """A drum: a sine that falls from one pitch to another."""
    return np.sin(2 * np.pi * np.cumsum(stop + (start - stop) * fall(t, drop)) / RATE)


def ring(t, root, partials):
    """Struck metal: partials of (ratio, loudness, seconds), each beating a little with its twin."""
    sound = np.zeros_like(t)
    for ratio, loud, seconds in partials:
        hertz = root * ratio
        sound += loud * fall(t, seconds) * (np.sin(2 * np.pi * hertz * t) + 0.6 * np.sin(2 * np.pi * hertz * 1.0025 * t + 1))
    return sound


# The partials of a church bell: hum, prime, tierce, quint, nominal and above.
BELL = [(0.5, 0.9, 5.0), (1, 0.8, 3.2), (1.2, 0.7, 2.6), (1.5, 0.35, 1.8), (2, 0.8, 1.6), (2.67, 0.35, 0.8), (3.0, 0.3, 0.6), (4.1, 0.25, 0.35), (5.4, 0.2, 0.2)]


def save(name, sound, loud=0.85):
    edge = min(400, len(sound) // 4)
    sound = np.tanh(sound / np.abs(sound).max() * 1.4)
    sound[-edge:] *= np.linspace(1, 0, edge)
    sound = sound / np.abs(sound).max() * loud
    with wave.open(str(OUT / f"{name}.wav"), "wb") as file:
        file.setnchannels(1)
        file.setsampwidth(2)
        file.setframerate(RATE)
        file.writeframes((sound * 32767).astype("<i2").tobytes())


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    t = clock(7)
    save("bell", ring(t, 196, BELL) + 0.5 * band(7, 800, 5000) * fall(t, 0.02))
    t = clock(1.3)
    save("clash", ring(t, 520, [(1, 0.7, 0.35), (1.48, 0.6, 0.28), (2.09, 0.6, 0.2), (2.9, 0.4, 0.14), (4.3, 0.3, 0.08)]) + 1.3 * band(1.3, 300, 7000) * fall(t, 0.05) + 1.6 * thump(t, 210, 60, 0.04) * fall(t, 0.13))
    t = clock(2.4)
    save("boom", 1.8 * thump(t, 130, 34, 0.09) * fall(t, 0.5) + band(2.4, 40, 900) * fall(t, 0.38) + 0.6 * band(2.4, 900, 6000) * fall(t, 0.07))
    t = clock(1.1)
    save("step", 1.6 * thump(t, 85, 32, 0.06) * fall(t, 0.22) + 0.6 * band(1.1, 50, 500) * fall(t, 0.2))
    t = clock(0.9)
    save("whoosh", band(0.9, 250, 2200) * np.sin(np.pi * t / 0.9) ** 3)
    t = clock(2.2)
    growl = np.sign(np.sin(2 * np.pi * np.cumsum(52 + 16 * np.sin(np.pi * t / 2.2) + 5 * np.sin(2 * np.pi * 11 * t)) / RATE))
    save("roar", (0.5 * growl * (0.6 + 0.4 * band(2.2, 8, 40)) + 1.1 * band(2.2, 70, 800)) * swell(t, 0.3, 2.2, 0.9))
    t = clock(2.6)
    save("fire", (band(2.6, 120, 2600) * (0.75 + 0.25 * band(2.6, 4, 18)) + 0.5 * band(2.6, 30, 120)) * swell(t, 0.12, 2.6, 0.5))
    t = clock(2.2)
    glass = 0.7 * band(2.2, 2500, 12000) * fall(t, 0.09)
    for _ in range(46):
        at, pitch = rng.exponential(0.35), rng.uniform(1800, 7000)
        late = np.clip(t - at, 0, None)
        glass += (t > at) * rng.uniform(0.1, 0.4) * np.sin(2 * np.pi * pitch * late) * fall(late, rng.uniform(0.03, 0.14))
    save("shatter", glass)
    # Under the whole film: a low fifth, wind, and drums that start with the first blow and stop for the bell.
    t = clock(48)
    bed = 0.22 * sum(np.sin(2 * np.pi * hertz * t + 0.6 * np.sin(0.31 * t + hertz)) for hertz in (49, 73.5, 98.2, 116.5)) * (1 - 0.9 * np.clip((t - 33) / 0.4, 0, 1))
    bed += 0.20 * band(48, 150, 700) * (0.6 + 0.4 * np.sin(0.5 * t) * np.sin(0.23 * t + 1))
    bed += 0.16 * sum(np.sin(2 * np.pi * hertz * t) for hertz in (98, 146.8, 196, 246.9, 293.7)) * np.clip((t - 39.5) / 3, 0, 1)
    beat = 60 / 152 / 2
    accents = [1, 0, 0.45, 0.7, 0, 0.45, 0.9, 0.3]
    for index in range(int((32.8 - 15.3) / beat)):
        at, loud = 15.3 + index * beat, accents[index % 8]
        # The drums hold their breath while she is inside the glass and before she leaps.
        if loud == 0 or 27.2 < at < 28.3 or 31.5 < at < 32.3:
            continue
        first = int(at * RATE)
        hit = clock(0.5)
        bed[first : first + len(hit)] += 0.8 * loud * thump(hit, 150 if index % 8 else 110, 52, 0.05) * fall(hit, 0.14)
    bed *= np.clip(t / 1.5, 0, 1) * np.clip((48 - t) / 1.5, 0, 1)
    save("drone", bed, 0.7)


main()
