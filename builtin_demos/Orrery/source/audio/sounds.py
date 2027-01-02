# /// script
# dependencies = ["numpy", "scipy"]
# ///
"""The sounds of the spells, made from noise and sine waves alone.

    uv run builtin_demos/Orrery/source/audio/sounds.py
"""
from pathlib import Path

import numpy as np
from scipy.io import wavfile
from scipy.signal import butter, fftconvolve, sosfilt

OUT = Path(__file__).resolve().parents[2] / "assets/audio"
RATE = 44100
rng = np.random.default_rng(9)


def clock(long):
    return np.arange(int(long * RATE)) / RATE


def noise(long):
    return rng.standard_normal(int(long * RATE))


def band(x, low, high):
    """Only what lies between two pitches; `low` 0 or `high` None leaves that side open."""
    if low and high:
        return sosfilt(butter(2, [low, high], "band", fs=RATE, output="sos"), x)
    return sosfilt(butter(2, low or high, "high" if low else "low", fs=RATE, output="sos"), x)


def sweep(x, pitch, wide=1.6):
    """Noise through a band that moves: `pitch` in hertz for each sample. Blends fixed bands an octave third apart."""
    centres = 40 * 2 ** (np.arange(0, 27) / 3)
    place = np.log2(np.clip(pitch, 41, 15500) / 40) * 3
    out = np.zeros_like(x)
    for index, centre in enumerate(centres):
        share = np.clip(1 - np.abs(place - index) / wide, 0, 1)
        if share.any():
            out += band(x, centre / 1.16, min(centre * 1.16, 20000)) * share
    return out


def tone(pitch, long=None):
    """A sine whose pitch may move."""
    pitch = np.full(int(long * RATE), pitch) if long else pitch
    return np.sin(2 * np.pi * np.cumsum(pitch) / RATE)


def curve(t, *keys):
    """A line through time, value, time, value ..."""
    return np.interp(t, keys[0::2], keys[1::2])


def hall(x, long=2.0, share=0.35, dark=4200):
    """The stone ring and the open sky answer."""
    t = clock(long)
    tail = band(noise(long), 120, dark) * np.exp(-t * 6.9 / long)
    tail /= np.sqrt((tail**2).sum())
    wet = fftconvolve(x, tail)
    return np.pad(x, (0, len(wet) - len(x))) * (1 - share * 0.4) + wet * share


def bell(pitch, long, bright=1.0):
    t = clock(long)
    parts = ((1, 1, 1), (2.0, 0.5, 1.4), (2.76, 0.42 * bright, 2.0), (5.40, 0.25 * bright, 3.2), (8.93, 0.13 * bright, 5))
    return sum(tone(pitch * r, long) * a * np.exp(-t * d * 4 / long) for r, a, d in parts) * curve(t, 0, 0, 0.002, 1, long, 1)


def lay(long, *pieces):
    """Puts pieces, each (when, loudness, sound), in one."""
    out = np.zeros(int(long * RATE))
    for when, loud, sound in pieces:
        at = int(when * RATE)
        sound = sound[: max(len(out) - at, 0)]
        out[at : at + len(sound)] += sound * loud
    return out


def save(name, x, loud=0.85, close=0.05):
    """Trims the silent end, closes it softly and writes it."""
    x = band(np.tanh(x / np.abs(x).max() * 1.4), 25, None)
    heard = np.flatnonzero(np.abs(x) > 0.004 * np.abs(x).max())
    x = x[: heard[-1] + 1]
    n = min(int(close * RATE), len(x))
    x[-n:] *= np.linspace(1, 0, n)
    wavfile.write(OUT / f"{name}.wav", RATE, (x / np.abs(x).max() * loud * 32767).astype(np.int16))
    print(f"{name:10} {len(x) / RATE:5.2f} s")


def chime():
    save("chime", hall(lay(3, (0, 1, bell(1318, 2.6)), (0.09, 0.7, bell(1976, 2.2)), (0.2, 0.5, bell(2637, 1.8))), 2.4, 0.5, 9000), 0.6)


