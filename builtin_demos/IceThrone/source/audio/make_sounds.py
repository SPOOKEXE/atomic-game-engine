#!/usr/bin/env python3
"""Makes every sound of the ice palace from numbers: no samples, no downloads, the same bytes each run.

usage: uv run --with numpy --with scipy python builtin_demos/IceThrone/source/audio/make_sounds.py [name...]

Ice and glass are banks of plate and bar modes struck by short noisy contacts. Cracks run through a plate in which
high notes travel faster than low ones, which gives ice its falling chirp. Wind is noise under slow moving filters.
The room is a made reverb: first echoes of a 30 x 18 x 38 m box, then noise that dies away faster at the top.
Loops are made on a circle (their filters and echoes wrap round), so they have no seam to hide.
Lengths are held down by the 9 MB the pack may take; raise SECONDS to hear longer tails.
"""
import sys
import wave
import zlib
from pathlib import Path

import numpy as np
from scipy.signal import butter, fftconvolve, resample_poly, sosfilt

RATE = 48000
OUT = Path(__file__).resolve().parents[2] / "assets/audio"
PEAK = 10 ** (-3 / 20)
LOOP_LOUDNESS = -24.0  # LUFS of every loop, so the mix lives in Sound.luau alone

SECONDS = {
    "air-hall": 30, "air-throne": 30, "wind-door": 5, "crystal-hum": 3, "brazier": 3,
    "ice-creak-1": 1.0, "ice-creak-2": 1.1, "ice-creak-3": 1.25, "ice-creak-4": 1.05,
    "ice-crack-1": 0.7, "ice-crack-2": 0.75, "ice-crack-3": 0.85,
    "crystal-chime-1": 1.35, "crystal-chime-2": 1.3, "crystal-chime-3": 1.3,
    "crystal-chime-4": 1.25, "crystal-chime-5": 1.2, "crystal-chime-6": 1.15,
    "rune-wake": 1.35, "cast-rise": 1.15, "cast-burst": 1.4, "freeze-spread": 1.15,
}
SECONDS |= {f"shard-fly-{i}": 0.28 for i in (1, 2, 3)}
SECONDS |= {f"step-ice-{i}": 0.22 for i in range(1, 7)}
SECONDS |= {f"step-carpet-{i}": 0.17 for i in range(1, 5)}
SECONDS |= {f"cloth-{i}": 0.26 for i in (1, 2, 3)}


# ---- building blocks -------------------------------------------------------------------------------------------------

def count(seconds):
    return int(round(seconds * RATE))


def times(n):
    return np.arange(n) / RATE


def bump(f, middle, octaves):
    """A smooth band round a frequency, its width in octaves."""
    return np.exp(-0.5 * (np.log2(np.maximum(f, 1.0) / middle) / (octaves / 2)) ** 2)


def line(f, middle, hertz):
    return np.exp(-0.5 * ((f - middle) / hertz) ** 2)


def circle_noise(rng, n, shape):
    """Noise of a given spectrum that repeats after n samples without a seam."""
    f = np.fft.rfftfreq(n, 1 / RATE)
    spectrum = rng.normal(size=f.size) + 1j * rng.normal(size=f.size)
    x = np.fft.irfft(spectrum * shape(f), n)
    return x / np.sqrt(np.mean(x**2))


def slow(rng, n, low, high, fastest, tilt=0.8):
    """A smooth random curve from low to high that ends where it began; `fastest` is its most turns a file,
    and the greater the tilt the more the slow turns lead."""
    turn = 2 * np.pi * np.arange(n) / n
    x = sum(rng.normal() / k**tilt * np.sin(k * turn + rng.uniform(0, 2 * np.pi)) for k in range(1, fastest + 1))
    return low + (high - low) * (x - x.min()) / (x.max() - x.min())


def moving_noise(rng, n, shape, hop=480, circle=True):
    """Noise whose spectrum moves: shape(where 0..1, frequencies) for each short frame, laid over the last."""
    size = 4 * hop
    f = np.fft.rfftfreq(size, 1 / RATE)
    window = np.hanning(size + 1)[:size]
    out = np.zeros(n + size)
    for start in range(0, n, hop):
        spectrum = (rng.normal(size=f.size) + 1j * rng.normal(size=f.size)) * shape(start / n, f)
        out[start : start + size] += np.fft.irfft(spectrum, size) * window
    if circle:
        out[:size] += out[n : n + size]
    return out[:n] / np.sqrt(np.mean(out[:n] ** 2))


