# The sounds of the fire, worked out from noise: a jet of flame, a burst, the gun of the tank, a rocket's burst and the hiss
# of sparks. `uv run --with numpy --with scipy python effects.py` writes them to assets/audio.
import wave
from pathlib import Path

import numpy as np
from scipy.signal import butter, sosfilt, sosfiltfilt

OUT = Path(__file__).resolve().parents[2] / "assets/audio"
RATE = 44100
random = np.random.default_rng(4)


def noise(seconds):
    return random.normal(0, 1, int(seconds * RATE))


def low(sound, hertz, order=2):
    return sosfilt(butter(order, hertz, "low", fs=RATE, output="sos"), sound)


def band(sound, bottom, top):
    return sosfilt(butter(2, [bottom, top], "band", fs=RATE, output="sos"), sound)


def slow(seconds, hertz):
    """A random line from 0 to 1 that changes about `hertz` times a second."""
    line = sosfiltfilt(butter(2, hertz, "low", fs=RATE, output="sos"), noise(seconds + 1))[RATE // 2:][:int(seconds * RATE)]
    line -= line.min()
    return line / line.max()


def fades(seconds, rise, hold, fall):
    t = np.arange(int(seconds * RATE)) / RATE
    return np.minimum(t / rise, 1) ** 0.7 * np.exp(-np.maximum(0, t - hold) / fall)


def save(name, sound, peak=0.85):
    sound = np.tanh(sound / np.abs(sound).max() * 1.4)
    tail = min(len(sound), 2000)
    sound[-tail:] *= np.linspace(1, 0, tail)
    data = (sound / np.abs(sound).max() * peak * 32767).astype("<i2")
    with wave.open(str(OUT / f"{name}.wav"), "wb") as file:
        file.setparams((1, 2, RATE, len(data), "NONE", ""))
        file.writeframes(data.tobytes())
    print(name, f"{len(data) / RATE:.2f} s")


def flame():
    # Gas catches with a thump and roars, torn by its own whirls.
    s = 1.3
    t = np.arange(int(s * RATE)) / RATE
    roar = low(noise(s), 420) * 3.2 + band(noise(s), 500, 1700) * 0.55 * slow(s, 22)
    thump = np.sin(2 * np.pi * (46 * t + 40 * (1 - np.exp(-t * 18)) / 18)) * np.exp(-t * 11) * 2.4
    save("flame", roar * (0.45 + 0.55 * slow(s, 13)) * fades(s, 0.05, 0.38, 0.22) + thump * 0.5)


def burst():
    s = 2.2
    t = np.arange(int(s * RATE)) / RATE
    crack = noise(s) * np.exp(-t * 60) * 0.9
    body = low(noise(s), 190, 3) * 9 * np.exp(-t * 4.2)
    thump = np.sin(2 * np.pi * (34 * t + 70 * (1 - np.exp(-t * 22)) / 22)) * np.exp(-t * 6) * 3.2
    roll = low(noise(s), 520) * 2.0 * slow(s, 9) * np.exp(-t * 2.4)
    save("burst", crack + body + thump + roll)


def cannon():
    s = 2.8
    t = np.arange(int(s * RATE)) / RATE
    crack = band(noise(s), 700, 5000) * np.exp(-t * 34) * 2.2
    thump = np.sin(2 * np.pi * (29 * t + 95 * (1 - np.exp(-t * 26)) / 26)) * np.exp(-t * 4.2) * 4.6
    body = low(noise(s), 150, 3) * 13 * np.exp(-t * 2.8)
    ring = sum(np.sin(2 * np.pi * h * t) * np.exp(-t * d) for h, d in ((212, 9), (347, 12), (561, 16))) * 0.22
    save("cannon", crack + thump + body + ring)


def rocket():
    # A thud far up, and stars that crackle after it.
    s = 2.6
    t = np.arange(int(s * RATE)) / RATE
    thud = low(noise(s), 260, 2) * 5 * np.exp(-t * 9)
    sound = thud
    for _ in range(150):
        at = int((0.18 + random.exponential(0.45)) * RATE)
        long_ = 420
        if at + long_ < len(sound):
            sound[at:at + long_] += band(noise(long_ / RATE + 0.001), 1500, 7000)[:long_] * np.exp(-np.arange(long_) / 70) * random.uniform(0.3, 1.0)
    save("rocket", sound, 0.7)


def sparks():
    s = 2.2
    hiss = band(noise(s), 2600, 9500) * (0.35 + 0.65 * slow(s, 30))
    crackle = band(noise(s) * (random.uniform(0, 1, int(s * RATE)) > 0.996), 1500, 8000) * 9
    save("sparks", (hiss + crackle) * fades(s, 0.06, 1.7, 0.16), 0.5)


for make in (flame, burst, cannon, rocket, sparks):
    make()