def shimmer():
    scale = 880 * 2 ** (np.array([0, 2, 4, 7, 9, 12, 14, 16, 19, 21, 24]) / 12)
    grains = [(when, 0.5 * np.sin(np.pi * min(when / 2.4, 1)) + 0.1, bell(rng.choice(scale), rng.uniform(0.5, 1.4), 0.5)) for when in np.sort(rng.uniform(0, 2.4, 46))]
    t = clock(3.4)
    air = band(noise(3.4), 5000, 12000) * curve(t, 0, 0, 1.2, 0.10, 3.4, 0)
    save("shimmer", hall(lay(3.6, *grains, (0, 1, air)), 2.6, 0.55, 9000), 0.6)


def charge():
    t = clock(2.6)
    rise = 70 * 2 ** (t * 0.9)
    hum = sum(tone(rise * r) * a for r, a in ((1, 1), (1.5, 0.5), (2.01, 0.45), (3.02, 0.25)))
    beat = 0.65 + 0.35 * np.sin(2 * np.pi * np.cumsum(5 + t * 7) / RATE)
    wind = sweep(noise(2.6), 260 * 2 ** (t * 1.7)) * 1.6
    save("charge", hall((hum * beat * 0.6 + wind) * curve(t, 0, 0, 2.2, 1, 2.5, 0.9, 2.6, 0), 1.2, 0.3), 0.75)


def launch():
    t = clock(1.6)
    rush = sweep(noise(1.6), curve(t, 0, 500, 0.10, 3800, 1.6, 260)) * np.exp(-t * 3.0) * curve(t, 0, 0, 0.03, 1, 1.6, 1)
    drop = tone(40 + 170 * np.exp(-t * 11)) * np.exp(-t * 4.5)
    save("launch", hall(rush * 1.6 + drop * 1.1, 1.8, 0.4))


def impact():
    t = clock(2.6)
    thud = tone(31 + 95 * np.exp(-t * 16)) * np.exp(-t * 2.8) * 1.5
    crack = band(noise(2.6), 900, 7000) * np.exp(-t * 28) * 0.9
    body = band(noise(2.6), 60, 700) * np.exp(-t * 4.2) * 0.9
    rubble = lay(2.6, *[(when, rng.uniform(0.05, 0.28), band(noise(0.09), 500, 3200) * np.exp(-clock(0.09) * 60)) for when in rng.exponential(0.6, 60) + 0.15 if when < 2.4])
    save("impact", hall(thud + crack + body + rubble, 2.8, 0.4, 2600), 0.95)


def knock():
    t = clock(0.5)
    wood = sum(tone(f, 0.5) * a * np.exp(-t * d) for f, a, d in ((196, 1, 22), (418, 0.6, 34), (910, 0.35, 60)))
    tick = band(noise(0.5), 1800, 6000) * np.exp(-t * 160) * 0.7
    low = tone(48 + 50 * np.exp(-t * 30)) * np.exp(-t * 9)
    save("knock", hall(wood + tick + low, 2.2, 0.45, 3000), 0.8)


def rumble():
    t = clock(4)
    roll = band(noise(4), 28, 110) * (0.6 + 0.4 * band(noise(4), 0, 4) / 0.02).clip(0.2, 1.6)
    grit = band(noise(4), 200, 900) * 0.10 * (noise(4) > 1.2)
    save("rumble", (roll + band(grit, 150, 1500)) * curve(t, 0, 0, 0.5, 1, 2.6, 0.8, 4, 0), 0.8)


def tide():
    t = clock(4.6)
    swell = curve(t, 0, 0, 1.4, 1, 3.0, 0.8, 4.6, 0)
    body = sweep(noise(4.6), 180 * 2 ** (2.4 * np.sin(np.clip(t / 3.2, 0, 1) * np.pi) ** 2), 2.4)
    foam = band(noise(4.6), 2400, 9000) * (0.5 + 0.5 * np.sin(t * 9 + 2 * np.sin(t * 3.1))) * 0.16
    save("tide", hall((body * 1.4 + foam) * swell, 1.8, 0.3))


def drops(long, count, low, high, late=0.0):
    pieces = []
    for when in rng.uniform(late, long - 0.2, count):
        t = clock(rng.uniform(0.03, 0.10))
        pitch = rng.uniform(low, high)
        pieces.append((when, rng.uniform(0.1, 0.5), tone(pitch * (1 + 5 * t)) * np.exp(-t * 55) * curve(t, 0, 0, 0.003, 1, 1, 1)))
    return lay(long, *pieces)