def ring(n, freqs, amps, t60s, phases=0.0):
    """Struck modes: each a sine that dies by 60 dB in its own time."""
    t = times(n)[:, None]
    freqs, amps, t60s = np.atleast_1d(freqs), np.atleast_1d(amps), np.atleast_1d(t60s)
    return (amps * np.sin(2 * np.pi * freqs * t + phases) * np.exp(-6.91 * t / t60s)).sum(axis=1)


def slab(rng, lowest, highest, limit=60):
    """Modes of a rectangular ice plate, as loud as the struck point lets each one be."""
    long, wide = 1.0, rng.uniform(1.25, 1.7)
    x, y = rng.uniform(0.15, 0.85, 2)
    m, k = np.meshgrid(np.arange(1, 30), np.arange(1, 30))
    freqs = lowest * (m**2 / long + k**2 * wide) / (1 / long + wide) * rng.normal(1, 0.012, m.shape)
    amps = np.sin(np.pi * m * x) * np.sin(np.pi * k * y) / (freqs / lowest) ** 0.35
    keep = np.flatnonzero(freqs.ravel() < highest)
    keep = keep[np.argsort(-np.abs(amps.ravel()[keep]))][:limit]
    return freqs.ravel()[keep], amps.ravel()[keep]


def plate_travel(x, delay_at_1k):
    """Runs a sound through a wide thin plate: low notes come later, as the square root of their frequency."""
    n = 2 * x.size
    f = np.fft.rfftfreq(n, 1 / RATE)
    d = delay_at_1k * np.sqrt(1000)
    g = np.maximum(f, 60)
    phase = -4 * np.pi * d * (np.sqrt(g) - np.sqrt(60)) + 2 * np.pi * f * d / np.sqrt(RATE / 2)
    return np.fft.irfft(np.fft.rfft(x, n) * np.exp(1j * phase), n)[: x.size]


def contact(rng, seconds, bright):
    """A short rough touch: noise under a fast curve, dull or bright."""
    n = max(count(seconds), 8)
    t = np.arange(n) / n
    x = rng.normal(size=n) * np.sin(np.pi * np.minimum(t * 6, 1) / 2) * np.exp(-5 * t)
    x = np.concatenate([x, np.zeros(256)])
    return sosfilt(butter(2, min(bright, 20000), fs=RATE, output="sos"), x) + 0.0


def band(x, low, high, order=2):
    if low:
        x = sosfilt(butter(order, low, "high", fs=RATE, output="sos"), x)
    return sosfilt(butter(order, high, fs=RATE, output="sos"), x) if high else x


def put(out, x, at, gain=1.0):
    at = int(at)
    if at < out.size:
        out[at : at + x.size] += gain * x[: out.size - at]


def grains(rng, n, moments, low, high, t60, gains):
    """Many tiny breaks of ice, each two or three short high modes."""
    out = np.zeros(n)
    for at, gain in zip(moments, gains):
        size = count(min(3 * t60, 0.12))
        base = np.exp(rng.uniform(np.log(low), np.log(high)))
        freqs = base * np.array([1, rng.uniform(1.4, 1.9), rng.uniform(2.2, 3.1)])
        freqs = np.minimum(freqs, 17000)
        x = ring(size, freqs, rng.uniform(0.3, 1, 3) * [1, 0.7, 0.4], t60 * (base / freqs) ** 0.6, rng.uniform(0, 6.28, 3))
        x[:24] *= np.linspace(0, 1, 24)
        put(out, x, at * RATE, gain)
    return out


# ---- the room --------------------------------------------------------------------------------------------------------

DECAY_HZ = [63, 125, 250, 500, 1000, 2000, 4000, 8000, 16000]
DECAY_T60 = [5.6, 5.4, 5.1, 4.7, 4.1, 3.2, 2.1, 1.1, 0.5]


