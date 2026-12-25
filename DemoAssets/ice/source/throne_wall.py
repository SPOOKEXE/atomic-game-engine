"""The gothic wall behind the throne, in place: `backwall-middle` (x -5..5, 20 high), `backwall-wing` (x 5..15, 13 high)
and `backwall-wing-west`, its mirror image.

The wall's face is the plane y = 20, looking south (-Y); recesses go back to y 23.6 behind the throne.
Left bare for vines: both fields of the gable beside the great arch (x +-1.5..4.6, z 9..17) and the sides of the tall
wing panels over the galleries (x 10.9..14.1, z 4.4..11).
"""
import math
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import icelib
from throne_lib import *

FACE = 20.0
SPRING, RISE = 11.0, 8.3  # the outline of the gable
# A clustered moulding of a carved arch order: a hollow between two rolls.
ORDER = [(-0.16, -0.06), (-0.15, 0.04), (-0.10, 0.09), (-0.05, 0.07), (-0.02, 0.0), (0.03, -0.02), (0.07, 0.03), (0.09, 0.11), (0.14, 0.14), (0.18, 0.10), (0.19, -0.06)]
HOOD = [(0.0, 0.0), (0.02, 0.14), (0.08, 0.22), (0.17, 0.22), (0.24, 0.12), (0.26, 0.0)]


def on(y, x=0.0, z=0.0):
    return at(x, y, z)


def pinnacle(pile, x, y, z, width, high, crockets=4):
    """A square spire set on its corner, with crystal leaves up its edges and a crystal for a finial."""
    p = at(x, y, z)
    lathe(pile, "IceDark", [(width * 0.72, 0), (width * 0.72, width * 0.5), (width * 0.92, width * 0.66), (width * 0.92, width * 0.86), (width * 0.62, width * 1.0), (0.03, high * 0.86)], 6, p)
    lathe(pile, "Silver", [(width * 0.74, width * 0.30), (width * 0.84, width * 0.36), (width * 0.74, width * 0.42)], 6, p, caps=(False, False))
    for i in range(crockets):
        t = (i + 0.6) / crockets
        r, h = width * 0.62 * (1 - t) + 0.03 * t, width + (high * 0.86 - width) * t
        for k in range(6):
            a = TAU * k / 6
            root = Vector((r * math.cos(a), r * math.sin(a), h))
            out = Vector((math.cos(a), math.sin(a), 0.9))
            crystal(pile, "Ice", p @ root, p @ (root + out * width * (0.42 - 0.2 * t)), width * 0.085, 4, tip=0.5)
    crystal(pile, "Ice", p @ Vector((0, 0, high * 0.80)), p @ Vector((0, 0, high)), width * 0.22, edge=0.14, tip=0.4)


def shaft(pile, x, y, low, high, r, bands=1, look_="IceDark"):
    """A slim six-sided column with base, bands and a leaf capital."""
    p = at(x, y, 0)
    lathe(pile, look_, [(r * 1.7, low), (r * 1.7, low + r * 1.2), (r * 1.15, low + r * 2.2), (r, low + r * 2.6), (r, high - r * 3.2), (r * 1.25, high - r * 2.4), (r * 1.8, high - r * 0.8), (r * 1.8, high)], 6, p, phase=30)
    # The slab the arch stands on; the open ends of its mouldings sink into it.
    box(pile, look_, (x - r * 2.15, y - r * 1.75, high - r * 0.5), (x + r * 2.15, y + r * 2.6, high + r * 0.45), r * 0.2)
    for i in range(bands):
        z = low + (high - low) * (i + 1) / (bands + 1)
        lathe(pile, "Silver", [(r * 0.98, z - r * 0.5), (r * 1.35, z), (r * 0.98, z + r * 0.5)], 6, p, phase=30, caps=(False, False))
    for k in range(6):
        a = TAU * k / 6 + math.radians(30)
        root = Vector((x + r * 1.0 * math.cos(a), y + r * math.sin(a), high - r * 3.4))
        crystal(pile, "Ice", root, root + Vector((math.cos(a) * r * 1.3, math.sin(a) * r * 1.3, r * 2.6)), r * 0.34, 4, tip=0.55)


