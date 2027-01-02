"""The birds of a middle European wood and coast. Rates, bands and forms follow what field guides say of each kind."""
import numpy as np

from kit import RATE, band, contact, count, note, outdoors, phrase, put, ring, unit, voice

SOFT = ((0, 0), (0.12, 1), (0.75, 0.8), (1, 0))
PEAKED = ((0, 0), (0.4, 1), (1, 0))


def chaffinch(rng):
    """Two to three seconds that run down the scale: three trills, each quicker or lower, then a flourish."""
    parts, at, top = [], 0.0, rng.uniform(0.94, 1.06)
    for repeats, gap, high, low, length in [(rng.integers(4, 7), 0.125, 6100, 4100, 0.055), (rng.integers(4, 7), 0.105, 5000, 3300, 0.06), (rng.integers(3, 6), 0.13, 4000, 2500, 0.08)]:
        for i in range(repeats):
            fall = 1 - 0.018 * i
            parts.append((at, note(rng, length, [(0, high * top * fall * 0.82), (0.2, high * top * fall), (1, low * top * fall)], SOFT), 0.45 + 0.07 * len(parts) ** 0.7))
            at += gap * rng.normal(1, 0.025)
    at += 0.02
    parts.append((at, note(rng, 0.07, [(0, 2600 * top), (0.5, 4700 * top), (1, 3200 * top)], PEAKED), 0.95))
    parts.append((at + 0.09, note(rng, 0.17, [(0, 5600 * top), (0.3, 3000 * top), (0.6, 4300 * top), (1, 2300 * top)], SOFT), 1.0))
    return phrase(parts)


def tit(rng):
    """The great tit's saw: a high short note and a lower longer one, over and over, two and a half pairs a second."""
    high, low = rng.uniform(4900, 5700), rng.uniform(3500, 3950)
    pair, parts = rng.uniform(0.33, 0.4), []
    for i in range(rng.integers(4, 7)):
        at = i * pair * rng.normal(1, 0.006)
        parts.append((at, note(rng, 0.085, [(0, high * 0.96), (0.3, high), (1, high * 0.985)], SOFT), 0.8))
        parts.append((at + 0.15, note(rng, 0.13, [(0, low * 1.05), (0.25, low), (1, low * 0.98)], SOFT), 1.0))
    return phrase(parts)


def wren(rng):
    """Four seconds without a breath, up to a hundred notes, most of them in fast trills, and very loud for its size."""
    parts, at = [], 0.0
    for piece in range(rng.integers(6, 8)):
        if piece % 2 == 0:
            for _ in range(rng.integers(3, 6)):
                a, b = rng.uniform(3800, 7600, 2)
                length = rng.uniform(0.035, 0.07)
                parts.append((at, note(rng, length, [(0, a), (rng.uniform(0.3, 0.7), b), (1, rng.uniform(3600, 6500))], PEAKED), rng.uniform(0.6, 1)))
                at += length + rng.uniform(0.02, 0.05)
        else:
            rate, high, low = rng.uniform(13, 26), rng.uniform(5200, 7600), rng.uniform(3600, 4700)
            for i in range(int(rate * rng.uniform(0.5, 0.95))):
                parts.append((at, note(rng, 0.62 / rate, [(0, high), (1, low)], SOFT), 0.6 + 0.4 * min(i / 5, 1)))
                at += 1 / rate
            at += 0.04
    return phrase(parts)


def blackbird(rng):
    """Slow full flute notes that slide into each other, then a thin hurried twitter, half as loud."""
    parts, at, home = [], 0.0, rng.uniform(1650, 2000)
    scale = np.array([0.89, 1, 1.12, 1.26, 1.335, 1.5])
    for _ in range(rng.integers(4, 7)):
        a, b = home * rng.choice(scale, 2) * rng.normal(1, 0.01, 2)
        length = rng.uniform(0.13, 0.34)
        parts.append((at, note(rng, length, [(0, a * 0.97), (0.15, a), (0.55, a * 1.01), (0.75, b), (1, b * 0.97)], SOFT, over=(0.12, 0.035, 0.01), shake=(rng.uniform(18, 30), rng.choice([0, 0.012]))), rng.uniform(0.75, 1)))
        at += length * rng.uniform(0.95, 1.12) + rng.choice([0, 0.05])
    for _ in range(rng.integers(5, 10)):
        a, b = rng.uniform(3600, 7800, 2)
        length = rng.uniform(0.025, 0.06)
        parts.append((at, note(rng, length, [(0, a), (1, b)], PEAKED, over=(0.2, 0.1)), rng.uniform(0.15, 0.35)))
        at += length + rng.uniform(0.005, 0.03)
    return phrase(parts)