def room(seed="room", seconds=6.0, near=0.0):
    """The answer of the hall to one clap, without the clap itself. A steady note between 300 Hz and 4 kHz leaves it
    as loud as it came in, and the lowest notes are held back, as a hall this size would otherwise drown every step."""
    rng = np.random.default_rng(zlib.crc32(seed.encode()))
    n = count(seconds)
    f = np.fft.rfftfreq(n, 1 / RATE)
    t = times(n)
    tail = np.zeros(n)
    for middle, t60 in zip(DECAY_HZ, DECAY_T60):
        noise = np.fft.irfft(np.fft.rfft(rng.normal(size=n)) * bump(f, middle, 1.0), n)
        tail += noise * np.exp(-6.91 * t / t60)
    tail *= 1 - np.exp(-t / 0.045)  # echoes grow dense, they are not dense at once
    tail /= np.sqrt(np.sum(tail**2))
    first = np.zeros(n)
    size, source, ear = np.array([30.0, 18.0, 38.0]), np.array([13.0, 1.2, 22.0]), np.array([16.5, 1.7, 14.0])
    direct = np.linalg.norm(source - ear)
    for i in range(-2, 3):
        for j in range(-2, 3):
            for k in range(-2, 3):
                bounces = abs(i) + abs(j) + abs(k)
                if not 1 <= bounces <= 3:
                    continue
                cell = np.array([i, j, k])
                image = np.where(cell % 2 == 0, source + cell * size, (cell + 1) * size - source)
                way = np.linalg.norm(image - ear)
                put(first, np.array([0.25, 0.5, 0.25]), (way - direct) / 343 * RATE, 0.86**bounces * direct / way)
    first = band(first, 90, 9000, 1)
    first /= np.sqrt(np.sum(first**2))
    out = band(tail + (0.6 + near) * first, 240, 0, 1)
    answer = np.abs(np.fft.rfft(out)) ** 2
    return out / np.sqrt(answer[(f > 300) & (f < 4000)].mean())


ROOM = room()


def in_room(x, wet, n=None):
    """The dry sound with the hall behind it, `wet` times as loud for a held note and less for a short one."""
    n = n or x.size
    return np.concatenate([x, np.zeros(max(0, n - x.size))])[:n] + wet * fftconvolve(x, ROOM)[:n]


def in_room_circle(x, wet):
    n = x.size
    answer = np.zeros(n)
    for start in range(0, ROOM.size, n):
        piece = ROOM[start : start + n]
        answer[: piece.size] += piece
    return x + wet * np.fft.irfft(np.fft.rfft(x) * np.fft.rfft(answer), n)


# ---- loops -----------------------------------------------------------------------------------------------------------

def hollow(rng, n, notes, width, turns):
    """Air blowing over the mouths of far galleries: narrow noise that swells and goes, never a held note."""
    out = np.zeros(n)
    for hertz, gain in notes:
        tone = circle_noise(rng, n, lambda f: line(f, hertz, width) + 0.35 * line(f, 2.02 * hertz, 2 * width))
        out += gain * tone * slow(rng, n, 0.05, 1, turns) ** 2
    return out


def air_hall(rng, n):
    low = circle_noise(rng, n, lambda f: bump(f, 62, 1.4)) * slow(rng, n, 0.6, 1, 5)
    body = circle_noise(rng, n, lambda f: bump(f, 210, 1.8)) * slow(rng, n, 0.45, 1, 7)
    middle = circle_noise(rng, n, lambda f: bump(f, 560, 1.7)) * slow(rng, n, 0.2, 1, 9) ** 1.3
    high = circle_noise(rng, n, lambda f: bump(f, 1700, 2.2)) * slow(rng, n, 0.15, 1, 11) ** 1.6
    frost = circle_noise(rng, n, lambda f: bump(f, 6000, 1.6)) * slow(rng, n, 0.3, 1, 8)
    tones = hollow(rng, n, [(97, 0.5), (131, 0.42), (174, 0.36), (233, 0.24), (311, 0.14)], 1.6, 6)
    return in_room_circle(0.5 * low + 0.62 * body + 0.4 * middle + 0.13 * high + 0.022 * frost + 0.75 * tones, 0.9)