def pier(pile, x, width, stages, depth=0.5):
    """A stepped buttress on the face of the wall: (top z, share of the width, share of the depth) from below."""
    low = stages[0][0]
    for stage, (high, w, d) in enumerate(stages[1:]):
        h, k, c = width * w / 2, depth * d, 0.06
        rings = []
        for z, i in ((low, 0.0), (high - 0.35, 0.0), (high, 0.10)):
            rings.append([Vector((x + a, FACE + b, z)) for a, b in ((-h + i, 0.05), (-h + i, -k + c + i), (-h + c + i, -k + i), (h - c - i, -k + i), (h - i, -k + c + i), (h - i, 0.05))])
        pile.add("IceDark", *loft(rings, caps=(False, True)))
        tall = high - low
        if tall > 1.6 and h > 0.16:
            face = at(x, FACE - k, 0)
            sweep(pile, "IceDark", arch(h * 0.55, high - 0.35 - h * 1.6, h * 1.1, low + 0.25, steps=4), bar(0.05, 0.05), place=face)
            count = int((tall - 1.4) / 0.55)
            for i in range(min(count, 6)):
                rune(pile, i * 3 + round(x) + round(low), 0.26, face @ at(z=low + 0.75 + i * 0.55), "Rune" if stage == 1 else "Silver", lift=0.012)
        low = high


def rosette(pile, look_, radius, place, width=0.07, depth=0.12, petals=6):
    """A round window of six petals."""
    sweep(pile, look_, ring(radius, 36), bar(width * 1.4, depth * 1.2), closed=True, place=place)
    for i in range(petals):
        a = TAU * i / petals
        petal = [p + Vector((0, 0, radius * 0.04)) for p in arch(radius * 0.24, radius * 0.45, radius * 0.50, steps=5)]
        petal = [Vector((0, 0, radius * 0.14))] + petal + [Vector((0, 0, radius * 0.14))]
        sweep(pile, look_, petal, bar(width, depth), place=place @ turn(math.degrees(a), "Y"))
    sweep(pile, look_, ring(radius * 0.15, 12), bar(width * 0.8, depth * 1.1), closed=True, place=place)


def lattice(pile, half, spring, rise, foot, keep, y, count=6, width=0.10, depth=0.18, look_="IceDark"):
    """Intersecting tracery: bars that rise from the sill and bend over with the curve of the window's own arch."""
    radius = (half * half + rise * rise) / (2 * half)
    pitch_ = 2 * half / count
    for i in range(1, count):
        x = -half + i * pitch_
        for s in (-1, 1):
            curve = [Vector((x, 0, foot + (spring - foot) * k / 10)) for k in range(10)] if s > 0 else []
            for k in range(41):
                a = math.radians(80) * k / 40
                curve.append(Vector((x + s * (radius - radius * math.cos(a)), 0, spring + radius * math.sin(a))))
            for run in clip(curve, keep):
                size = max(2, int(sum((b - a).length for a, b in zip(run, run[1:])) / 0.45))
                sweep(pile, look_, thin(run, size), bar(width, depth), place=on(y))


def nearest(plan, p):
    """The point of a plan's outline closest to p, at the depth of p."""
    best, close = p, 1e9
    for a, b in zip(plan, plan[1:] + plan[:1]):
        d, q = b - a, Vector((p.x, 0, p.z))
        spot = a + d * max(0, min(1, (q - a).dot(d) / max(d.length_squared, 1e-9)))
        if (spot - q).length < close:
            best, close = Vector((spot.x, p.y, spot.z)), (spot - q).length
    return best


