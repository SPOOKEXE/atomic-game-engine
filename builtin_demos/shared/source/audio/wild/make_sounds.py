#!/usr/bin/env python3
"""Makes every sound of the forest and the islands from numbers: no samples, no downloads, the same sounds each run.

usage: uv run --with numpy --with scipy python builtin_demos/shared/source/audio/wild/make_sounds.py [name...]

Leaves, needles and grass are noise shaped by the wind with a crowd of small touches over it. Water is noise for the
rush and thousands of ringing bubbles for the voice. Steps are a push into the ground and the grains that give way.
Birds are in birds.py. Loops are made on a circle, so they have no seam, and are WAV; long one-shots, brushes and wading are
MP3 (needs ffmpeg with libmp3lame), as MP3 cannot loop cleanly and begins a twentieth of a second late. The mix is WildSound's: files are only levelled by kind.
"""
import subprocess
import sys
import wave
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path

sys.dont_write_bytecode = True
import numpy as np
from scipy.signal import fftconvolve

from birds import BIRDS, bird
from kit import (RATE, band, bubbles, bump, circle_noise, contact, count, curve, loudest, loudness, moving_noise, outdoors, put, ring, seeded, slow,
                 ticks, times, true_peak, unit, voice)

OUT = Path(__file__).resolve().parents[3] / "assets/audio/wild"
PEAK = 10 ** (-1.5 / 20)
LOOP_LOUDNESS = -26.0  # LUFS of every loop
SHOT_LOUDNESS = -18.0  # LUFS of the loudest tenth of a second of every one-shot, unless its peak forbids it
LIMIT = 20e6
WORKERS = 4


# ---- wind ------------------------------------------------------------------------------------------------------------

def leaves(rng, n):
    """A beech wood: broad leaves strike each other, a hiss of 2 to 8 kHz that swells in gusts over a soft low roar."""
    gust = slow(rng, n, 0.55, 1, 5, 0.6)
    flutter = slow(rng, n, 0.75, 1, 40, 0.1)
    rush = moving_noise(rng, n, lambda w, f: (g := gust[int(w * n)] * flutter[int(w * n)]) * (bump(f, 2600 + 1500 * g, 2.6) + 0.5 * bump(f, 650, 2.6) + 0.35 * g * bump(f, 7500, 1.6)))
    k = int(900 * n / RATE)
    at = rng.uniform(0, n, 4 * k)
    at = at[rng.random(4 * k) < gust[at.astype(int)] ** 2][:k]
    return rush + 1.6 * ticks(rng, n, at / RATE, 0.4 * rng.lognormal(-0.8, 0.6, at.size), 1800, 9000, 0.007, True)


def needles(rng, n):
    """Pines sigh: thin needles sing in the air without touching, a smooth breath round 1 kHz that slides up with a gust."""
    gust = slow(rng, n, 0.55, 1, 5, 0.6)
    return moving_noise(rng, n, lambda w, f: (g := gust[int(w * n)]) ** 1.1 * (bump(f, 620 + 700 * g, 1.7) + 0.55 * bump(f, 1500 + 1500 * g, 1.8) + 0.4 * bump(f, 230, 2) + 0.05 * bump(f, 6500, 2)))


def grass(rng, n):
    """Dry thin blades: higher and finer than leaves, in short waves."""
    gust = slow(rng, n, 0.5, 1, 7, 0.5)
    rush = moving_noise(rng, n, lambda w, f: (g := gust[int(w * n)]) * (bump(f, 4800 + 1800 * g, 1.9) + 0.22 * bump(f, 1300, 2.4)))
    at = rng.uniform(0, n, 5000)
    at = at[rng.random(5000) < gust[at.astype(int)] ** 2]
    return rush + 0.9 * ticks(rng, n, at / RATE, 0.4 * rng.lognormal(-0.9, 0.6, at.size), 4000, 13000, 0.004, True)


def ridge(rng, n):
    """Wind over bare ground: a low buffeting at the ear, and a hollow moan that rises with each gust."""
    gust = slow(rng, n, 0.5, 1, 5, 0.6)
    buffet = slow(rng, n, 0.35, 1, 60, 0.2)
    low = moving_noise(rng, n, lambda w, f: (g := gust[int(w * n)]) * buffet[int(w * n)] * bump(f, 110 + 60 * g, 2.2))
    moan = moving_noise(rng, n, lambda w, f: (g := gust[int(w * n)]) ** 1.5 * (bump(f, 270 + 190 * g, 0.55) + 0.5 * bump(f, 590 + 380 * g, 0.5) + 0.2 * bump(f, 1500 + 900 * g, 1.6)))
    return low + 0.75 * moan