def air_throne(rng, n):
    low = circle_noise(rng, n, lambda f: bump(f, 55, 1.4)) * slow(rng, n, 0.6, 1, 5)
    body = circle_noise(rng, n, lambda f: bump(f, 165, 1.6)) * slow(rng, n, 0.5, 1, 6)
    middle = circle_noise(rng, n, lambda f: bump(f, 430, 1.6)) * slow(rng, n, 0.15, 1, 8) ** 1.5
    tones = hollow(rng, n, [(73.4, 0.6), (110, 0.42), (146.8, 0.3), (174.6, 0.2)], 1.3, 5)
    frost = circle_noise(rng, n, lambda f: bump(f, 6500, 1.6)) * slow(rng, n, 0.3, 1, 8)
    # Voices of glass: each note is a crowd slightly out of tune (narrow noise), its overtones under an "oo" to "ah" mouth.
    choir = np.zeros(n)
    for hertz, gain in [(293.7, 1), (349.2, 0.6), (440, 0.9), (587.3, 0.7), (659.3, 0.4), (880, 0.35)]:
        part = np.zeros(n)
        for k in range(1, 9):
            at = hertz * k * rng.normal(1, 0.0008)
            mouth = bump(at, 520, 1.1) + 0.45 * bump(at, 1050, 0.8) + 0.16 * bump(at, 2700, 0.8) + 0.02
            part += mouth / k**0.4 * circle_noise(rng, n, lambda f: line(f, at, 0.0045 * at + 0.6))
        choir += gain * part * slow(rng, n, 0, 1, 7) ** 1.8
    choir /= np.sqrt(np.mean(choir**2))
    glass = sum(
        circle_noise(rng, n, lambda f: line(f, hz, 3)) * slow(rng, n, 0, 1, 10) ** 3 * g
        for hz, g in [(1760, 1), (2349, 0.8), (2637, 0.6), (3520, 0.45), (4699, 0.3)]
    )
    dry = 0.6 * low + 0.6 * body + 0.2 * middle + 0.7 * tones + 0.17 * choir + 0.022 * glass + 0.012 * frost
    return in_room_circle(dry, 1.4)


def wind_door(rng, n):
    gust = slow(rng, n, 0.1, 1, 3, 1.4)
    flutter = slow(rng, n, -1, 1, 23, 0.1)

    def shape(where, f):
        i = int(where * n)
        g = min(1.0, max(0.0, gust[i] + 0.12 * flutter[i]))
        # The stronger the gust, the higher and louder the gap sings.
        sings = 0.8 * bump(f, 230 + 130 * g, 0.42) + 0.55 * bump(f, 520 + 330 * g, 0.36) + 0.22 * bump(f, 1150 + 700 * g, 0.4)
        broad = 0.55 * bump(f, 140, 1.8) + 0.3 * bump(f, 500 + 500 * g, 2.4) + 0.05 * (0.3 + g) * bump(f, 3600, 2.2)
        return (0.35 + 0.65 * g) * broad + (0.12 + 0.88 * g**1.6) * sings

    return in_room_circle(moving_noise(rng, n, shape), 0.35)


def crystal_hum(rng, n):
    """Rubbed crystal: close lines that beat against each other, all whole turns of the file, over a breath of noise."""
    step = RATE / n
    t = times(n)
    out = np.zeros(n)
    for hertz, gain in [(146.8, 0.55), (220.2, 0.35), (293.9, 1), (441, 0.5), (589, 0.42), (811, 0.2), (1177, 0.16), (1583, 0.07), (2360, 0.04)]:
        middle = round(hertz / step)
        for off, share in [(-2, 0.35), (-1, 0.7), (0, 0.6), (1, 0.75), (2, 0.4), (3, 0.2)]:
            out += gain * share * np.sin(2 * np.pi * (middle + off) * step * t + rng.uniform(0, 2 * np.pi))
        out += gain * 0.5 * circle_noise(rng, n, lambda f: line(f, hertz, 0.012 * hertz + 2))
    breath = circle_noise(rng, n, lambda f: bump(f, 900, 3) + 0.25 * bump(f, 5000, 1.5))
    return in_room_circle(out + 0.16 * breath * slow(rng, n, 0.5, 1, 3), 0.5)


def brazier(rng, n):
    lick = slow(rng, n, 0, 1, 34, 0.1)
    swell = slow(rng, n, 0.55, 1, 4)

    def shape(where, f):
        i = int(where * n)
        a = swell[i] * (0.35 + 0.65 * lick[i])
        return a * (bump(f, 95 + 60 * lick[i], 1.6) + 0.5 * bump(f, 330 + 240 * lick[i], 1.7)) + a**2 * (
            0.11 * bump(f, 1500, 2.2) + 0.05 * bump(f, 5200, 1.7)
        )

    fire = moving_noise(rng, n, shape, hop=240)
    # A cold fire: its sparks are splitting ice, and it sings a little like a glass rim.
    k = 26
    sparks = grains(rng, n + RATE, np.sort(rng.uniform(0, n / RATE, k)), 1900, 6500, 0.022, rng.lognormal(-1.6, 0.8, k))
    sparks[: RATE] += sparks[n:]
    rim = sum(g * circle_noise(rng, n, lambda f: line(f, hz, 7)) * slow(rng, n, 0.1, 1, 9) for hz, g in [(1174, 1), (1661, 0.6), (2489, 0.4)])
    return in_room_circle(fire + 0.55 * sparks[:n] + 0.045 * rim, 0.3)