def water():
    t = clock(2.8)
    run = band(noise(2.8), 350, 2200) * (0.6 + 0.4 * np.sin(t * 13 + 3 * np.sin(t * 4)))
    save("water", hall((run * 0.5 + drops(2.8, 90, 420, 1500)) * curve(t, 0, 0, 0.3, 1, 2, 0.8, 2.8, 0), 1.4, 0.3), 0.65)


def splash():
    t = clock(2.6)
    slap = band(noise(2.6), 180, 5200) * (np.exp(-t * 7) + 0.25 * np.exp(-t * 1.8)) * curve(t, 0, 0, 0.012, 1, 2.6, 1)
    low = tone(38 + 60 * np.exp(-t * 9)) * np.exp(-t * 5)
    save("splash", hall(slap + low * 0.8 + drops(2.6, 130, 500, 2400, 0.25) * np.exp(-t * 1.0), 1.8, 0.35), 0.9)


def fire(long, dark, licks):
    """Burning: a low roar that flutters, and pops."""
    flutter = 0.65 + band(noise(long), 0, licks) * (60 / np.sqrt(licks))
    pops = lay(long, *[(when, rng.uniform(0.2, 0.9), band(noise(0.02), 1500, 8000) * np.exp(-clock(0.02) * 260)) for when in rng.uniform(0, long - 0.1, int(long * 14))])
    return band(noise(long), 50, dark) * flutter.clip(0.1, 1.7) + pops * 0.4


def flame():
    t = clock(1.8)
    save("flame", hall(fire(1.8, 900, 16) * curve(t, 0, 0, 0.10, 1.2, 0.5, 0.7, 1.8, 0), 1.0, 0.25), 0.7)


def roar():
    t = clock(4.4)
    burst = tone(30 + 60 * np.exp(-t * 8)) * np.exp(-t * 2.4) * 0.9
    save("roar", hall(fire(4.4, 620, 12) * curve(t, 0, 0.2, 0.14, 1.4, 2.8, 0.9, 4.4, 0) + burst, 2.0, 0.35, 2600), 0.95)


def breath():
    t = clock(1.5)
    save("breath", hall(sweep(noise(1.5), curve(t, 0, 700, 0.6, 1900, 1.5, 500), 2.4) * np.sin(np.pi * np.clip(t / 1.5, 0, 1)) ** 1.4, 1.2, 0.25), 0.45)


def thunder():
    t = clock(5)
    clap = band(noise(5), 400, 9000) * np.exp(-t * 20) + 0.6 * band(noise(5), 250, 4000) * np.exp(-np.abs(t - 0.11) * 34)
    roll = band(noise(5), 28, 190) * (0.55 + band(noise(5), 0, 5) * 40).clip(0.1, 1.8) * curve(t, 0, 1.2, 0.4, 1.4, 2, 0.7, 5, 0)
    save("thunder", hall(clap * 1.2 + roll * 1.5, 3.2, 0.4, 1800), 0.98)


def crackle():
    t = clock(1.1)
    arcs = lay(1.1, *[(when, rng.uniform(0.3, 1), band(noise(0.03), 1400, 11000) * np.exp(-clock(0.03) * rng.uniform(90, 300))) for when in rng.beta(1, 2.2, 80) * 1.0])
    buzz = np.sign(tone(100, 1.1)) * band(noise(1.1), 900, 6000) * 0.16
    save("crackle", hall(arcs + buzz * np.exp(-t * 4), 1.0, 0.25, 7000), 0.7)


def grow():
    t = clock(0.9)
    creak = lay(0.9, *[(when, 0.6, bell(rng.uniform(1900, 4600), 0.16, 1.4)) for when in np.sort(rng.uniform(0, 0.55, 16))])
    save("grow", hall(creak + band(noise(0.9), 3000, 9000) * np.exp(-t * 9) * 0.3, 1.2, 0.4, 9000), 0.55)


def shatter():
    shards = [(when, rng.uniform(0.15, 0.8), bell(rng.uniform(1500, 7200), rng.uniform(0.12, 0.7), 1.5)) for when in rng.exponential(0.32, 150) if when < 2]
    t = clock(2.8)
    save("shatter", hall(lay(2.8, *shards) + band(noise(2.8), 2200, 12000) * np.exp(-t * 14) * 1.6 + tone(45 + 70 * np.exp(-t * 14)) * np.exp(-t * 6), 2.2, 0.4, 9000), 0.85)