def gust(rng, n):
    """One gust going through crowns: it comes, bends them, and leaves the last leaves settling."""
    peak = rng.uniform(0.3, 0.42)
    push = curve([(0, 0), (peak * 0.6, 0.45), (peak, 1), (peak + 0.12, 0.7), (0.75, 0.25), (1, 0)], n) ** 1.3
    rush = moving_noise(rng, n, lambda w, f: (g := push[int(w * n)]) * (bump(f, 1500 + 2300 * g, 2.6) + 0.5 * bump(f, 380 + 200 * g, 2.2)), circle=False)
    at = rng.uniform(0, n, 6000)
    at = at[rng.random(6000) < push[at.astype(int)] ** 1.5]
    return rush + 1.2 * ticks(rng, n, at / RATE, 0.4 * rng.lognormal(-0.8, 0.6, at.size), 1800, 9000, 0.007)


# ---- water -----------------------------------------------------------------------------------------------------------

def surf_far(rng, n):
    """The sea behind the dunes: many waves break along the coast at once, so it roars low and only breathes."""
    out = np.zeros(n)
    for _ in range(3):
        swell = slow(rng, n, 0.25, 1, 3, 0.4)
        out += moving_noise(rng, n, lambda w, f: (g := swell[int(w * n)]) * (bump(f, 170, 2.4) + 0.5 * bump(f, 480 + 260 * g, 2.0) + 0.12 * g * bump(f, 1700, 2)))
    return out


def surf_wash(rng, n):
    """Broken water moving on the beach between two breakers: foam that seethes, never still."""
    move = slow(rng, n, 0.55, 1, 4, 0.5)
    body = moving_noise(rng, n, lambda w, f: (g := move[int(w * n)]) * (bump(f, 520 + 300 * g, 2.6) + 0.55 * bump(f, 3200, 2.6)))
    return body + 0.55 * unit(bubbles(rng, n, 900, 700, 7000)) * 6 * move


def breaker(rng, n):
    """One wave near by: the lip falls with a boom, the roar runs along it, the foam seethes up the sand and dies."""
    fall = rng.uniform(0.13, 0.17)

    def shape(w, f):
        rise = min(w / fall, 1) ** 2.5
        since = max(w - fall, 0)
        roar = rise * np.exp(-since * 4.5)
        foam = min(max(w - 0.6 * fall, 0) / 0.12, 1) * np.exp(-since * 2.3)
        return roar * (bump(f, 120, 2.2) + 0.8 * bump(f, 420 + 500 * roar, 2.6)) + foam * (0.42 * bump(f, 1900, 2.6) + 0.2 * bump(f, 5200, 2))

    body = moving_noise(rng, n, shape, circle=False)
    boom = band(rng.normal(size=n), 35, 130) * curve([(0, 0), (fall * 0.93, 0), (fall, 1), (fall + 0.05, 0.4), (fall + 0.16, 0), (1, 0)], n)
    k = 5000
    moments = (fall + 0.62 * rng.beta(1.2, 2.2, k)) * n / RATE
    foam = bubbles(rng, n, 0, 900, 8000, False, moments=moments[moments < n / RATE - 0.13])
    return (body + 5 * boom + 2.2 * foam / max(np.std(foam), 1e-9) * 0.16) * curve([(0, 0), (0.02, 1), (0.7, 1), (1, 0)], n)


def backwash(rng, n):
    """The water sinking into the sand and running back: a hiss that climbs as it thins."""
    level = curve([(0, 0), (0.18, 1), (0.5, 0.6), (1, 0)], n)
    hiss = moving_noise(rng, n, lambda w, f: bump(f, 2600 + 4200 * w, 2.2 - 0.6 * w) + 0.2 * (1 - w) * bump(f, 700, 2), circle=False)
    k = 2600
    return level * hiss + 0.35 * level * unit(bubbles(rng, n, 0, 1500, 9000, False, moments=rng.uniform(0, n / RATE - 0.13, k))) * 8


def pebbles(rng, n):
    """Shingle dragged by the backwash: stones of a few centimetres knock, now many, now few."""
    pull = slow(rng, n, 0.12, 1, 9, 0.3) ** 1.5
    at = rng.uniform(0, n, 5200)
    at = at[rng.random(5200) < pull[at.astype(int)]]
    out = np.zeros(n)
    for moment in at:
        hertz = np.exp(rng.normal(np.log(2900), 0.42))
        size = count(0.022)
        x = ring(size, [hertz, hertz * 1.71, hertz * 2.6], [1, 0.5, 0.25], [0.012, 0.008, 0.006], rng.uniform(0, 6.28, 3))
        x[:12] *= np.linspace(0, 1, 12)
        put(out, x, moment, rng.lognormal(-1.2, 0.8), True)
    hiss = circle_noise(rng, n, lambda f: bump(f, 2600, 2.2))
    return out / np.std(out) + 0.5 * hiss * (0.35 + pull)


def lapping(rng, n):
    """A lake at a bank: small slow laps, each a slap and a few bubbles, with near silence between."""
    out = np.zeros(n)
    at = 0.2
    while at < n / RATE:
        size = count(rng.uniform(0.35, 0.7))
        strength = rng.uniform(0.3, 1)
        lap = band(rng.normal(size=size), 160, rng.uniform(700, 1500)) * curve([(0, 0), (0.2, 1), (0.45, 0.45), (1, 0)], size) * 3
        put(out, lap, at * RATE, strength, True)
        put(out, bubbles(rng, size, 0, 330, 1900, False, moments=rng.uniform(0.04, size / RATE * 0.75, rng.integers(4, 13))), at * RATE, 0.75 * strength, True)
        at += rng.uniform(0.5, 1.15)
    return out / np.std(out) + 0.3 * circle_noise(rng, n, lambda f: bump(f, 420, 2.6))


