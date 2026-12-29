"""What the sea leaves on a beach, and what a light is made of: driftwood, wrack, stones, a broken crate, the beam of a lighthouse."""
import math

from kitlib import BARE, DARK, TAU, move, octaves, piece, turn, unit, vec


def limb(b, start, way, long, thick, bend, sides=7, steps=6, tip=0.25):
    """A root or a branch that wanders off, thinner and thinner, its bark long gone."""
    path, way = [vec(*start)], unit(vec(*way))
    for _ in range(steps):
        way = unit(way + vec(*(b.r.uniform(-bend, bend) for _ in range(3))))
        path.append(path[-1] + way * long / steps)
    b.tube("Drift", path, [thick * (1 + (tip - 1) * (n / steps) ** 0.8) for n in range(steps + 1)], sides, wander=0.10, kind=BARE, tone=b.r.randrange(16))
    return path


@piece("strand/drift_tree", long=5.2, thick=0.25, roots=10)
@piece("strand/drift_log", long=3.4, thick=0.17, roots=0)
def drift_log(b, long, thick, roots):
    """A trunk that was years at sea, along X, sunk a little into the sand. The large one still has its plate of roots."""
    steps = 9
    path = [vec(-long / 2 + long * n / steps, thick * 0.62 + 0.03 * math.sin(n * 1.1), 0.10 * math.sin(n * 0.55 + 1)) for n in range(steps + 1)]
    radii = [thick * (1.16 - 0.55 * n / steps) for n in range(steps + 1)]
    if roots:
        radii[0], radii[1] = thick * 1.75, thick * 1.28
    b.tube("Drift", path, radii, 13, cap_look="Endgrain", wander=0.07, kind=BARE, tone=3)
    for k in range(roots):
        a = TAU * k / roots + b.r.uniform(-0.25, 0.25)
        if math.sin(a) < -0.55:
            continue
        foot = path[0] + vec(0.05, math.sin(a) * thick * 0.8, math.cos(a) * thick * 0.8)
        limb(b, foot, (-0.75, math.sin(a) * 1.2, math.cos(a) * 1.2), b.r.uniform(0.6, 1.25), thick * b.r.uniform(0.26, 0.46), 0.34)
    for k in range(4 if roots else 2):
        n = b.r.randrange(4, steps)
        a = b.r.uniform(0.15, 0.85) * math.pi
        limb(b, path[n], (0.55, math.sin(a), math.cos(a)), b.r.uniform(0.25, 0.9), thick * 0.28, 0.25, 6, 4, 0.45)


@piece("strand/drift_branch")
def drift_branch(b):
    """A silver bough with forks, lying on its side."""
    path = limb(b, (-0.9, 0.05, 0), (1, 0.03, 0.1), 1.9, 0.055, 0.16, 7, 8, 0.35)
    for n in (2, 3, 5, 6):
        side = 1 if n % 2 else -1
        limb(b, path[n], (0.8, b.r.uniform(0.0, 0.5), side), b.r.uniform(0.35, 0.8), 0.028, 0.3, 5, 5)


@piece("strand/sticks")
def sticks(b):
    """What the last tide left of a hundred trees: sticks and chips in a band along X."""
    for _ in range(26):
        x, z, a = b.r.uniform(-1.2, 1.2), b.r.gauss(0, 0.16), b.r.gauss(0, 0.55)
        long, thick = b.r.uniform(0.10, 0.55), b.r.uniform(0.006, 0.017)
        way = vec(math.cos(a), 0, math.sin(a)) * long / 2
        rise = vec(0, b.r.uniform(-0.01, 0.03), 0)
        b.tube("Drift", [vec(x, thick, z) - way, vec(x, thick, z) + rise * 0.6, vec(x, thick, z) + way + rise], thick, 5, wander=0.15, kind=BARE, tone=b.r.randrange(16))


def pebble(b, x, z, wide, rings, sides):
    """One stone worn round by the sea, more flat than high, half in the sand."""
    first, corner = len(b.faces), len(b.points)
    size = (wide * b.r.uniform(0.75, 1.1), wide * b.r.uniform(0.42, 0.72), wide * b.r.uniform(0.6, 0.9))
    with b.at(move(x, size[1] * b.r.uniform(0.08, 0.3), z), turn("Y", b.r.uniform(0, 360)), turn("X", b.r.uniform(-14, 14))):
        b.lump("Shingle", (0, 0, 0), size, rough=0.12, rings=rings, sides=sides, square=b.r.uniform(0.05, 0.3), tone=b.r.randrange(16))
    # Nobody sees what is well under the sand.
    kept = [k for k in range(first, len(b.faces)) if max(b.points[p][1] for p in b.faces[k]) > -0.01]
    for rows in (b.faces, b.uvs, b.looks, b.sharp):
        rows[first:] = [rows[k] for k in kept]


def spread(b, count, reach, sizes, rings, sides):
    """Stones that do not lie in each other, the large ones in the middle."""
    laid = []
    wides = sorted((sizes[0] + (sizes[1] - sizes[0]) * b.r.random() ** 2.4 for _ in range(count)), reverse=True)
    for k, wide in enumerate(wides):
        for _ in range(40):
            a, r = b.r.uniform(0, TAU), reach * math.sqrt(b.r.random()) * (0.35 + 0.65 * k / count)
            x, z = math.cos(a) * r, math.sin(a) * r
            if all(math.hypot(x - p, z - q) > (wide + w) * 0.42 for p, q, w in laid):
                laid.append((x, z, wide))
                pebble(b, x, z, wide, rings, sides)
                break