# ---- ice -------------------------------------------------------------------------------------------------------------

def creak(rng, n, rates, lowest, chirp, rough):
    """Ice under load slips and holds: a run of small breaks, quicker and slower, that shakes a great slab."""
    length = 0.62 * n / RATE
    where = np.linspace(0, 1, 2000)
    rate = np.exp(np.interp(where, np.linspace(0, 1, len(rates)), np.log(rates)))
    turns = np.cumsum(rate) * length / 2000
    moments = np.interp(np.arange(1, int(turns[-1]) + 1) + rng.normal(0, 0.13, int(turns[-1])), turns, where * length)
    push = np.zeros(n)
    for at in moments:
        swell = np.sin(np.pi * np.clip(at / length, 0, 1) ** 0.7) ** 0.8 + 0.12
        put(push, contact(rng, 0.0035, rng.uniform(3000, 9000)), at * RATE, swell * rng.lognormal(0, rough))
    freqs, amps = slab(rng, lowest, 9000, 90)
    amps *= (freqs / 400) ** 0.45 * np.minimum(freqs / 260, 1)
    body = ring(count(0.3), freqs, amps, np.clip(0.2 * (lowest / freqs) ** 0.5, 0.012, 0.2), rng.uniform(0, 6.28, freqs.size))
    x = fftconvolve(push, body)[:n]
    return in_room(plate_travel(x / np.abs(x).max() + 0.25 * push / np.abs(push).max(), chirp), 0.4)


def crack(rng, n, lowest, chirp, after):
    """One sharp break, the slab ringing after it, and the small breaks that follow."""
    snap = np.zeros(n)
    put(snap, contact(rng, 0.006, 16000), 0, 1.0)
    put(snap, contact(rng, 0.004, 12000), rng.uniform(0.012, 0.022) * RATE, 0.6)
    freqs, amps = slab(rng, lowest, 9500, 80)
    body = ring(count(0.3), freqs, amps, np.clip(0.17 * (lowest / freqs) ** 0.5, 0.01, 0.17), rng.uniform(0, 6.28, freqs.size))
    split = fftconvolve(snap, body)[:n]
    split /= np.abs(split).max()
    moments = 0.02 + rng.exponential(0.09, after)
    small = grains(rng, n, moments, 1400, 7500, 0.016, 0.45 * rng.lognormal(-0.7, 0.6, after) * np.exp(-moments / 0.16))
    thump = ring(n, [lowest * 0.55, lowest * 0.83], [0.5, 0.3], [0.16, 0.12])
    dry = plate_travel(split + 0.7 * snap / np.abs(snap).max(), chirp) + small + 0.7 * thump
    return in_room(dry, 0.42)


CHIMES = [587.33, 659.26, 698.46, 880.0, 1046.5, 1318.51]  # D E F A C E: cold, and any two of them agree


def chime(rng, n, hertz):
    """A bar of ice touched by something soft. Its notes are those of a free bar, each split in two that beat slowly."""
    ratios = np.array([1, 2.756, 5.404, 8.933]) * rng.normal(1, 0.004, 4)
    ratios[0] = 1
    freqs = np.concatenate([hertz * ratios, hertz * ratios * (1 + rng.uniform(0.0025, 0.0045, 4))])
    gains = np.array([1, 0.55, 0.3, 0.12, 0.62, 0.4, 0.2, 0.08])
    fade = 1.25 * (587 / freqs) ** 0.5
    note = ring(n, freqs, gains, fade, rng.uniform(0, 6.28, freqs.size))
    touch = count(0.005)
    note[:touch] *= np.sin(np.linspace(0, np.pi / 2, touch)) ** 2
    frost = grains(rng, n, rng.exponential(0.012, 7), 3000, 9000, 0.02, rng.uniform(0.3, 1, 7))
    dry = note / np.abs(note).max() + 0.09 * frost / np.abs(frost).max()
    return in_room(band(dry, 200, 11000), 0.4)