def robin(rng):
    """Thin silver phrases that change their mind: high whistles, a fall, a rippling run."""
    parts, at = [], 0.0
    for _ in range(rng.integers(4, 6)):
        kind = rng.integers(3)
        if kind == 0:
            a = rng.uniform(4800, 7400)
            length = rng.uniform(0.16, 0.34)
            parts.append((at, note(rng, length, [(0, a), (1, a * rng.uniform(0.86, 1.08))], SOFT, over=(0.03,)), rng.uniform(0.4, 0.8)))
        elif kind == 1:
            a = rng.uniform(4600, 6800)
            length = rng.uniform(0.2, 0.36)
            parts.append((at, note(rng, length, [(0, a), (0.3, a * 0.72), (1, a * 0.46)], SOFT, over=(0.05,)), rng.uniform(0.7, 1)))
        else:
            rate, a = rng.uniform(11, 17), rng.uniform(2700, 4800)
            steps = rng.integers(4, 8)
            for i in range(steps):
                parts.append((at + i / rate, note(rng, 0.75 / rate, [(0, a * (1 - 0.03 * i)), (0.5, a * 1.28 * (1 - 0.03 * i)), (1, a * 0.95)], PEAKED), rng.uniform(0.6, 0.95)))
            length = steps / rate
        at += length + rng.uniform(0.02, 0.09)
    return phrase(parts)


def cuckoo(rng):
    """Two hollow notes a minor to a major third apart, the first at 660 Hz or so; one call every second and a quarter."""
    high, step = rng.uniform(640, 690), rng.uniform(1.19, 1.26)
    parts = []
    for i in range(rng.integers(3, 6)):
        at = i * rng.uniform(1.2, 1.3)
        parts.append((at, note(rng, 0.2, [(0, high * 0.96), (0.25, high), (1, high * 0.985)], ((0, 0), (0.2, 1), (0.6, 0.8), (1, 0)), over=(0.1, 0.05, 0.015), rough=0.006, breath=0.05), 0.85))
        parts.append((at + 0.42, note(rng, 0.31, [(0, high / step * 1.02), (0.2, high / step), (1, high / step * 0.985)], ((0, 0), (0.15, 1), (0.6, 0.75), (1, 0)), over=(0.12, 0.05, 0.015), rough=0.006, breath=0.05), 1.0))
    return phrase(parts)


def woodpecker(rng):
    """The great spotted woodpecker's drum: a dozen blows in under a second, quicker and weaker to the end, on a dry limb."""
    blows = rng.integers(10, 16)
    modes = np.array([1, 1.62, 2.31, 3.4, 4.9]) * rng.uniform(560, 900)
    body = ring(count(0.09), modes, [1, 0.8, 0.5, 0.3, 0.18], [0.07, 0.055, 0.045, 0.03, 0.02], rng.uniform(0, 6.28, 5))
    out, at, gap = np.zeros(count(1.0)), 0.0, 0.066
    for i in range(blows):
        blow = np.convolve(contact(rng, 0.0025, 9000), body)[: count(0.09)]
        put(out, unit(blow), at * RATE, (0.75 + 0.25 * min(i, 2) / 2) * 0.93 ** max(i - 4, 0) * rng.uniform(0.93, 1))
        at += gap
        gap *= rng.uniform(0.955, 0.98)
    return out[: count(at + 0.1)]


def crow(rng):
    """Three or four hoarse caws, a third of a second each: overtones of 500 Hz under a wide mouth, half of it noise."""
    base = rng.uniform(470, 560)
    parts, at = [], 0.0
    for i in range(rng.integers(2, 5)):
        length = rng.uniform(0.27, 0.36)
        caw = voice(rng, length, [(0, base * 0.86), (0.25, base * 1.04), (1, base * 0.8)], [(1350, 0.9, 1), (2600, 0.7, 0.45), (600, 0.8, 0.3)],
                    [(0, 0), (0.08, 0.9), (0.5, 1), (0.85, 0.6), (1, 0)], rough=0.03, growl=0.45, breath=0.75, partials=16)
        parts.append((at, caw, rng.uniform(0.85, 1) * 0.94**i))
        at += length + rng.uniform(0.2, 0.32)
    return phrase(parts)