def creek(rate, low, high, rush, rush_at):
    def make(rng, n):
        """Running water: its voice is bubbles, the more and the smaller the faster it runs, over the rush of broken water."""
        body = moving_noise(rng, n, lambda w, f: bump(f, rush_at, 2.6) + 0.35 * bump(f, 3 * rush_at, 2.2), hop=960)
        voice_ = bubbles(rng, n, rate, low, high)
        plops = bubbles(rng, n, rate / 60, low * 0.6, low * 1.3)
        return voice_ / np.std(voice_) + 0.35 * plops / np.std(plops) + rush * body * slow(rng, n, 0.7, 1, 9, 0.3)
    return make


def waterfall(rng, n):
    """Some metres of falling water: a thunder below, a full even roar, spray on top, all of it dense."""
    body = moving_noise(rng, n, lambda w, f: 0.9 * bump(f, 95, 2.0) + bump(f, 420, 3.2) + 0.5 * bump(f, 2300, 3) + 0.2 * bump(f, 7000, 2), hop=960)
    fine = bubbles(rng, n, 2200, 450, 6000)
    return body * slow(rng, n, 0.88, 1, 30, 0.1) + 0.4 * fine / np.std(fine)


# ---- insects ---------------------------------------------------------------------------------------------------------

def scraper(rng, n, start, seconds, pulses, low, high, gain, out):
    """A grasshopper: leg over wing, a buzz of dry pulses that swells."""
    size = count(seconds)
    x = band(rng.normal(size=size), low, high, 3)
    t = times(size)
    gate = np.maximum(np.sin(2 * np.pi * pulses * t * (1 + 0.02 * np.sin(5 * t))), 0) ** 1.5
    put(out, x * gate * curve([(0, 0), (0.45, 0.8), (0.8, 1), (1, 0)], size), start * RATE, gain, True)


def meadow(rng, n):
    """Noon in a summer meadow: grasshoppers near and far over a carpet of insects."""
    out = 0.07 * circle_noise(rng, n, lambda f: bump(f, 7800, 0.8)) * slow(rng, n, 0.6, 1, 40, 0.1)
    for hopper in range(12):
        near = rng.uniform(0.35, 0.8)
        low, pulses, length = rng.uniform(5200, 8000), rng.uniform(16, 60), rng.uniform(0.5, 1.9)
        at = rng.uniform(0, 4)
        while at < n / RATE:
            scraper(rng, n, at, length * rng.uniform(0.85, 1.15), pulses, low, min(low * 1.9, 15500), 1.6 * near, out)
            at += length + rng.uniform(1.2, 5)
    return out


def bees(rng, n):
    """Bees at work: each hums, lands with the sound shut off, and hums again a little lower or higher."""
    out = np.zeros(n)
    for _ in range(4):
        pitch, at = rng.uniform(205, 250), rng.uniform(0, 1.5)
        while at < n / RATE:
            size = count(rng.uniform(0.35, 1.3))
            wander = band(rng.normal(size=size + 6000), 0, 10, 1)[6000:]
            hertz = pitch * rng.uniform(0.93, 1.07) * (1 + 0.025 * wander / np.std(wander) + 0.05 * np.exp(-times(size) / 0.05))
            turn = 2 * np.pi * np.cumsum(hertz) / RATE
            x = sum(np.sin(k * turn + rng.uniform(0, 6.28)) / k**0.7 * bump(hertz * k, 520, 3) for k in range(1, 20))
            put(out, x * curve([(0, 0), (0.1, 0.9), (0.6, 1), (0.93, 0.8), (1, 0)], size), at * RATE, rng.uniform(0.35, 1), True)
            at += size / RATE + rng.uniform(0.25, 1.4)
    return out / np.std(out) + 0.07 * circle_noise(rng, n, lambda f: bump(f, 2500, 2.5))


def crickets(rng, n):
    """Field crickets: chirps of three or four strokes at 30 a second, two or three chirps a second, each at its own note."""
    out = np.zeros(n)
    for cricket in range(8):
        near, hertz = (1.0, 0.7, 0.45, 0.3, 0.25, 0.2, 0.17, 0.14)[cricket], rng.uniform(4300, 5000)
        beat, strokes = rng.uniform(0.34, 0.52), rng.integers(3, 5)
        at = rng.uniform(0, beat)
        rests = rng.uniform(0, n / RATE, 2)
        while at < n / RATE - 0.4:
            if np.abs(rests - at).min() > rng.uniform(0.3, 0.9):
                for s in range(strokes):
                    size = count(0.019)
                    t = times(size)
                    tone = np.sin(2 * np.pi * hertz * t * (1 - 0.6 * t)) + 0.1 * np.sin(4 * np.pi * hertz * t) + 0.05 * rng.normal(size=size)
                    put(out, tone * np.sin(np.pi * np.arange(size) / size) ** 0.8, (at + 0.033 * s) * RATE, near * (0.6 + 0.4 * s / strokes) * rng.uniform(0.85, 1), True)
            at += beat * rng.normal(1, 0.035)
    # A field away they run together into a shimmer.
    far = circle_noise(rng, n, lambda f: bump(f, 4700, 0.16)) * slow(rng, n, 0.3, 1, 90, 0.05)
    return out / np.std(out) + 0.18 * far