def courses(pile, plan, holes, low, high, tall=0.95, wide=1.9, place=None):
    """The joints between the blocks of ice, as fine raised seams on the bare wall."""
    xs = [p.x for p in plan]
    row, z = 0, low

    def bare(x, z):
        return inside(plan, x, z) and not any(inside(h, x, z) for h in holes)

    while z < high:
        for run in clip([Vector((min(xs), 0, z)), Vector((max(xs), 0, z))], bare, 0.1):
            sweep(pile, "IceDark", [run[0], run[-1]], vee(0.045, 0.014), place=place)
        x = min(xs) + wide * (0.5 if row % 2 else 1.0)
        while x < max(xs):
            shift = pile.rng.uniform(-0.12, 0.12)
            if bare(x + shift, z + 0.05) and bare(x + shift, z + tall - 0.05):
                sweep(pile, "IceDark", [Vector((x + shift, 0, z)), Vector((x + shift, 0, z + tall))], vee(0.045, 0.014), place=place)
            x += wide
        z += tall
        row += 1


def panes(pile, plan, y, step=0.5, rough=0.05, hole=None):
    """Leaded glass: small panes, each tilted a little, inside a plan."""
    xs, zs = [p.x for p in plan], [p.z for p in plan]
    rng = pile.rng
    nx, nz = max(1, round((max(xs) - min(xs)) / step)), max(1, round((max(zs) - min(zs)) / step))
    grid = {}
    for i in range(nx + 1):
        for j in range(nz + 1):
            grid[i, j] = Vector((min(xs) + (max(xs) - min(xs)) * i / nx, y + rng.uniform(-rough, rough), min(zs) + (max(zs) - min(zs)) * j / nz))
    verts, faces = [], []
    for i in range(nx):
        for j in range(nz):
            quad = [grid[i, j], grid[i + 1, j], grid[i + 1, j + 1], grid[i, j + 1]]
            if not any(inside(plan, p.x, p.z) for p in quad + [sum(quad, Vector()) / 4]):
                continue
            if hole and all(inside(hole, p.x, p.z) for p in quad):
                continue
            # Panes that reach into the doorway end at its frame.
            quad = [nearest(hole, p) if hole and inside(hole, p.x, p.z) else p for p in quad]
            for t in ((0, 1, 2), (0, 2, 3)) if (i + j) % 2 else ((0, 1, 3), (1, 2, 3)):
                faces.append(tuple(range(len(verts), len(verts) + 3)))
                verts.extend(quad[k] for k in t)
    pile.add("Glass", verts, faces, facing=(0, -1, 0))


def snowed(pile, path, count, size, place=None):
    """Frost that lies on the upper side of a ledge or an arch."""
    rime(pile, path, 0.05, size, count, place=place)


def crested(pile, path, spacing, size, place=None):
    """Crystal leaves along a coping, leaning up the slope."""
    lengths = [(b - a).length for a, b in zip(path, path[1:])]
    d = spacing / 2
    for (a, b), l in zip(zip(path, path[1:]), lengths):
        while d < l:
            p, t = a.lerp(b, d / l), (b - a).normalized()
            out = Vector((-t.z, 0, t.x))
            for k, (lean, s) in enumerate(((0.55, 1.0), (1.3, 0.62), (-0.3, 0.55))):
                way = (out + t * lean * (1 if t.z > 0 else -1)).normalized()
                crystal(pile, "Ice", p - way * 0.05, p + way * size * s, size * 0.13, 6, tip=0.42, place=place)
            d += spacing
        d -= l