@piece("strand/pebbles_a", count=34, reach=0.75)
@piece("strand/pebbles_b", count=30, reach=0.9)
def pebbles(b, count, reach):
    spread(b, count, reach, (0.035, 0.13), 4, 6)


@piece("strand/cobbles_a", count=15, reach=0.95)
@piece("strand/cobbles_b", count=12, reach=1.15)
def cobbles(b, count, reach):
    spread(b, count, reach, (0.11, 0.48), 6, 9)


@piece("strand/wrack_a", long=2.6, deep=0.34, count=64)
@piece("strand/wrack_b", long=1.3, deep=0.5, count=46)
def wrack(b, long, deep, count):
    """Kelp thrown up in a heap along X: straps that lie over each other, some still with their stalks."""
    for k in range(count):
        x, z = b.r.gauss(0, 0.30) * long, b.r.gauss(0, 0.42) * deep
        hill = 0.10 * math.exp(-((z / deep) ** 2) * 2.2) * (0.5 + 0.5 * math.sin(x * 4.0 + 1) ** 2)
        a = b.r.gauss(0, 0.75) + (math.pi if b.r.random() < 0.5 else 0)
        reach, wide, steps = b.r.uniform(0.25, 0.85), b.r.uniform(0.018, 0.055), 7
        left, right, phase = [], [], b.r.uniform(0, 6)
        for n in range(steps + 1):
            t = n / steps
            half = wide * math.sin(math.pi * (0.12 + 0.86 * t)) ** 0.7
            side = vec(-math.sin(a), 0, math.cos(a))
            height = 0.012 + hill * (0.35 + 0.65 * b.r.random()) * math.exp(-((z / deep) ** 2)) + 0.012 * math.sin(phase + n * 1.9)
            middle = vec(x, max(height, 0.008), z)
            tip = b.r.uniform(-0.35, 0.35) * half
            left.append(middle - side * half + vec(0, tip, 0))
            right.append(middle + side * half - vec(0, tip, 0))
            x, z, a = x + math.cos(a) * reach / steps, z + math.sin(a) * reach / steps, a + b.r.uniform(-0.45, 0.45)
        b.loft("Kelp", [[p, q] for p, q in zip(left, right)], closed=False, tone=b.r.randrange(16), crease=80)
        b.loft("Kelp", [[q, p] for p, q in zip(left, right)], closed=False, tone=15, crease=80, kind=DARK)
        if k % 7 == 0:
            limb_ = [vec(x + 0.1 * n, 0.03 + 0.015 * math.sin(n), z + 0.03 * math.sin(n * 1.7 + k)) for n in range(5)]
            b.tube("Kelp", limb_, [0.016, 0.014, 0.012, 0.011, 0.009], 5)


@piece("strand/crate_broken")
def crate_broken(b):
    """A crate the rocks were stronger than: one side still holds, the rest lies about it."""
    with b.at(move(0, 0.02, 0), turn("Y", 14), turn("X", -9), turn("Z", 6)):
        for k in range(5):
            x = -0.36 + 0.18 * k
            torn = k in (1, 4)
            b.board("Wood", (x, -0.08, 0), (x, 0.50 if not torn else 0.28, 0), (0, 0, 1), 0.165, 0.018, broken=(False, torn), wander=0.03)
        for y in (0.02, 0.36):
            b.beam("Wood", (-0.46, y, -0.03), (0.46, y, -0.03), 0.045, 0.045)
        for k in range(4):
            z = -0.10 - 0.15 * k
            b.board("Wood", (-0.44, 0.0, z), (0.40 - 0.13 * k, 0.0, z), (0, 1, 0), 0.135, 0.018, broken=(False, True), wander=0.03)
    for x, z, a, long in ((0.95, 0.35, 25, 0.8), (0.7, -0.75, -50, 0.7), (-0.9, 0.55, 80, 0.75), (-0.5, 0.95, 8, 0.55), (1.35, -0.2, 110, 0.6)):
        with b.at(move(x, 0.018, z), turn("Y", a), turn("Z", b.r.uniform(-4, 5))):
            b.board("Wood", (-long / 2, 0, 0), (long / 2, 0, 0), (0, 1, 0), 0.15, 0.018, broken=(b.r.random() < 0.5, True), wander=0.04)


@piece("prop/hook")
def hook(b):
    """An iron arm on a wall for a lantern: the wall at Z = 0, the eye at Z = 0.24, Y = 0."""
    b.beam("Rust", (0, -0.17, 0.006), (0, 0.06, 0.006), 0.034, 0.008, up=(0, 0, 1), chamfer=0.002)
    b.tube("Rust", [(0, 0.03, 0.008), (0, 0.045, 0.12), (0, 0.035, 0.22), (0, 0.012, 0.243), (0, -0.006, 0.232)], [0.007, 0.0065, 0.006, 0.005, 0.0045], 6)
    b.tube("Rust", [(0, -0.13, 0.01), (0, -0.05, 0.08), (0, 0.035, 0.17)], 0.0055, 6)


@piece("light/beam")
def beam_of_light(b):
    """What air shows of a beam, one metre long along -Z and one wide at its far end. The shader does the rest."""
    b.loft("Beam", [[vec(math.sin(TAU * k / 20) * r, math.cos(TAU * k / 20) * r, -z) for k in range(20)] for z, r in ((0, 0.03), (0.25, 0.1475), (0.5, 0.265), (0.75, 0.3825), (1, 0.5))], caps=(False, False), crease=180)


@piece("light/halo")
def halo(b):
    """A ball one metre through. Its shader makes a soft glow of it."""
    b.lump("Halo", (0, 0, 0), (1, 1, 1), rough=0, rings=12, sides=20, square=0)
