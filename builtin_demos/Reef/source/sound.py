"""Makes the sounds of the reef from nothing: uv run --with numpy --with scipy python source/sound.py

Every loop is made in the frequency domain or on a circle, so its end runs into its beginning without a seam.
"""

import pathlib

import numpy as np
from scipy.io import wavfile

OUT = pathlib.Path(__file__).resolve().parent.parent / "assets" / "audio"
chance = np.random.default_rng(11)


def save(name, rate, sound, peak):
    """Writes one file of 16 bits, `peak` of full scale loud, with a grain of noise in place of steps."""
    sound = sound / np.max(np.abs(sound)) * peak * 32767
    sound = sound + chance.triangular(-1, 0, 1, sound.shape)
    wavfile.write(OUT / f"{name}.wav", rate, np.clip(np.round(sound), -32767, 32767).astype(np.int16))
    print(f"{name:12} {len(sound) / rate:5.1f} s  {(OUT / f'{name}.wav').stat().st_size // 1024} KB")


def noise(rate, seconds, shape):
    """Noise that repeats without a seam. `shape` is how loud each frequency is."""
    count = int(rate * seconds)
    freq = np.fft.rfftfreq(count, 1 / rate)
    tone = np.fft.irfft(np.exp(2j * np.pi * chance.random(len(freq))) * shape(np.maximum(freq, 1.0)), count)
    return tone / np.std(tone)


def slow(rate, seconds, parts):
    """A line that wanders between 0 and 1 and comes back to where it began."""
    t = np.arange(int(rate * seconds)) / seconds / rate
    line = sum(np.sin(2 * np.pi * (n * t + chance.random())) / np.sqrt(n) for n in parts)
    return (line - line.min()) / (line.max() - line.min())


def band(freq, low, high, steep=2):
    return 1 / np.sqrt(1 + (low / freq) ** (2 * steep)) / np.sqrt(1 + (freq / high) ** (2 * steep))


def add(sound, at, piece):
    """Lays a piece on a loop, round its end."""
    sound[(at + np.arange(len(piece))) % len(sound)] += piece


def deep():
    """The room under water: a low pressure in the ears with slow water in it."""
    rate, seconds = 8000, 20
    low = noise(rate, seconds, lambda f: band(f, 28, 95) / f**0.4)
    body = noise(rate, seconds, lambda f: band(f, 120, 420, 1.5) / f**0.6)
    hiss = noise(rate, seconds, lambda f: band(f, 700, 2600, 1) / f**0.8)
    sound = low * (0.75 + 0.25 * slow(rate, seconds, (1, 2, 3)))
    sound += 0.85 * body * (0.45 + 0.55 * slow(rate, seconds, (2, 3, 5, 7))) + 0.16 * hiss
    save("deep", rate, sound, 0.7)


def crackle():
    """Snapping shrimps, as a reef has by the thousand: many far off, and a few close by."""
    rate, seconds = 22050, 12
    count = rate * seconds
    left = np.zeros((count, 2))
    for _ in range(4500):
        # Most are far and dull, for water between takes the high tones.
        near = chance.random() ** 9
        size = int(rate * 0.004)
        t = np.arange(size) / rate
        tone = chance.uniform(2200, 5200) * (0.8 + 0.9 * near)
        fall = chance.uniform(1400, 3600)
        snap = np.sin(2 * np.pi * tone * t + chance.random() * 6) * np.exp(-t * fall)
        snap += 0.6 * chance.normal(size=size) * np.exp(-t * fall * 1.6)
        loud = 0.012 + 0.5 * near
        side = chance.random()
        at = int(chance.random() * count)
        for ear, share in enumerate((np.sqrt(1 - side), np.sqrt(side))):
            # The ear further off hears it a moment later.
            add(left[:, ear], at + int(ear * (0.5 - side) * 0.0004 * rate), snap * loud * share)
            if near > 0.2:
                add(left[:, ear], at + int(rate * chance.uniform(0.006, 0.02)), snap * loud * share * 0.25)
    bed = np.stack([noise(rate, seconds, lambda f: band(f, 2500, 7000, 1.5) / f**0.5) for _ in range(2)], 1)
    # Close ones are held back, or nobody would hear the thousand behind them.
    save("crackle", rate, np.tanh((left + 0.0035 * bed) * 22), 0.8)


def swell():
    """Waves that go over far above: each comes up slowly, breathes out and leaves."""
    rate, seconds = 8000, 24
    count = rate * seconds
    t = np.arange(count) / rate
    sound = np.zeros((count, 2))
    for ear in range(2):
        wide = noise(rate, seconds, lambda f: band(f, 70, 330, 1.4) / f**0.5)
        bright = noise(rate, seconds, lambda f: band(f, 350, 1500, 1.2) / f**0.7)
        for at, long, loud in ((3.5, 2.4, 1.0), (10.6, 2.9, 0.75), (17.0, 2.1, 0.95), (21.8, 1.7, 0.5)):
            off = (t - at - ear * 0.35 + seconds / 2) % seconds - seconds / 2
            rise = np.where(off < 0, np.exp(-((off / long) ** 2)), np.exp(-((off / (long * 1.35)) ** 2)))
            sound[:, ear] += loud * (wide * rise + 0.28 * bright * rise**2.2)
        sound[:, ear] += 0.07 * wide
    save("swell", rate, sound, 0.75)