def step_ice(rng, n):
    """A heel on a thick slab, the sole a moment later, and frost giving way under both."""
    push = np.zeros(n)
    put(push, contact(rng, 0.005, rng.uniform(3200, 5200)), 24)
    sole = rng.uniform(0.045, 0.065)
    put(push, contact(rng, 0.012, rng.uniform(1500, 2400)), sole * RATE, rng.uniform(0.35, 0.55))
    freqs, amps = slab(rng, rng.uniform(170, 215), 5200, 46)
    x = fftconvolve(push, ring(count(0.12), freqs, amps, np.clip(0.11 * (200 / freqs) ** 0.45, 0.012, 0.11), rng.uniform(0, 6.28, freqs.size)))[:n]
    x /= np.abs(x).max()
    heel = ring(n, [rng.uniform(88, 104), rng.uniform(140, 160)], [0.5, 0.35], [0.09, 0.07]) * np.minimum(times(n) / 0.002, 1)
    k = 26
    moments = np.concatenate([rng.exponential(0.014, k // 2), sole + rng.exponential(0.022, k // 2)])
    crunch = grains(rng, n, moments, 2300, 8000, 0.007, 0.13 * rng.lognormal(-0.3, 0.6, k))
    return in_room(x + 0.6 * heel + 1.3 * crunch, 0.3)


def step_carpet(rng, n):
    """The same foot on a thick cloth over ice: a dull push and the rub of the pile."""
    heel = ring(n, [rng.uniform(76, 92), rng.uniform(125, 150), rng.uniform(205, 240)], [1, 0.55, 0.22], [0.1, 0.075, 0.05])
    heel *= np.minimum(times(n) / 0.005, 1)
    t = times(n)
    rub = rng.normal(size=n) * (np.exp(-((t - 0.03) / 0.017) ** 2) + 0.6 * np.exp(-((t - rng.uniform(0.075, 0.09)) / 0.02) ** 2))
    pat = np.zeros(n)
    put(pat, contact(rng, 0.014, 520), 0)
    return in_room(heel + 0.5 * band(rub, 350, 2300, 1) + 1.2 * pat, 0.16)


# ---- magic -----------------------------------------------------------------------------------------------------------

def rune_wake(rng, n):
    """Carved lines filling with light: rubbed ice notes that come in one after another, frost creeping under them."""
    t = times(n)
    out = np.zeros(n)
    for i, hertz in enumerate([293.7, 440, 587.3, 659.3, 880, 1174.7]):
        start, rise = 0.09 * i, 0.3
        curve = np.clip((t - start) / rise, 0, 1) ** 2 * np.exp(-np.maximum(t - start - rise, 0) / (0.5 - 0.04 * i))
        freqs = hertz * np.concatenate([[1, 1.0032, 0.9971], [2.756, 2.763], [5.404]])
        out += [0.55, 0.8, 1, 0.85, 0.75, 0.5][i] * curve * ring(n, freqs, [1, 0.7, 0.6, 0.12, 0.1, 0.04], 60, rng.uniform(0, 6.28, 6))
    air = moving_noise(rng, n, lambda w, f: np.sin(np.pi * min(1, w * 1.15)) ** 2 * bump(f, 900 * 6 ** min(1, 1.4 * w), 1.3), circle=False)
    k = 60
    moments = np.sort(rng.triangular(0, 0.45, 1.0, k))
    frost = grains(rng, n, moments, 2600, 9500, 0.02, 0.1 * rng.lognormal(-0.6, 0.6, k))
    return in_room(out + 0.14 * air + 1.5 * frost, 0.45)


def cast_rise(rng, n):
    """Cold drawn in: a breath that climbs, splinters coming quicker, and a low swell under it."""
    t = times(n) / (n / RATE)
    swell = t**2.2 * np.clip((1 - t) / 0.06, 0, 1)
    air = moving_noise(rng, n, lambda w, f: bump(f, 320 * 14**w, 0.9) + 0.35 * bump(f, 640 * 14**w, 0.5) + 0.12 * bump(f, 7000, 1.5), hop=240, circle=False)
    k = 120
    moments = n / RATE * 0.97 * rng.uniform(0, 1, k) ** 0.45
    splinters = grains(rng, n, moments, 1800, 9000, 0.03, 0.16 * rng.lognormal(-0.5, 0.6, k) * (0.15 + (moments * RATE / n) ** 2))
    turn = 2 * np.pi * np.cumsum(70 * 2.1 ** t) / RATE
    low = np.sin(turn) + 0.4 * np.sin(2.01 * turn)
    tones = sum(np.sin(2 * np.pi * np.cumsum(hz * (1 + 0.06 * t**2)) / RATE + rng.uniform(0, 6)) for hz in (587, 591, 880, 886, 1318, 1327)) / 6
    rough = 1 + 0.35 * band(rng.normal(size=n), 0, 40) / 0.03
    dry = swell * (0.8 * air + 0.35 * low + 0.22 * tones * np.clip(rough, 0.2, 2)) + splinters
    return in_room(dry, 0.3)


def cast_burst(rng, n):
    """The cold let go: a deep push, a slab breaking, and a cloud of shards that rains out."""
    t = times(n)
    turn = 2 * np.pi * np.cumsum(46 + 95 * np.exp(-t / 0.05)) / RATE
    push = np.sin(turn) * np.exp(-t / 0.16) * np.minimum(t / 0.0015, 1)
    split = crack(rng, n, 150, 0.004, 40)
    blast = moving_noise(rng, n, lambda w, f: np.exp(-w * 9) * bump(f, 300 + 2600 * np.exp(-w * 8), 2.6), hop=240, circle=False)
    k = 190
    moments = 0.008 + rng.exponential(0.17, k)
    shards = grains(rng, n, moments, 1500, 10500, 0.045, 0.2 * rng.lognormal(-0.5, 0.65, k) * np.exp(-moments / 0.35))
    return in_room(np.tanh(0.8 * push + 0.8 * split / np.abs(split).max() + 0.14 * blast) + 1.3 * shards, 0.4)


def shard_fly(rng, n):
    """A sliver of ice going past: its air drops in pitch as it passes, its edge rings."""
    t = times(n) / (n / RATE)
    passing = rng.uniform(0.36, 0.48)
    near = 1 / (1 + ((t - passing) / 0.13) ** 2) * np.sin(np.pi * t) ** 0.7
    top = rng.uniform(2700, 3800)
    drop = lambda w: top * (1 - 0.3 * np.tanh((w - passing) / 0.12))
    air = moving_noise(rng, n, lambda w, f: bump(f, drop(w), 0.55) + 0.4 * bump(f, 0.4 * drop(w), 0.9), hop=120, circle=False)
    tone = sum(g * np.sin(2 * np.pi * np.cumsum(r * drop(t) * 0.8) / RATE + rng.uniform(0, 6)) for r, g in [(1, 1), (1.013, 0.8), (1.53, 0.5), (2.31, 0.3)])
    return in_room(near * (air + 0.12 * tone), 0.3)


def freeze_spread(rng, n):
    """Frost racing over stone: a crowd of small breaks that runs outward and thins, some long enough to chirp."""
    k = 330
    where = rng.beta(1.5, 2.6, k)
    moments = 0.92 * where * n / RATE
    fine = grains(rng, n, moments, 1700, 10500, 0.012, 0.35 * rng.lognormal(-0.8, 0.75, k))
    splits = np.zeros(n)
    for at in np.sort(rng.beta(1.3, 2.2, 9)):
        put(splits, contact(rng, 0.004, rng.uniform(5000, 12000)), 0.85 * at * n, rng.uniform(0.3, 0.8))
    freqs, amps = slab(rng, 420, 8000)
    splits = plate_travel(fftconvolve(splits, ring(count(0.12), freqs, amps, 0.09 * (420 / freqs) ** 0.5, rng.uniform(0, 6.28, freqs.size)))[:n], 0.012)
    hiss = moving_noise(rng, n, lambda w, f: np.sin(np.pi * w**0.6) ** 2 * bump(f, 2400 + 3800 * w, 1.6), circle=False)
    return in_room(fine + 0.6 * splits / np.abs(splits).max() + 0.09 * hiss, 0.35)


def cloth(rng, n):
    """A heavy gown turning: the weave rubs in two or three soft strokes."""
    t = times(n)
    length = n / RATE
    curve = sum(
        rng.uniform(0.5, 1) * np.exp(-0.5 * ((t - at * length) / rng.uniform(0.022, 0.04)) ** 2)
        for at in (rng.uniform(0.2, 0.3), rng.uniform(0.42, 0.55), rng.uniform(0.65, 0.76))
    )
    weave = np.abs(band(rng.normal(size=n), 60, 260, 1))
    rub = moving_noise(rng, n, lambda w, f: bump(f, 1500 + 900 * np.sin(np.pi * w), 1.9) + 0.35 * bump(f, 430, 1.3) + 0.12 * bump(f, 5500, 1.2), hop=120, circle=False)
    return in_room(curve * rub * (0.45 + weave / weave.mean() * 0.55), 0.12)


MAKERS = {
    "air-hall": air_hall, "air-throne": air_throne, "wind-door": wind_door, "crystal-hum": crystal_hum, "brazier": brazier,
    "ice-creak-1": lambda r, n: creak(r, n, [20, 58, 26], 105, 0.004, 0.35),
    "ice-creak-2": lambda r, n: creak(r, n, [9, 24, 95], 140, 0.003, 0.5),
    "ice-creak-3": lambda r, n: creak(r, n, [7, 11, 6], 72, 0.022, 0.6),
    "ice-creak-4": lambda r, n: creak(r, n, [62, 38, 13], 88, 0.008, 0.4),
    "ice-crack-1": lambda r, n: crack(r, n, 310, 0.003, 14),
    "ice-crack-2": lambda r, n: crack(r, n, 215, 0.009, 22),
    "ice-crack-3": lambda r, n: crack(r, n, 165, 0.018, 30),
    "rune-wake": rune_wake, "cast-rise": cast_rise, "cast-burst": cast_burst, "freeze-spread": freeze_spread,
}
MAKERS |= {f"crystal-chime-{i + 1}": (lambda r, n, hz=hz: chime(r, n, hz)) for i, hz in enumerate(CHIMES)}
MAKERS |= {name: maker for prefix, maker in [("shard-fly", shard_fly), ("step-ice", step_ice), ("step-carpet", step_carpet), ("cloth", cloth)]
           for name in SECONDS if name.startswith(prefix)}
LOOPS = ("air-hall", "air-throne", "wind-door", "crystal-hum", "brazier")
# How much of a one-shot's end is spent fading, so a cut tail does not click. The breath of cast-rise stops by itself.
FADE = {"cast-rise": 0.08}


# ---- finishing -------------------------------------------------------------------------------------------------------

def loudness(x):
    """LUFS of a whole mono file without gating (ITU-R BS.1770 weighting at 48 kHz). Loops are weighed as circles."""
    twice = np.concatenate([x, x])
    y = sosfilt([[1.53512485958697, -2.69169618940638, 1.19839281085285, 1, -1.69065929318241, 0.73248077421585],
                 [1, -2, 1, 1, -1.99004745483398, 0.99007225036621]], twice)[x.size :]
    return -0.691 + 10 * np.log10(np.mean(y**2))


def true_peak(x):
    padded = np.concatenate([x[-64:], x, x[:64]])
    return np.abs(resample_poly(padded, 4, 1)).max()


def finish(name, x):
    n = x.size
    if name in LOOPS:
        f = np.fft.rfftfreq(n, 1 / RATE)
        x = np.fft.irfft(np.fft.rfft(x) * f**4 / (f**4 + 28.0**4), n)  # on the circle, so it adds no seam
        x = x * 10 ** ((LOOP_LOUDNESS - loudness(x)) / 20)
        assert true_peak(x) <= PEAK, f"{name}: {20 * np.log10(true_peak(x)):.1f} dB peak at the loops' loudness"
        return x
    x = band(x, 32, 0)
    begins = np.argmax(np.abs(x) > 0.004 * np.abs(x).max())
    x = x[max(0, begins - 48) :]  # a sound answers at once
    n = x.size
    x[:32] *= np.linspace(0, 1, 32)
    tail = int(FADE.get(name, 0.45) * n)
    x[n - tail :] *= np.cos(np.linspace(0, np.pi / 2, tail)) ** 2
    return x * PEAK / max(true_peak(x), 1e-9)


def write(name, x):
    rng = np.random.default_rng(1)
    noise = rng.uniform(-0.5, 0.5, x.size) + rng.uniform(-0.5, 0.5, x.size) if name in LOOPS else 0
    data = np.clip(np.round(x * 32767 + noise), -32768, 32767).astype("<i2")
    with wave.open(str(OUT / f"{name}.wav"), "wb") as file:
        file.setnchannels(1)
        file.setsampwidth(2)
        file.setframerate(RATE)
        file.writeframes(data.tobytes())


def main():
    for name in sys.argv[1:] or SECONDS:
        rng = np.random.default_rng(zlib.crc32(name.encode()))
        write(name, finish(name, MAKERS[name](rng, count(SECONDS[name]))))
    total = sum(path.stat().st_size for path in OUT.glob("*.wav"))
    print(f"{len(list(OUT.glob('*.wav')))} files, {total / 1e6:.2f} MB")
    assert total < 9e6, "over the 9 MB of the pack"


main()