# ---- the dawn --------------------------------------------------------------------------------------------------------

def chorus(rng, n):
    """First light: a dozen birds of six kinds, all of them far off among trunks, over the breath of the wood."""
    out = np.zeros(n)
    plan = [("blackbird", 0.3), ("robin", 0.28), ("blackbird", 0.22), ("chaffinch", 0.22), ("robin", 0.2), ("wren", 0.13), ("tit", 0.15), ("chaffinch", 0.11), ("pigeon", 0.22), ("blackbird", 0.1), ("robin", 0.1), ("tit", 0.08)]
    for kind, near in plan:
        at = rng.uniform(0, 4)
        while at < n / RATE - 1.5:
            song = bird(rng, kind)
            # Air and leaves take the top of what comes from far off.
            put(out, band(song, 0, 2500 + 9000 * near), at * RATE, near / np.abs(song).max(), True)
            at += song.size / RATE + rng.uniform(1.5, 5)
    breath = circle_noise(rng, n, lambda f: bump(f, 380, 3) + 0.12 * bump(f, 3000, 2.5))
    return out / np.std(out) + 0.16 * breath


# ---- hearth and room -------------------------------------------------------------------------------------------------

def campfire(rng, n):
    """Flame that flaps, wood that snaps in bursts, a hiss of sap now and then."""
    lick, swell = slow(rng, n, 0, 1, 60, 0.1), slow(rng, n, 0.5, 1, 5)

    def shape(w, f):
        a = swell[int(w * n)] * (0.35 + 0.65 * lick[int(w * n)])
        return a * (bump(f, 90 + 60 * lick[int(w * n)], 1.7) + 0.4 * bump(f, 380, 2)) + 0.14 * a**2 * bump(f, 2400, 2.5)

    fire = moving_noise(rng, n, shape, hop=240)
    moments, at = [], 0.0
    while at < n / RATE:
        moments += list(at + rng.exponential(0.05, rng.integers(1, 9)))
        at += rng.exponential(0.32)
    snaps = ticks(rng, n, moments, rng.lognormal(-1.5, 1.05, len(moments)), 900, 7000, 0.009, True)
    return fire + 7 * snaps


def cabin(rng, n):
    """Inside a log cabin: wind felt through the wall, low and dull, a draught at the door, boards that tick."""
    push = slow(rng, n, 0.35, 1, 4)
    wall = moving_noise(rng, n, lambda w, f: push[int(w * n)] * (bump(f, 85, 2) + 0.4 * bump(f, 260, 1.6)) + 0.05 * push[int(w * n)] ** 2 * bump(f, 1100, 1.2))
    tick = np.zeros(n)
    for at in rng.uniform(0, n, 5):
        put(tick, ring(count(0.06), [410, 790, 1500], [1, 0.6, 0.3], [0.05, 0.03, 0.02], rng.uniform(0, 6, 3)), at, rng.uniform(0.2, 0.7), True)
    return wall + tick


# ---- the foot --------------------------------------------------------------------------------------------------------