def gull(rng):
    """A herring gull: a few long falling cries, or a run of short ones that quickens and drops."""
    parts, at, base = [], 0.0, rng.uniform(900, 1050)
    mouth = [(1900, 1.0, 1), (1050, 0.7, 0.7), (3700, 0.8, 0.35)]
    cries = rng.integers(2, 4) if rng.random() < 0.5 else rng.integers(5, 8)
    for i in range(cries):
        length = rng.uniform(0.5, 0.75) if cries < 5 else max(0.36 - 0.03 * i, 0.2)
        top = base * (1.12 if i == 0 and cries >= 5 else 1) * 0.985**i
        cry = voice(rng, length, [(0, top * 0.72), (0.16, top * 1.16), (0.55, top), (1, top * 0.68)], mouth,
                    [(0, 0), (0.12, 1), (0.6, 0.85), (1, 0)], rough=0.007, growl=0.1 * rng.random(), breath=0.14, partials=14)
        parts.append((at, cry, 1.0 if i else 0.85))
        at += length + (rng.uniform(0.12, 0.3) if cries < 5 else 0.06)
    return phrase(parts)


def pigeon(rng):
    """The wood pigeon's five coos, the second one leaned on, twice over: under 600 Hz and breathy."""
    parts, at, base = [], 0.0, rng.uniform(430, 480)
    for _ in range(2):
        for length, lift, gain, gap in [(0.28, 0.97, 0.7, 0.05), (0.5, 1.09, 1, 0.09), (0.42, 1.0, 0.85, 0.2), (0.22, 1.02, 0.6, 0.06), (0.26, 0.96, 0.7, 0.42)]:
            parts.append((at, voice(rng, length, [(0, base * lift * 0.94), (0.3, base * lift), (1, base * lift * 0.93)], [(470, 0.7, 1), (930, 0.6, 0.09)],
                                    [(0, 0), (0.25, 1), (0.7, 0.8), (1, 0)], rough=0.004, breath=0.16, partials=5, shake=(27, 0.012)), gain))
            at += length + gap
    return phrase(parts)


def owl(rng):
    """The tawny owl: one long hoot, a wait, a small one, then a wavering one that swells and falls. Near 800 Hz."""
    base = rng.uniform(760, 840)
    mouth = [(820, 0.6, 1), (1640, 0.5, 0.07), (2460, 0.5, 0.03)]
    parts = [(0.0, voice(rng, 0.75, [(0, base * 0.93), (0.3, base), (1, base * 0.9)], mouth, [(0, 0), (0.3, 0.9), (0.7, 1), (1, 0)], rough=0.003, breath=0.09, partials=4), 0.9)]
    wait = rng.uniform(1.6, 2.1)
    parts.append((wait, voice(rng, 0.12, [(0, base * 0.88), (1, base * 0.92)], mouth, [(0, 0), (0.4, 1), (1, 0)], rough=0.003, breath=0.09, partials=4), 0.4))
    long = rng.uniform(1.1, 1.35)
    n = count(long)
    shaking = voice(rng, long, [(0, base * 0.95), (0.35, base * 1.03), (1, base * 0.86)], mouth, [(0, 0), (0.3, 0.8), (0.6, 1), (1, 0)], rough=0.003, breath=0.09, partials=4, shake=(13, 0.012))
    fade = np.clip(1.4 - np.arange(n) / n * 1.8, 0, 1)
    parts.append((wait + 0.32, shaking * (1 - 0.45 * fade * (0.5 + 0.5 * np.sin(2 * np.pi * 13 * np.arange(n) / RATE))), 1.0))
    return phrase(parts)


BIRDS = {"chaffinch": (chaffinch, 4, 0.22), "tit": (tit, 3, 0.2), "wren": (wren, 3, 0.2), "blackbird": (blackbird, 5, 0.3), "robin": (robin, 4, 0.25),
         "cuckoo": (cuckoo, 2, 0.45), "woodpecker": (woodpecker, 3, 0.4), "crow": (crow, 3, 0.35), "pigeon": (pigeon, 2, 0.3), "gull": (gull, 4, 0.2), "owl": (owl, 2, 0.45)}


def bird(rng, kind):
    maker, _, wet = BIRDS[kind]
    x = unit(maker(rng))
    x = np.concatenate([x, np.zeros(count(0.35 if kind == "gull" else 0.7))])
    return band(outdoors(x, "open" if kind == "gull" else "wood", wet), 120, 0)