def middle(pile):
    half, spring, rise = 3.0, 6.6, 6.2  # the great arch at its innermost order
    gable = arch(4.9, SPRING, RISE, 0.0, steps=18)
    steps = [(1.30, 19.92), (0.98, 20.20), (0.66, 20.50), (0.34, 20.80), (0.02, 21.10)]
    plate(pile, "IceDark", [gable, arch(half, spring, rise, 2.3, 1.42, 12)], FACE, 0.3, 0.01)
    # Orders of the arch step back into the wall, each on its own column. The front of a step reaches behind the side
    # of the next one, so no slanting look slips between them.
    for i, (by, y) in enumerate(steps):
        path = arch(half, spring, rise, spring, by, 12)
        sweep(pile, ("IceDark", "Ice", "IceDark", "IceDark", "Ice")[i], path, ORDER, place=on(y + 0.06))
        jamb = arch(half, spring, rise, 1.9, by + 0.14, 12)
        sweep(pile, "IceDark", jamb, [(0.0, -0.44), (0.0, 0.02), (0.36, 0.02)], place=on(y + 0.04))
        for s in (-1, 1):
            shaft(pile, s * (half + by), y, 2.3, spring + 0.02, 0.10, 2, "Ice" if i in (1, 4) else "IceDark")
    sweep(pile, "Silver", arch(half, spring, rise, 2.4, 1.14, 14), vee(0.04, 0.03), place=on(20.02))
    sweep(pile, "IceDark", arch(half, spring, rise, 2.2, 1.46, 14), HOOD, place=on(FACE))
    courses(pile, gable, [arch(half, spring, rise, 1.9, 1.7, 12), ring(1.05, 24, 0, 15.75)], 4.2, 19.0, place=on(FACE))
    box(pile, "IceDark", (-4.5, 19.9, 2.2), (4.5, 21.6, 2.39), 0.01)
    crested(pile, arch(half, spring, rise, spring, 1.70, 14), 0.62, 0.26, on(FACE - 0.1))
    snowed(pile, arch(half, spring, rise, spring + 1.5, 1.68, 14), 260, 0.16, on(FACE - 0.14))

    # The window: glass and tracery round the pointed niche.
    door = arch(1.55, 5.5, 2.9, 2.2, steps=10)
    window = arch(half, spring, rise, 2.2, 0.0, 14)
    rose = (0.0, 10.05, 0.92)

    def keep(x, z):
        return inside(window, x, z) and not inside(arch(1.55, 5.5, 2.9, 2.0, 0.12, 10), x, z) and math.hypot(x - rose[0], z - rose[1]) > rose[2]

    panes(pile, arch(half, spring, rise, 2.2, 0.3, 14), 21.55, 0.5, 0.05, arch(1.55, 5.5, 2.9, 2.0, 0.0, 10))
    lattice(pile, half, spring, rise, 2.4, keep, 21.44, 8, 0.10, 0.20)
    rosette(pile, "Ice", rose[2], on(21.44, 0, rose[1]), 0.08, 0.24)
    flake(pile, "Silver", 0.34, "star", 0.05, 0.05, on(21.20, 0, rose[1]))
    sweep(pile, "Ice", arch(1.55, 5.5, 2.9, 2.2, 0.10, 12), ORDER, place=on(21.30))
    sweep(pile, "IceDark", arch(1.55, 5.5, 2.9, 2.2, 0.26, 12), bar(0.16, 0.34), place=on(21.55))
    sweep(pile, "Rune", arch(1.55, 5.5, 2.9, 2.4, -0.10, 12), bar(0.03, 0.02), place=on(21.36))

    # The niche runs back to a small lit lancet over five steps.
    sweep(pile, "IceDark", door, [(0.0, -2.1), (0.0, 0.1)], place=on(21.5))
    for i, y in enumerate((22.0, 22.6, 23.2)):
        sweep(pile, "IceDark", arch(1.55, 5.5, 2.9, 2.2, -0.08, 10), bar(0.16, 0.12), place=on(y + 0.06))
    box(pile, "IceDark", (-1.6, 21.6, 2.3), (1.6, 23.7, 2.39), 0.01)
    for i in range(5):
        box(pile, "Ice", (-1.2, 22.0 + i * 0.3, 2.38), (1.2, 23.6, 2.40 + 0.16 * (i + 1)), 0.02)
    slit = arch(1.28, 5.4, 2.4, 3.2, steps=9)
    plate(pile, "IceDark", [arch(1.6, 5.5, 2.95, 2.3, steps=10), slit], 23.55, 0.1, 0.02)
    panes(pile, slit, 23.62, 0.4, 0.03)
    sweep(pile, "Ice", arch(1.28, 5.4, 2.4, 3.2, 0.04, 9), bar(0.10, 0.10), place=on(23.55))
    lattice(pile, 1.28, 5.4, 2.4, 3.2, lambda x, z: inside(slit, x, z), 23.60, 6, 0.05, 0.08)

    # The gable: a rose, a coping with crystal leaves, a great flake on the point.
    rosette(pile, "IceDark", 0.95, on(FACE, 0, 15.75), 0.09, 0.14)
    plate(pile, "Ice", [ring(0.92, 24)[::-1]], FACE - 0.012, 0.01, 0.001, at(z=15.75))
    flake(pile, "Silver", 0.36, "fern", 0.05, 0.05, on(FACE - 0.1, 0, 15.75))
    coping = arch(4.9, SPRING, RISE, SPRING - 0.1, 0.0, 18)
    sweep(pile, "IceDark", coping, [(-0.42, 0.0), (-0.36, 0.10), (-0.22, 0.12), (-0.16, 0.26), (0.06, 0.34), (0.14, 0.26), (0.14, -0.35)], place=on(FACE))
    sweep(pile, "Silver", arch(4.9, SPRING, RISE, SPRING, -0.52, 18), vee(0.04, 0.03), place=on(FACE))
    crested(pile, arch(4.9, SPRING, RISE, 13.0, 0.12, 18)[4:-4], 0.85, 0.42, on(FACE - 0.15))
    crystal(pile, "Ice", (0, FACE - 0.1, 19.2), (0, FACE - 0.1, 20.9), 0.16, edge=0.14)
    top = on(FACE - 0.30, 0, 19.72)
    flake(pile, "Silver", 0.62, "star", 0.09, 0.07, top)
    # String course and piers at the edges, which the wings butt against.
    for s in (-1, 1):
        pier(pile, s * 4.72, 0.56, [(0.0, 1, 1), (4.4, 1.0, 1.0), (9.0, 0.86, 0.8), (13.4, 0.72, 0.6)], 0.6)
        pinnacle(pile, s * 4.72, FACE - 0.18, 13.3, 0.42, 3.4)