def step(thump, weight, rub, rub_low, rub_high, grains, grain_low, grain_high, grain_gain, longest=0.004, sole=0.09):
    def make(rng, n):
        """Heel, then sole: a dull push, the rub of what is under it, and the grains that give way in both."""
        roll = sole * rng.uniform(0.85, 1.15)
        out = np.zeros(n)
        for at, gain in ((0.004, 1.0), (roll, rng.uniform(0.45, 0.7))):
            hertz = thump * rng.uniform(0.92, 1.08) * (1 if gain == 1 else 1.25)
            body = ring(count(0.14), [hertz, hertz * 1.8, hertz * 3.1], [1, 0.45, 0.15], [0.09, 0.06, 0.03])
            body *= np.minimum(times(body.size) / 0.004, 1)
            put(out, unit(body), at * RATE, weight * gain)
            size = count(rng.uniform(0.07, 0.11))
            scrape = band(rng.normal(size=size), rub_low, rub_high) * curve([(0, 0), (0.15, 1), (0.5, 0.4), (1, 0)], size)
            put(out, unit(scrape), at * RATE, rub * gain)
        moments = np.concatenate([0.004 + rng.exponential(0.02, grains // 2), roll + rng.exponential(0.028, grains - grains // 2)])
        return out + ticks(rng, n, moments, grain_gain * rng.lognormal(-0.8, 0.7, grains), grain_low, grain_high, longest)
    return make


def step_boards(rng, n):
    """A boot on planks over a hollow: the board booms, its nail ticks."""
    out = np.zeros(n)
    low = rng.uniform(88, 118)
    for at, gain in ((0.003, 1.0), (rng.uniform(0.07, 0.1), 0.5)):
        hit = np.convolve(contact(rng, 0.006, 2600), ring(count(0.18), low * np.array([1, 1.9, 2.8, 4.3, 6.4]), [1, 0.8, 0.5, 0.3, 0.12], [0.16, 0.12, 0.09, 0.06, 0.04], rng.uniform(0, 6, 5)))
        put(out, unit(hit), at * RATE, gain)
    return outdoors(out + 0.12 * ticks(rng, n, [0.004, 0.09], [1, 0.6], 1500, 4500), "boards", 0.35)


def step_water(rng, n):
    """A foot into a hand of water: the slap, the hole closing with a gulp, drops falling back."""
    slap = band(rng.normal(size=n), 300, 5200, 1) * curve([(0, 0), (0.02, 1), (0.12, 0.35), (0.5, 0.08), (1, 0)], n)
    gulp = bubbles(rng, n, 0, 260, 900, False, moments=rng.uniform(0.03, 0.14, 7))
    drops = bubbles(rng, n, 0, 1300, 6000, False, moments=0.05 + rng.exponential(0.09, 60).clip(0, n / RATE - 0.2))
    return unit(slap) + 0.55 * unit(gulp) + 0.6 * unit(drops)


def wade(rng, n):
    """A leg pushed through knee deep water: it swells and swirls, is lifted out, and drops run off."""
    push = curve([(0, 0), (0.22, 1), (0.42, 0.45), (0.56, 0.6), (1, 0)], n)
    swirl = moving_noise(rng, n, lambda w, f: (g := push[int(w * n)]) * (bump(f, 380 + 420 * g, 2.2) + 0.3 * bump(f, 2200, 2.4)), circle=False)
    seconds = n / RATE
    gulps = bubbles(rng, n, 0, 230, 1100, False, moments=rng.uniform(0.1, 0.55, 22) * seconds)
    drops = bubbles(rng, n, 0, 1100, 5200, False, moments=rng.uniform(0.5, 0.85, 34) * seconds)
    return swirl + 1.1 * gulps / np.std(gulps) * 0.6 + 0.35 * drops / np.std(drops)


def land(rng, n):
    """Two feet and the weight of a body on soft ground, and what is carried shaken."""
    out = np.zeros(n)
    for at, gain in ((0.002, 1.0), (rng.uniform(0.018, 0.035), 0.7)):
        thud = ring(count(0.25), rng.uniform(0.94, 1.06) * np.array([62, 95, 145, 220]), [1, 0.8, 0.45, 0.2], [0.2, 0.15, 0.1, 0.06])
        put(out, unit(thud * np.minimum(times(thud.size) / 0.004, 1)), at * RATE, gain)
        scuff = band(rng.normal(size=count(0.09)), 250, 2600) * np.exp(-times(count(0.09)) / 0.02)
        put(out, unit(scuff), at * RATE, 0.4 * gain)
    cloth = band(rng.normal(size=n), 700, 4000) * curve([(0, 0), (0.12, 1), (0.4, 0.3), (1, 0)], n)
    return out + 0.05 * cloth


STEPS = {
    "grass": step(70, 0.5, 0.45, 900, 7000, 34, 3000, 9000, 0.4),
    "litter": step(66, 0.45, 0.3, 600, 5000, 110, 1500, 8000, 0.85, 0.008),
    "sand": step(58, 0.55, 0.75, 350, 3200, 60, 2200, 6500, 0.16, 0.003, 0.11),
    "gravel": step(85, 0.4, 0.25, 900, 6000, 85, 1500, 6500, 0.95, 0.007),
    "rock": step(120, 0.5, 0.18, 1200, 6000, 14, 1800, 7000, 0.6, 0.003, 0.075),
    "boards": step_boards,
    "water": step_water,
}


# ---- plants that are pushed aside ------------------------------------------------------------------------------------

def brush(low, high, how_many, thin, twigs):
    def make(rng, n, hard):
        """A body goes through: stems bend, leaves slide off cloth in two or three strokes; hard is quicker and snaps twigs."""
        strokes = [(rng.uniform(0.12, 0.25), 1.0), (rng.uniform(0.4, 0.55), rng.uniform(0.5, 0.9))] + ([(rng.uniform(0.62, 0.75), 0.6)] if hard else [])
        t = np.arange(n) / n
        push = sum(g * np.exp(-0.5 * ((t - at) / (0.07 if hard else 0.11)) ** 2) for at, g in strokes) * np.sin(np.pi * t) ** 0.5
        rub = moving_noise(rng, n, lambda w, f: (g := push[int(w * n)]) * (bump(f, (low * high) ** 0.5 * (0.8 + 0.5 * g), 2.2) + thin * bump(f, high, 1.5) + 0.2 * bump(f, 420, 1.8)), hop=120, circle=False)
        k = how_many * (2 if hard else 1)
        at = rng.uniform(0, n, 6 * k)
        at = at[rng.random(6 * k) < push[at.astype(int)] ** 1.5][:k]
        out = rub + 1.4 * ticks(rng, n, at / RATE, rng.lognormal(-0.8, 0.7, at.size), low, high * 1.4, 0.006)
        if twigs and hard:
            for at in rng.uniform(0.15, 0.6, rng.integers(1, 3)):
                put(out, snap_body(rng, rng.uniform(1100, 2200)), at * n, 2.2)
        return out
    return make


BRUSH = {"grass": brush(3000, 9000, 160, 0.5, False), "fern": brush(2000, 6500, 130, 0.3, False), "bush": brush(1200, 6500, 170, 0.3, True)}


# ---- wood ------------------------------------------------------------------------------------------------------------

def snap_body(rng, hertz):
    """Dry wood that parts: two or three cracks a few milliseconds apart, each ringing for a hundredth of a second."""
    out = np.zeros(count(0.09))
    at = 0.0
    for gain in (0.5, 1.0, 0.35)[: rng.integers(2, 4)]:
        crack = np.convolve(contact(rng, 0.003, 14000), ring(count(0.03), hertz * np.array([1, 1.7, 2.6, 4.1]), [1, 0.7, 0.5, 0.3], [0.015, 0.012, 0.009, 0.006], rng.uniform(0, 6, 4)))
        put(out, unit(crack), at * RATE, gain)
        at += rng.uniform(0.004, 0.016)
    return out


def twig(rng, n):
    out = np.zeros(n)
    put(out, snap_body(rng, rng.uniform(900, 1900)), 60)
    return outdoors(out, "wood", 0.2)


def axe(rng, n):
    """Steel into a standing trunk: a click of the edge, the trunk's thud and knock, chips falling, the wood answering."""
    out = np.zeros(n)
    trunk = rng.uniform(150, 185)
    body = np.convolve(contact(rng, 0.008, 5000), ring(count(0.25), trunk * np.array([1, 2.1, 3.4, 5.2, 7.7]), [1, 0.9, 0.7, 0.4, 0.2], [0.18, 0.13, 0.09, 0.06, 0.04], rng.uniform(0, 6, 5)))
    put(out, unit(body), 80, 1)
    put(out, unit(contact(rng, 0.004, 9000)), 60, 0.45)
    put(out, ring(count(0.12), [2740, 4390], [1, 0.6], [0.06, 0.04]) * np.minimum(times(count(0.12)) / 0.001, 1), 70, 0.05)
    k = 9
    return outdoors(out + ticks(rng, n, 0.12 + rng.exponential(0.12, k), 0.07 * rng.lognormal(-0.3, 0.5, k), 1200, 4000, 0.008), "wood", 0.32)


def creak(lowest, rates, length):
    def make(rng, n):
        """Wood that sticks and slips under load: a run of small jerks through the body of the beam."""
        where = np.linspace(0, 1, 2000)
        rate = np.exp(np.interp(where, np.linspace(0, 1, len(rates)), np.log(rates))) * rng.uniform(0.9, 1.1)
        turns = np.cumsum(rate) * length / 2000
        k = int(turns[-1])
        moments = np.interp(np.arange(1, k + 1) + rng.normal(0, 0.09, k), turns, where * length)
        push = np.zeros(n)
        for at in moments:
            put(push, contact(rng, 0.003, rng.uniform(2500, 7000)), at * RATE, (np.sin(np.pi * np.clip(at / length, 0, 1)) ** 0.7 + 0.08) * rng.lognormal(0, 0.3))
        modes = lowest * np.array([1, 1.63, 2.4, 3.3, 4.7, 6.2, 8.4]) * rng.normal(1, 0.03, 7)
        body = ring(count(0.12), modes, [0.7, 1, 0.9, 0.8, 0.5, 0.35, 0.2], np.clip(9 / modes, 0.008, 0.06), rng.uniform(0, 6.28, 7))
        return fftconvolve(push, body)[:n]
    return make


def tree_creak(rng, n):
    return outdoors(creak(rng.uniform(170, 260), rng.choice([[14, 34, 22], [9, 22, 40], [30, 18, 11]]), 0.62 * n / RATE)(rng, n), "wood", 0.3)


def tree_crash(rng, n):
    """A trunk goes: fibres tear faster and faster, the crown rushes down, the ground takes it, branches break and settle."""
    out = np.zeros(n)
    seconds = n / RATE
    land = 0.47 * seconds
    tears = 0.05 + (land - 0.5) * rng.uniform(0, 1, 60) ** 0.55
    for at in tears:
        put(out, snap_body(rng, rng.uniform(350, 1300)), at * RATE, rng.uniform(0.1, 0.5) * (0.35 + 0.65 * at / land))
    groan = creak(120, [8, 16, 45, 90], land * 0.8)(rng, count(land))
    put(out, unit(groan), 0, 0.5)
    fall = curve([(0, 0), (0.2, 0.05), (0.44, 0.9), (0.48, 1), (0.6, 0.4), (0.8, 0.1), (1, 0)], n)
    out += 0.16 * fall * moving_noise(rng, n, lambda w, f: bump(f, 900 + 2600 * fall[int(w * n)], 2.8) + 0.4 * bump(f, 300, 2), circle=False)
    for at, gain in ((land, 1.0), (land + 0.16, 0.55), (land + 0.52, 0.3)):
        thud = ring(count(0.7), [41, 63, 88, 130], [1, 0.9, 0.6, 0.35], [0.6, 0.45, 0.35, 0.2]) * np.minimum(times(count(0.7)) / 0.006, 1)
        put(out, unit(thud), at * RATE, 1.1 * gain)
        put(out, unit(band(rng.normal(size=count(0.35)), 60, 900) * np.exp(-times(count(0.35)) / 0.08)), at * RATE, 0.7 * gain)
    for at in land + rng.exponential(0.35, 45):
        put(out, snap_body(rng, rng.uniform(500, 1900)), at * RATE, rng.uniform(0.08, 0.5) * np.exp(-(at - land) / 0.9))
    return outdoors(out, "wood", 0.35)


def door(rng, n):
    """Iron hinges and a wooden leaf: the pitch climbs and sinks with the hand's speed, a wooden bump at the end."""
    out = creak(rng.uniform(300, 380), [35, 95, 150, 60], 0.68 * n / RATE)(rng, n)
    out = unit(out)
    put(out, unit(np.convolve(contact(rng, 0.007, 2200), ring(count(0.2), [115, 210, 340], [1, 0.7, 0.4], [0.14, 0.1, 0.07]))), 0.78 * n, 0.65)
    return outdoors(out, "boards", 0.45)


def berries(rng, n):
    """A hand among leaves, and the stem of a berry that parts with a small pop."""
    out = 0.3 * unit(BRUSH["bush"](rng, n, False))
    for at in (rng.uniform(0.3, 0.4), rng.uniform(0.6, 0.72)):
        pop = ring(count(0.03), [rng.uniform(750, 1050), 1900], [1, 0.4], [0.022, 0.012]) * np.minimum(times(count(0.03)) / 0.0008, 1)
        put(out, pop, at * n, 0.8)
        put(out, contact(rng, 0.002, 7000), at * n, 0.6)
    return out


# ---- the coast -------------------------------------------------------------------------------------------------------

def sail(rng, n):
    """Canvas that fills: a few heavy flaps and the rub of the cloth."""
    out = np.zeros(n)
    at = 0.03
    while at < 0.8 * n / RATE:
        size = count(rng.uniform(0.12, 0.22))
        flap = band(rng.normal(size=size), 70, 900) * np.exp(-times(size) / 0.035) + 0.3 * band(rng.normal(size=size), 1200, 5000) * np.exp(-times(size) / 0.02)
        put(out, unit(flap), at * RATE, rng.uniform(0.4, 1))
        at += rng.uniform(0.11, 0.3)
    return out + 0.05 * moving_noise(rng, n, lambda w, f: np.sin(np.pi * w) * bump(f, 1700, 2.4), circle=False)


def rope(rng, n):
    """A wet rope taking the weight of a boat on its post."""
    return creak(rng.uniform(420, 560), rng.choice([[28, 60, 36], [50, 32, 20]]), 0.75 * n / RATE)(rng, n) + 0.0


def foghorn(rng, n):
    """A lighthouse's reed horn: 3 s near 150 Hz, brassy, that drops to a grunt when the air is shut off; the bay answers."""
    x = voice(rng, 3.4, [(0, 128), (0.03, 152), (0.9, 150), (0.93, 88), (1, 80)], [(330, 1.8, 1), (900, 1.4, 0.42), (190, 1, 0.8)],
              [(0, 0), (0.05, 1), (0.89, 1), (0.92, 0.6), (0.98, 0.5), (1, 0)], rough=0.004, breath=0.05, partials=24)
    out = np.zeros(n)
    put(out, x, 0, 1)
    for late, gain, dull in ((0.62, 0.22, 900), (1.35, 0.13, 650), (2.3, 0.07, 450)):
        put(out, band(x, 0, dull), late * RATE, gain)
    return outdoors(out, "wood", 0.3)


# ---- the list --------------------------------------------------------------------------------------------------------

LOOPS = {
    "wind-leaves": (12, leaves), "wind-needles": (11, needles), "wind-grass": (8, grass), "wind-ridge": (11, ridge),
    "surf-far": (12, surf_far), "surf-wash": (9, surf_wash), "surf-pebbles": (7, pebbles), "lake": (9, lapping),
    "creek-small": (7, creek(75, 650, 3800, 0.10, 500)), "creek": (7, creek(260, 420, 3600, 0.35, 480)), "creek-big": (7, creek(700, 260, 3000, 0.95, 330)),
    "waterfall": (6, waterfall), "meadow": (10, meadow), "bees": (6, bees), "crickets": (9, crickets), "dawn": (14, chorus),
    "campfire": (8, campfire), "cabin": (7, cabin),
}
SHOTS = {f"{kind}-{i}": (0, lambda rng, n, kind=kind: bird(rng, kind)) for kind, (_, takes, _) in BIRDS.items() for i in range(1, takes + 1)}
SHOTS |= {f"step-{ground}-{i}": (0.5 if ground == "water" else 0.32, maker) for ground, maker in STEPS.items() for i in range(1, 6)}
SHOTS |= {f"brush-{plant}-{how}-{i}": (0.45 if how == "hard" else 0.6, lambda rng, n, maker=maker, how=how: maker(rng, n, how == "hard"))
          for plant, maker in BRUSH.items() for how in ("soft", "hard") for i in range(1, 5)}
for prefix, takes, seconds, maker in [
    ("gust", 3, 4.0, gust), ("surf-breaker", 4, 5.0, breaker), ("surf-hiss", 3, 2.6, backwash), ("land", 3, 0.36, land), ("wade", 4, 0.95, wade), ("twig", 4, 0.35, twig), ("axe", 4, 0.75, axe),
    ("tree-creak", 4, 1.7, tree_creak), ("tree-crash", 2, 5.2, tree_crash), ("berries", 4, 0.5, berries), ("door", 2, 1.7, door),
    ("sail", 3, 1.3, sail), ("rope", 3, 1.2, rope), ("foghorn", 1, 6.5, foghorn),
]:
    SHOTS |= {(prefix if takes == 1 else f"{prefix}-{i}"): (seconds, maker) for i in range(1, takes + 1)}


def finish_loop(name, x):
    f = np.fft.rfftfreq(x.size, 1 / RATE)
    x = np.fft.irfft(np.fft.rfft(x) * f**4 / (f**4 + 28.0**4), x.size)  # on the circle, so it adds no seam
    x = x * 10 ** ((LOOP_LOUDNESS - loudness(x, True)) / 20)
    # A few snaps and knocks stand far over their bed: they are bent, never cut.
    if true_peak(x) > PEAK:
        knee = 0.6 * PEAK
        over = np.abs(x) > knee
        x[over] = np.sign(x[over]) * (knee + (PEAK - knee) * 0.93 * np.tanh((np.abs(x[over]) - knee) / (PEAK - knee)))
    return x


def finish_shot(name, x):
    x = band(x, 32, 0)
    begins = np.argmax(np.abs(x) > 0.004 * np.abs(x).max())
    x = x[max(0, begins - 48) :]  # a sound answers at once
    ends = x.size - np.argmax(np.abs(x[::-1]) > 0.002 * np.abs(x).max())
    x = x[: min(ends + 240, x.size)]
    x[:32] *= np.linspace(0, 1, 32)
    tail = int(0.2 * x.size)
    x[x.size - tail :] *= np.cos(np.linspace(0, np.pi / 2, tail)) ** 2
    return x * min(10 ** ((SHOT_LOUDNESS - loudest(x)) / 20), PEAK / true_peak(x))


def write(name, x, loop):
    noise = np.random.default_rng(1).uniform(-0.5, 0.5, (2, x.size)).sum(axis=0) if loop else 0
    data = np.clip(np.round(x * 32767 + noise), -32768, 32767).astype("<i2").tobytes()
    for old in OUT.glob(f"{name}.*"):
        old.unlink()
    if not loop and (x.size >= RATE or name.startswith(("brush-", "wade-"))):
        subprocess.run(["ffmpeg", "-v", "error", "-f", "s16le", "-ar", str(RATE), "-ac", "1", "-i", "-", "-c:a", "libmp3lame", "-b:a", "96k",
                        "-map_metadata", "-1", "-id3v2_version", "0", "-write_xing", "0", "-fflags", "+bitexact", str(OUT / f"{name}.mp3")], input=data, check=True)
        return
    with wave.open(str(OUT / f"{name}.wav"), "wb") as file:
        file.setparams((1, 2, RATE, 0, "NONE", ""))
        file.writeframes(data)


def make(name):
    seconds, maker = (LOOPS | SHOTS)[name]
    x = maker(seeded(name), count(seconds))
    write(name, (finish_loop if name in LOOPS else finish_shot)(name, x), name in LOOPS)


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    wanted = sys.argv[1:]
    names = [n for n in LOOPS | SHOTS if not wanted or any(n == w or n.startswith(w + "-") for w in wanted)]
    with ProcessPoolExecutor(WORKERS) as pool:
        list(pool.map(make, names))
    files = [p for p in OUT.iterdir() if p.suffix in (".wav", ".mp3")]
    total = sum(p.stat().st_size for p in files)
    print(f"{len(names)} made, {len(files)} files, {total / 1e6:.2f} MB")
    assert total < LIMIT, "over the 20 MB of the pack"


if __name__ == "__main__":
    main()