def void():
    """Everything is drawn in: a sound that runs backward, then a depth that hangs."""
    t = clock(5)
    back = band(noise(5), 90, 2600) * np.where(t < 1.1, np.exp((t - 1.1) * 4.5), np.exp(-(t - 1.1) * 26))
    deep = (tone(36, 5) + 0.7 * tone(36.7, 5) + 0.35 * tone(54.3, 5) + 0.18 * tone(109 + 4 * np.sin(t * 1.7))) * curve(t, 0, 0, 1.1, 1, 3.4, 0.8, 5, 0)
    save("void", hall(back * 1.2 + deep * 0.7, 3.0, 0.4, 1600), 0.95)


def wings():
    """Thousands of small wings: soft beats that never fall together."""
    t = clock(4)
    out = np.zeros_like(t)
    for _ in range(6):
        rate = rng.uniform(8, 19)
        beat = np.clip(np.sin(2 * np.pi * (rate * t + rng.uniform()) + 1.5 * np.sin(t * rng.uniform(1, 3))), 0, 1) ** 8
        out += band(noise(4), rng.uniform(500, 1200), rng.uniform(2600, 6000)) * beat * (0.6 + 0.4 * np.sin(t * rng.uniform(0.8, 2.4) + rng.uniform(0, 6)))
    save("wings", hall(out * curve(t, 0, 0, 0.7, 1, 2.8, 0.8, 4, 0), 1.6, 0.3, 7000), 0.55)


def pad(pitches, long, open_):
    """Many slightly false voices on each pitch, dull at first and clearer as `open_` rises."""
    t = clock(long)
    out = np.zeros_like(t)
    for pitch in pitches:
        for _ in range(4):
            wave = tone(pitch * (1 + rng.normal(0, 0.0025)) * (1 + 0.002 * np.sin(t * rng.uniform(2, 5) + rng.uniform(0, 6))))
            out += wave + 0.45 * open_ * np.sin(2 * np.arcsin(np.clip(wave, -1, 1))) + 0.25 * open_**2 * wave**3
    return out / len(pitches) / 4


def daybreak():
    """The sun comes up: a low blow, and a chord that opens over it."""
    long = 8.5
    t = clock(long)
    chord = pad([73.4, 110, 146.8, 220, 293.7, 370, 440, 587.3], long, curve(t, 0, 0.1, 2.2, 1, long, 0.3))
    gleam = lay(long, *[(when, 0.12, bell(p, 3.0, 0.6)) for when, p in zip(np.linspace(0.5, 3.4, 9), 587.3 * 2 ** (np.array([0, 4, 7, 12, 16, 12, 19, 16, 24]) / 12))])
    blow = tone(36 + 50 * np.exp(-t * 9)) * np.exp(-t * 1.6)
    save("daybreak", hall(chord * curve(t, 0, 0, 1.4, 1, 5, 0.8, long, 0) * 1.6 + gleam + blow * 0.8, 3.4, 0.45, 7000), 0.85, 0.5)


def night():
    """What is heard while nothing happens: wind over the summit. Its end runs into its start."""
    long, over = 16.0, 3.0
    t = clock(long + over)
    gusts = 0.55 + 0.25 * np.sin(2 * np.pi * t / 8 + 1) + 0.2 * np.sin(2 * np.pi * t / 5.333)
    wind = sweep(noise(long + over), 230 * 2 ** (1.3 * gusts), 3) * gusts + 0.10 * band(noise(long + over), 1200, 3000) * gusts**3
    n, k = int(long * RATE), int(over * RATE)
    fade = np.linspace(0, 1, k)
    loop = wind[k : k + n].copy()
    loop[-k:] = loop[-k:] * np.sqrt(1 - fade) + wind[:k] * np.sqrt(fade)
    wavfile.write(OUT / "night.wav", RATE, (loop / np.abs(loop).max() * 0.6 * 32767).astype(np.int16))


if __name__ == "__main__":
    OUT.mkdir(parents=True, exist_ok=True)
    for make in (chime, shimmer, charge, launch, impact, knock, rumble, tide, water, splash, flame, roar, breath, thunder, crackle, grow, shatter, void, wings, daybreak, night):
        make()