def drop(rate, tone, long, rise):
    """One bubble: a tone that rises as it nears the surface, and dies."""
    t = np.arange(int(rate * long * 6)) / rate
    phase = 2 * np.pi * tone * (t + rise * t * t * 0.5)
    return np.sin(phase) * np.exp(-t / long) * np.minimum(t * 900, 1)


def bubbles(name, seconds, count, low, high, falls):
    """Bubbles by the size of each, small ones high. With `falls` they come thick at first and then few."""
    rate = 22050
    sound = np.zeros((int(rate * seconds), 2))
    for _ in range(count):
        tone = low * (high / low) ** chance.random()
        at = chance.random() ** (2.4 if falls else 1.0) * (seconds - (1.0 if falls else 0.0))
        loud = (low / tone) ** 0.55 * chance.uniform(0.3, 1)
        side = chance.uniform(0.25, 0.75)
        piece = drop(rate, tone, 9.0 / tone + 0.004, chance.uniform(1.5, 7)) * loud
        for ear, share in enumerate((np.sqrt(1 - side), np.sqrt(side))):
            add(sound[:, ear], int(at * rate), piece * share)
    if falls:
        rush = noise(rate, seconds, lambda f: band(f, 160, 900, 1.5) / f**0.5)
        t = np.arange(len(sound)) / rate
        sound += (0.9 * rush * np.exp(-t * 1.5) * np.minimum(t * 14, 1))[:, None]
        sound *= np.minimum((seconds - t) * 2, 1)[:, None]
    save(name, rate, sound, 0.8 if falls else 0.5)


def whoosh(name, seconds, middle, low, high, body):
    """Water that something large pushes aside: it swells, sinks in tone as the thing goes by, and trails off."""
    rate = 22050
    count = int(rate * seconds)
    t = np.arange(count) / rate
    sound = np.zeros((count, 2))
    steps = np.geomspace(low, high, 9)
    for ear in range(2):
        late = t - middle - (ear - 0.5) * 0.12
        hump = np.where(late < 0, np.exp(-((late / (middle * 0.42)) ** 2)), np.exp(-late / ((seconds - middle) * 0.24)))
        # Loudest tone at each moment, high before it passes and low after.
        goes = np.log(high / low) * (0.72 - 0.42 * np.tanh(late * 2.2))
        for step in steps:
            part = noise(rate, seconds, lambda f: band(f, step / 1.25, step * 1.25, 2))
            sound[:, ear] += part * np.exp(-(((np.log(step / low) - goes) / 0.55) ** 2)) * hump
        sound[:, ear] += body * noise(rate, seconds, lambda f: band(f, 30, 85)) * hump**1.6
    sound *= (np.minimum(t * 6, 1) * np.minimum((seconds - t) * 3, 1))[:, None]
    save(name, rate, sound, 0.85)


def pad():
    """A chord so soft that it is more a colour of the water than music: open fifths over D, no third for long."""
    rate, seconds = 8000, 32
    count = rate * seconds
    t = np.arange(count) / rate
    sound = np.zeros((count, 2))
    # Tone, how loud, which part of the loop it is there for.
    voices = (
        (36.71, 0.22, 0.0, 9), (73.42, 0.62, 0.0, 9), (110.0, 0.7, 0.08, 0.52), (146.83, 0.6, 0.3, 0.6),
        (164.81, 0.34, 0.55, 0.42), (220.0, 0.36, 0.72, 0.46), (246.94, 0.20, 0.22, 0.3), (293.66, 0.17, 0.92, 0.34),
        (329.63, 0.12, 0.45, 0.26), (440.0, 0.07, 0.68, 0.24),
    )
    for tone, loud, middle, wide in voices:
        for ear in range(2):
            # Whole turns in the loop, so that no voice jumps where it closes. Three of each beat slowly.
            for off in (-1, 0, 2):
                turns = round(tone * seconds) + off * (1 if tone < 100 else 2)
                off_ = (t / seconds - middle + 0.5) % 1 - 0.5
                there = 1.0 if wide > 1 else np.cos(np.clip(off_ / wide, -0.5, 0.5) * np.pi) ** 2
                shake = 0.006 * np.sin(2 * np.pi * (3 + ear) * t / seconds + tone)
                sound[:, ear] += loud / 3 * there * np.sin(2 * np.pi * turns * t / seconds + shake * tone + chance.random() * 6.28)
    air = np.stack([noise(rate, seconds, lambda f: band(f, 290, 600, 2) / f**0.5) for _ in range(2)], 1)
    save("pad", rate, sound + 0.03 * air * (0.3 + slow(rate, seconds, (1, 2, 3)))[:, None], 0.6)


OUT.mkdir(parents=True, exist_ok=True)
deep()
crackle()
swell()
bubbles("bubbles", 10, 120, 380, 2100, False)
bubbles("plunge", 5, 420, 170, 1700, True)
bubbles("breath", 3, 130, 240, 1300, True)
whoosh("shark", 4.5, 2.0, 60, 620, 1.1)
whoosh("manta", 7.0, 3.2, 45, 380, 1.5)
pad()