def wing(pile):
    # The wall, open for a blind arch over the side court and a tall arch over the gallery.
    court, tall = 7.55, 12.45
    low_arch = arch(1.75, 6.4, 3.0, 0.0, steps=10)
    high_arch = arch(1.70, 8.6, 2.7, 4.1, steps=10)
    sheet = [Vector(p) for p in ((4.92, 0, 0), (4.92, 0, 12.6), (15.0, 0, 12.6), (15.0, 0, 0))]
    plate(pile, "IceDark", [sheet, [p + Vector((court, 0, 0.0)) if p.z > 0 else Vector((p.x + court, 0, 0.02)) for p in low_arch], [p + Vector((tall, 0, 0)) for p in high_arch]], FACE, 0.3, 0.01)
    holes = [[p + Vector((court, 0, 0)) for p in arch(1.75, 6.4, 3.0, 0.0, 0.75, 10)], [p + Vector((tall, 0, 0)) for p in arch(1.70, 8.6, 2.7, 4.1, 1.05, 10)]]
    courses(pile, sheet, holes, 0.6, 12.3, place=on(FACE))
    for x, z, r in ((5.85, 10.0, 0.40), (9.2, 10.0, 0.40), (7.55, 11.15, 0.55)):
        sweep(pile, "IceDark", ring(r, 24), bar(0.09, 0.07), closed=True, place=on(FACE, x, z))
        plate(pile, "Ice", [ring(r - 0.02, 24)[::-1]], FACE - 0.012, 0.01, 0.001, at(x, 0, z))
        flake(pile, "Silver", r * 0.8, "fern", r * 0.10, 0.03, on(FACE - 0.012, x, z))
    # Side court: two orders, a carved door below and tracery above.
    c = at(court)
    for i, (by, y) in enumerate(((0.30, 19.98), (0.02, 20.28))):
        sweep(pile, ("IceDark", "Ice")[i], arch(1.75, 6.4, 3.0, 6.4, by, 10), ORDER, place=c @ on(y + 0.05))
        for s in (-1, 1):
            shaft(pile, court + s * (1.75 + by), y, 0.0, 6.42, 0.10, 2, ("IceDark", "Ice")[i])
        sweep(pile, "IceDark", arch(1.75, 6.4, 3.0, 0.0, by + 0.12, 10), [(0.0, -0.44), (0.0, 0.0), (0.36, 0.0)], place=c @ on(y + 0.03))
    sweep(pile, "IceDark", arch(1.75, 6.4, 3.0, 0.0, 0.50, 12), HOOD, place=c @ on(FACE))
    crested(pile, arch(1.75, 6.4, 3.0, 6.6, 0.74, 12), 0.6, 0.22, c @ on(FACE - 0.08))
    snowed(pile, arch(1.75, 6.4, 3.0, 7.2, 0.74, 12), 130, 0.13, c @ on(FACE - 0.14))
    snowed(pile, [Vector((-1.6, 0, 4.62)), Vector((1.6, 0, 4.62))], 90, 0.12, c @ on(20.48))
    box(pile, "IceDark", (-2.2, 19.95, -0.1), (2.2, 21.1, 0.01), 0.005, c)
    door = arch(0.85, 2.25, 1.4, 0.02, steps=8)
    plate(pile, "IceDark", [arch(1.80, 6.4, 3.05, 0.0, steps=10), door], 20.55, 0.1, 0.01, c)
    panes(pile, [p + Vector((court, 0, 0)) for p in door], 20.95, 0.42, 0.03)
    sweep(pile, "IceDark", door, [(0.0, -0.45), (0.0, 0.05)], place=c @ on(20.55))
    lattice_ = Pile()
    lattice(lattice_, 0.85, 2.25, 1.4, 0.05, lambda x, z: inside(door, x, z), 20.92, 4, 0.06, 0.12)
    pile.merge(lattice_, c)
    sweep(pile, "Ice", arch(0.85, 2.25, 1.4, 0.0, 0.10, 8), ORDER, place=c @ on(20.50))
    for s in (-0.85, 0.85):
        sweep(pile, "IceDark", arch(0.62, 6.0, 1.25, 4.6, steps=8), bar(0.12, 0.14), place=c @ on(20.55, s))
        for t in (-0.29, 0.29):
            sweep(pile, "IceDark", arch(0.26, 5.6, 0.5, 4.6, steps=5), bar(0.07, 0.09), place=c @ on(20.55, s + t))
        flake(pile, "Silver", 0.26, "star", 0.04, 0.03, c @ on(20.55, s, 6.45))
    rosette(pile, "Ice", 0.55, c @ on(20.55, 0, 7.85), 0.06, 0.12)
    sweep(pile, "IceDark", [Vector((-1.7, 0, 4.5)), Vector((1.7, 0, 4.5))], [(-0.12, 0), (-0.06, 0.12), (0.04, 0.14), (0.10, 0.0)], place=c @ on(20.55))
    runes(pile, 7, 0.24, 0.42, c @ on(20.55, 0, 4.24), 3)

    # Over the gallery: a tall arch with one long framed panel in the middle and bare fields beside it.
    g = at(tall)
    for i, (by, y) in enumerate(((0.62, 19.94), (0.32, 20.22), (0.02, 20.52))):
        sweep(pile, ("IceDark", "Ice", "IceDark")[i], arch(1.70, 8.6, 2.7, 8.6, by, 10), ORDER, place=g @ on(y + 0.05))
        for s in (-1, 1):
            shaft(pile, tall + s * (1.70 + by), y, 4.2, 8.62, 0.09, 1, ("IceDark", "Ice", "IceDark")[i])
        sweep(pile, "IceDark", arch(1.70, 8.6, 2.7, 4.1, by + 0.12, 10), [(0.0, -0.44), (0.0, 0.0), (0.36, 0.0)], place=g @ on(y + 0.03))
    plate(pile, "IceDark", [arch(1.75, 8.6, 2.75, 4.1, steps=10)], 20.80, 0.05, 0.01, g)
    strip = arch(0.55, 9.0, 0.95, 4.7, steps=8)
    plate(pile, "Ice", [strip], 20.77, 0.03, 0.01, g)
    sweep(pile, "IceDark", arch(0.55, 9.0, 0.95, 4.7, 0.05, 8), ORDER, place=g @ on(20.80))
    long_ = Pile()
    lattice(long_, 0.55, 9.0, 0.95, 4.7, lambda x, z: inside(strip, x, z), 20.77, 2, 0.05, 0.05)
    pile.merge(long_, g)
    for i in range(5):
        flake(pile, "Silver", 0.20, ("fern", "star")[i % 2], 0.03, 0.03, g @ on(20.72, 0, 5.4 + i * 0.86))
    sweep(pile, "IceDark", arch(1.70, 8.6, 2.7, 4.2, 0.82, 12), HOOD, place=g @ on(FACE))

    # Cornice, cresting, piers.
    sweep(pile, "IceDark", [Vector((5.0, 0, 13.0)), Vector((15.0, 0, 13.0))], [(-0.62, 0.0), (-0.56, 0.08), (-0.40, 0.10), (-0.34, 0.20), (-0.2, 0.30), (0.0, 0.30), (0.0, -0.32)], place=on(FACE))
    sweep(pile, "Silver", [Vector((5.0, 0, 12.52)), Vector((15.0, 0, 12.52))], vee(0.05, 0.03), place=on(FACE - 0.09))
    x = 5.6
    while x < 14.9:
        tall_ = pile.rng.uniform(0.40, 0.55)
        for dx, k in ((0, 1.0), (-0.13, 0.55), (0.13, 0.5)):
            crystal(pile, "Ice", (x + dx, FACE - 0.05, 12.97), (x + dx * 2.2, FACE - 0.08, 12.97 + tall_ * k), 0.06 * (0.6 + 0.4 * k), tip=0.4)
        x += 0.62
    pier(pile, 9.98, 0.62, [(0.0, 1, 1), (4.4, 1.0, 1.0), (9.0, 0.86, 0.8), (12.4, 0.72, 0.62)], 0.55)
    pinnacle(pile, 9.98, FACE - 0.16, 12.95, 0.44, 2.9)
    pier(pile, 14.78, 0.44, [(0.0, 1, 1), (4.4, 1.0, 1.0), (9.0, 0.86, 0.8), (12.4, 0.72, 0.62)], 0.5)
    icicles(pile, (5.3, FACE - 0.2, 12.44), (14.8, FACE - 0.2, 12.44), 44, 0.55)


if __name__ == "__main__":
    icelib.reset()
    centre, east, west = Pile(60), Pile(61), Pile(61)
    middle(centre)
    wing(east)
    west.merge(east, grow(-1, 1, 1))
    for name, pile in (("backwall-middle", centre), ("backwall-wing", east), ("backwall-wing-west", west)):
        icelib.export(name, pile.objects(name))
    NIGHT = [((-14, 2, 18), 9000, (0.6, 0.82, 1), 6.0), ((12, 4, 6), 2500, (0.35, 0.5, 1), 5.0), ((0, 9, 3), 900, (0.35, 0.85, 1), 3.0)]
    if wants("front"):
        look("wall-front", (0, -16, 7), (0, 20, 9.2), 34, (1000, 760), 40, NIGHT)
    if wants("middle"):
        look("wall-middle", (2.5, 6, 4.0), (0, 21, 8.2), 30, (720, 900), 40, NIGHT)
    if wants("wing"):
        look("wall-wing", (7, 5, 3.5), (10, 20, 6.4), 30, (800, 800), 40, NIGHT)
