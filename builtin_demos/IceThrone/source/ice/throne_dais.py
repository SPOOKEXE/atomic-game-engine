"""The throne's platform with its two sweeping stairs (`dais`) and its balustrades (`dais-rail`), modelled in place.

Blender axes: platform x -5..5, y 13..20, top z 2.4; the front bows out to y 13 in the middle and y 14.1 at the corners.
Each stair sweeps on a circle round (+-0.6, 11) from (+-7, 11, 0) up to the platform's side: 15 risers of 0.16, treads 0.36, 2 wide.
The front rail leaves the middle open from x -2.2 to 2.2, so the throne stays in view.
"""
import math
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import icelib
from throne_lib import *

TOP, RISE, STEPS = 2.4, 0.16, 15
BOW, BOW_Y = 11.9, 24.9  # the front is an arc of this radius round (0, BOW_Y)
HALF = BOW * math.asin(5 / BOW)  # half the front along its arc
CX, CY, IN, OUT = 0.6, 11.0, 5.4, 7.4
TREAD = 3.2  # degrees
LAST = TREAD * (STEPS - 1)


def bow(p):
    """Bends a flat front (x along the arc, y proud when negative) onto the platform's curve."""
    a, r = p.x / BOW, BOW - p.y
    return (r * math.sin(a), BOW_Y - r * math.cos(a), p.z)


def swing(r, degrees, z=0.0):
    """A point of the east stair."""
    a = math.radians(degrees)
    return Vector((CX + r * math.cos(a), CY + r * math.sin(a), z))


def pitch(degrees):
    """Height of the line over the noses of the steps."""
    return max(RISE, min(TOP, RISE * (degrees / TREAD + 1)))


def reach(r):
    """Where the circle r of the stair meets the platform's side x = 5."""
    return math.degrees(math.acos((5 - CX) / r))


def line(a, b, y, z, step=0.33):
    n = max(1, round(abs(b - a) / step))
    return [Vector((a + (b - a) * i / n, y, z)) for i in range(n + 1)]


def outline():
    """The floor of the platform with the notches of the stairs, drawn as a wall plan (z is y)."""
    east = [Vector((BOW * math.sin(a), 0, BOW_Y - BOW * math.cos(a))) for a in [HALF / BOW * i / 12 for i in range(13)]]
    corner = reach(IN)
    for i in range(1, 5):
        p = swing(IN, corner + (LAST - corner) * i / 4)
        east.append(Vector((p.x, 0, p.y)))
    end = reach(OUT)
    for i in range(5):
        p = swing(OUT, LAST + (end - LAST) * i / 4)
        east.append(Vector((p.x, 0, p.y)))
    east.append(Vector((5, 0, 20)))
    return [Vector((-p.x, 0, p.z)) for p in east[:0:-1]] + east


def cell(plan, low, high):
    """The part of a plan inside a rectangle."""
    for axis, limit, keep in (("x", low[0], 1), ("x", high[0], -1), ("z", low[1], 1), ("z", high[1], -1)):
        out = []
        for a, b in zip(plan, plan[1:] + plan[:1]):
            da, db = (getattr(a, axis) - limit) * keep, (getattr(b, axis) - limit) * keep
            if da >= 0:
                out.append(a)
            if (da > 0) != (db > 0) and abs(da - db) > 1e-9:
                out.append(a.lerp(b, da / (da - db)))
        plan = [p for i, p in enumerate(out) if (p - out[i - 1]).length > 0.03]
        if len(plan) < 3:
            return None
    return plan


def shrink(plan, by):
    """Moves every side of an anticlockwise plan inward."""
    out = []
    for i, p in enumerate(plan):
        a, b = (p - plan[i - 1]).normalized(), (plan[(i + 1) % len(plan)] - p).normalized()
        na, nb = Vector((-a.z, 0, a.x)), Vector((-b.z, 0, b.x))
        n = (na + nb).normalized()
        out.append(p + n * by / max(n.dot(na), 0.4))
    return out


def area(plan):
    return sum(a.x * b.z - b.x * a.z for a, b in zip(plan, plan[1:] + plan[:1])) / 2


def field_plan(by):
    """The tiled field: the bow in front, and the landings of the stairs as cut corners."""
    a0 = HALF / BOW - by / BOW * 2.4
    front_ = [Vector(((BOW - by) * math.sin(a), 0, BOW_Y - (BOW - by) * math.cos(a))) for a in [-a0 + 2 * a0 * i / 20 for i in range(21)]]
    lip, far = swing(IN + by, LAST + 2.2 + by * 5), swing(OUT - by, LAST + 2.2 + by * 5)
    east = [Vector((lip.x, 0, lip.y)), Vector((far.x, 0, far.y)), Vector((5 - by, 0, 17.1 + by * 0.5)), Vector((5 - by, 0, 20 - by))]
    return front_ + east + [Vector((-p.x, 0, p.z)) for p in east[::-1]]


def floor(pile):
    plan = outline()
    if area(plan) < 0:
        plan.reverse()
    plate(pile, "IceDark", [shrink(plan, 0.02)], -TOP + 0.02, 0.05, 0.004, FLOOR)
    field = field_plan(0.42)
    for i in range(-6, 6):
        for j in range(12, 21):
            piece = cell(field, (i + 0.006, j + 0.006), (i + 0.994, j + 0.994))
            if piece and area(piece) > 0.05:
                plate(pile, "Ice", [piece], -TOP - pile.rng.uniform(0, 0.003), 0.04, 0.012, FLOOR)
    # A dark border with a silver line runs round the field.
    rim = field_plan(0.21)
    sweep(pile, "Silver", [Vector((p.x, p.z, TOP)) for p in rim], [(-0.03, 0.0), (-0.024, 0.006), (0.024, 0.006), (0.03, 0.0)], up=(0, 0, 1), closed=True)


def front(pile):
    flat = Pile(31)
    # Base and cornice.
    base = [(0.0, -0.02), (0.0, 0.16), (0.09, 0.16), (0.12, 0.13), (0.19, 0.13), (0.24, 0.08), (0.27, 0.08), (0.31, 0.0)]
    sweep(flat, "IceDark", line(-HALF, HALF, 0, 0), base)
    crown = [(-0.24, 0.0), (-0.21, 0.05), (-0.17, 0.05), (-0.13, 0.11), (-0.10, 0.14), (-0.03, 0.14), (0.0, 0.11), (0.0, -0.10)]
    sweep(flat, "IceDark", line(-HALF, HALF, 0, TOP), crown)
    sweep(flat, "Silver", line(-HALF, HALF, -0.05, TOP - 0.19), vee(0.018, 0.014))
    # The frieze of runes between two rolls.
    sweep(flat, "IceDark", line(-HALF, HALF, 0, 1.80), [(-0.06, 0), (-0.04, 0.05), (0.0, 0.065), (0.03, 0.04), (0.05, 0.012), (0.36, 0.012), (0.38, 0.03)])
    k = 0
    for i in range(41):
        x = -HALF + 0.18 + (2 * HALF - 0.36) * i / 40
        if i % 5 == 0:
            flake(flat, "Silver", 0.10, "star", 0.018, 0.014, at(x, -0.012, 2.0))
        else:
            rune(flat, k, 0.19, at(x, -0.012, 2.0))
            k += 1
    # Bays: the niche in the middle, three blind arches each side between buttresses.
    niche = arch(0.80, 0.92, 0.72, 0.30, steps=9)
    wall = [Vector(p) for p in ((-1.24, 0, 0), (-1.24, 0, 1.78), (1.24, 0, 1.78), (1.24, 0, 0))]
    plate(flat, "IceDark", [wall, niche], 0.0, 0.12, 0.01)
    for by, y, look_ in ((0.10, -0.01, "IceDark"), (0.02, 0.05, "Ice")):
        sweep(flat, look_, arch(0.80, 0.92, 0.72, 0.28, by, 9), [(-0.05, 0), (-0.04, 0.05), (-0.01, 0.075), (0.03, 0.06), (0.05, 0.0)], place=at(0, y, 0))
    sweep(flat, "Silver", arch(0.80, 0.92, 0.72, 0.28, 0.17, 9), vee(0.02, 0.014))
    inner = arch(0.80, 0.92, 0.72, 0.28, steps=9)
    sweep(flat, "IceDark", inner, [(0.0, -0.95), (0.0, -0.08)])
    plate(flat, "IceDark", [inner], 0.95, 0.02, 0.002)
    box(flat, "IceDark", (-0.82, 0.02, 0.1), (0.82, 0.96, 0.31), 0.01)
    for m, spread, tall, count, r, look_ in (((0, 0.5, 0.28), 0.28, 1.02, 7, 0.095, "Ice"), ((-0.42, 0.42, 0.28), 0.2, 0.55, 6, 0.06, "IceClear"), ((0.44, 0.40, 0.28), 0.2, 0.62, 6, 0.06, "IceClear")):
        cluster(flat, look_, m, spread, tall, count, r, 0.45, edge=0.14)
    for x, z in ((-0.18, 0.45), (0.16, 0.38), (0.02, 0.55)):
        crystal(flat, "Rune", (x, 0.72, 0.3), (x * 1.8, 0.80, 0.3 + z * 1.3), 0.045)
    rime(flat, line(-0.75, 0.75, 0.1, 0.31), 0.06, 0.07, 70)
    # The keystone over the niche, and a low crest of crystals on the open edge in front of the throne.
    lathe(flat, "IceDark", [(0.20, 0), (0.20, 0.13), (0.15, 0.18), (0, 0.18)], 6, at(0, 0, 1.72) @ UPRIGHT, phase=30, caps=(False, False))
    flake(flat, "Silver", 0.135, "fern", 0.02, 0.018, at(0, -0.18, 1.72))
    for i in range(19):
        x = (i - 9) * 0.215
        tall = 0.13 + 0.07 * (i % 2) + 0.10 * max(0, 1 - abs(x) / 0.5)
        for d, k in ((0, 1.0), (-0.05, 0.6), (0.05, 0.6)):
            crystal(flat, "Ice", (x + d, 0.04, TOP - 0.02), (x + d * 2, 0.02, TOP + tall * k), 0.030 * (0.5 + k / 2), tip=0.4)
    centres = (1.88, 3.16, 4.44)
    for s in (-1, 1):
        for i, c in enumerate(centres):
            hole = arch(0.40, 0.92, 0.55, 0.34, steps=7)
            edge = [Vector(p) for p in ((-0.64, 0, 0), (-0.64, 0, 1.78), (0.64, 0, 1.78), (0.64, 0, 0))]
            bay = at(s * c)
            plate(flat, "IceDark", [edge, hole], 0.0, 0.12, 0.008, bay)
            plate(flat, "Ice", [arch(0.40, 0.92, 0.55, 0.33, 0.01, 7)], 0.09, 0.02, 0.002, bay)
            sweep(flat, "IceDark", arch(0.40, 0.92, 0.55, 0.32, 0.05, 7), [(-0.05, -0.02), (-0.04, 0.03), (-0.01, 0.05), (0.03, 0.035), (0.05, 0.0)], place=bay)
            sweep(flat, "Silver", arch(0.40, 0.92, 0.55, 0.32, 0.12, 7), vee(0.014, 0.010), place=bay)
            # Two lancets and a flake fill the panel.
            for t in (-0.2, 0.2):
                sweep(flat, "IceDark", arch(0.17, 0.72, 0.26, 0.33, steps=5), bar(0.03, 0.04), place=bay @ at(t, 0.09, 0))
            flake(flat, "Silver", 0.16, "fern", 0.02, 0.018, bay @ at(0, 0.09, 1.10))
            rune(flat, i * 2 + (s > 0), 0.22, bay @ at(-0.2, 0.09, 0.60), "Silver", lift=0.012)
            rune(flat, i * 2 + 5, 0.22, bay @ at(0.2, 0.09, 0.60), "Silver", lift=0.012)
        for c in (1.24, 2.52, 3.80, 5.06):
            post = at(s * c)
            for low, high, w, d in ((0.0, 0.42, 0.11, 0.24), (0.42, 1.30, 0.085, 0.17), (1.30, 1.80, 0.065, 0.11)):
                rings = [[Vector((x, y, z)) for x, y in ((-w + c1, 0), (-w + c1, -d + 0.04 + c1), (-w + 0.04 + c1, -d + c1), (w - 0.04 - c1, -d + c1), (w - c1, -d + 0.04 + c1), (w - c1, 0))] for z, c1 in ((low, 0.0), (high - 0.05, 0.0), (high, 0.03))]
                flat.add("IceDark", *loft(rings), post)
            stroke(flat, "Silver", (0, 0.5), (0, 1.22), 0.022, 0.012, post @ at(0, -0.17, 0))
        icicles(flat, (s * 1.2, -0.13, 2.22), (s * 5.1, -0.13, 2.22), 26, 0.20)
    pile.merge(flat, bend=bow)


def stair(pile):
    """The east stair, its two stringers and the side of the platform beyond it."""
    side = Pile(41)
    for i in range(STEPS - 1):
        a, b, high = i * TREAD, (i + 1) * TREAD, RISE * (i + 1)
        spots = [a + (b - a) * k / 2 for k in range(3)]

        def plan(z, out=0.0, trim=0.0):
            back_ = [t if k else a - math.degrees(out / 6.4) for k, t in enumerate(spots)]
            return [swing(IN + trim, t, z) for t in back_] + [swing(OUT - trim, t, z) for t in back_[::-1]]

        side.add("IceDark", *loft([plan(high - RISE - 0.01), plan(high - 0.045)], caps=(False, False)))
        side.add("Ice", *loft([plan(high - 0.05, 0.012), plan(high - 0.038, 0.03), plan(high - 0.012, 0.03), plan(high, 0.016)], caps=(True, True)))
        sweep(side, "Silver", [swing(r, a - 0.02, high) + (swing(r, a + 1, 0) - swing(r, a, 0)) * 0.5 for r in (IN + 0.28, (IN + OUT) / 2, OUT - 0.28)], [(-0.012, 0), (0, 0.004), (0.012, 0)], up=(0, 0, 1))
    low = -3.2
    for r0, r1, end in ((OUT, OUT + 0.24, reach(OUT)), (IN - 0.22, IN, reach(IN) - 0.6)):
        rows = []
        angles = [low + (end - low) * i / 22 for i in range(23)]
        for t in angles:
            z = pitch(t) + 0.10
            rows.append([swing(r0, t, 0), swing(r1, t, 0), swing(r1, t, z - 0.02), swing(r1 - 0.02, t, z), swing(r0 + 0.02, t, z), swing(r0, t, z - 0.02)])
        side.add("IceDark", *loft(rows))
        face = r1 if r0 == OUT else r0
        away = 1 if r0 == OUT else -1
        for drop, w, d, look_ in ((0.0, 0.07, 0.045, "IceDark"), (-0.10, 0.02, 0.014, "Silver")):
            path = [swing(face, t, pitch(t) + 0.04 + drop) for t in angles]
            rows = [[p + (p - swing(0, 0, p.z)).normalized() * away * o + Vector((0, 0, h)) for o, h in ((0, -w / 2), (d, -w / 4), (d, w / 4), (0, w / 2))] for p in path]
            side.add(look_, *loft(rows))
        path = [swing(face, t, 0) for t in angles]
        rows = [[p + (p - swing(0, 0, 0)).normalized() * away * o + Vector((0, 0, h)) for o, h in ((0, 0), (0.09, 0), (0.09, 0.10), (0.05, 0.14), (0.0, 0.16))] for p in path]
        side.add("IceDark", *loft(rows))
    # Blind lancets climb with both stringers. `way` turns the inner wall's plan to look at the platform's front.
    for face, way, first, stop in ((OUT + 0.24, 1, 8.0, 52), (IN - 0.22, -1, 8.0, 35)):
        flat = Pile(43)
        pitch_ = math.degrees(0.52 / face)
        for i in range(int((stop - first) / pitch_)):
            t = first + i * pitch_
            s, tall = math.radians(t) * face * way, pitch(t) - 0.12
            sweep(flat, "IceDark", arch(0.20, tall - 0.33, 0.27, 0.16, steps=5), bar(0.05, 0.05), place=at(s))
            if tall > 0.95:
                rune(flat, i, 0.22, at(s, 0, tall * 0.42), "Silver", lift=0.012)
            if tall > 0.45:
                flake(flat, "Silver", 0.10, "star", 0.018, 0.014, at(s, 0, tall * (0.72 if tall > 0.95 else 0.5)))
        side.merge(flat, bend=lambda p: swing(face - p.y * way, math.degrees(p.x * way / face), p.z))
    # The platform's side from the stair back to the wall.
    end = swing(OUT, reach(OUT)).y
    wall = at(5.0, 0, 0) @ turn(90)
    plate(side, "IceDark", [[Vector((end - 0.1, 0, 0)), Vector((end - 0.1, 0, TOP - 0.1)), Vector((20.0, 0, TOP - 0.1)), Vector((20.0, 0, 0))]], 0.0, 0.1, 0.004, wall)
    for z, profile in ((0.0, [(0.0, 0.0), (0.0, 0.12), (0.12, 0.12), (0.2, 0.05), (0.24, 0.0)]), (TOP, [(-0.24, 0.0), (-0.2, 0.05), (-0.1, 0.11), (-0.03, 0.11), (0.0, 0.08), (0.0, -0.1)])):
        sweep(side, "IceDark", [Vector((end, 0, z)), Vector((20.0, 0, z))], profile, place=wall)
    for y in (17.8, 18.9):
        sweep(side, "IceDark", arch(0.36, 1.1, 0.5, 0.24, steps=6), bar(0.07, 0.05), place=wall @ at(y))
        flake(side, "Silver", 0.2, "fern", 0.026, 0.02, wall @ at(y, 0, 1.05))
    pile.merge(side)
    pile.merge(side, grow(-1, 1, 1))


def newel(pile, place, tall=1.22, r=0.15, crown=0.52):
    """A six-sided post that carries a crystal finial."""
    lathe(pile, "IceDark", [(r * 1.25, 0), (r * 1.25, 0.10), (r * 1.02, 0.16), (r * 0.92, 0.18), (r * 0.92, tall - 0.24), (r * 1.05, tall - 0.20), (r * 1.3, tall - 0.12), (r * 1.3, tall - 0.05), (r * 0.8, tall)], 6, place)
    for z in (0.20, tall - 0.26):
        lathe(pile, "Silver", [(r * 0.9, z - 0.018), (r * 1.1, z), (r * 0.9, z + 0.018)], 6, place, caps=(False, False))
    for i in range(6):
        rune(pile, i + int(place.translation.x * 3), 0.19, place @ turn(60 * i) @ at(0, -r * 0.92 * math.cos(math.pi / 6) + 0.001, tall * 0.5), "Rune" if i % 3 == 0 else "Silver", lift=0.008)
    cluster(pile, "Ice", place @ Vector((0, 0, tall - 0.03)), r * 1.2, crown, 9, 0.055, 0.75, edge=0.14)
    rime(pile, [place @ Vector((r * math.cos(a), r * math.sin(a), tall - 0.05)) for a in [TAU * i / 6 for i in range(7)]], 0.02, 0.04, 26)


def balustrade(pile, spot, length, step=0.30):
    """A run of rail. `spot(d)` gives the foot of the rail d metres along."""
    n = max(2, round(length / step))
    fine = [spot(length * i / (n * 2)) for i in range(n * 2 + 1)]

    def way(i):
        t = fine[min(i + 1, len(fine) - 1)] - fine[max(i - 1, 0)]
        return Vector((t.y, -t.x, 0)).normalized()

    for look_, profile in (
        ("IceDark", [(-0.09, 0.0), (0.09, 0.0), (0.09, 0.05), (0.06, 0.09), (-0.06, 0.09), (-0.09, 0.05)]),
        ("IceDark", [(-0.045, 0.80), (0.045, 0.80), (0.085, 0.84), (0.09, 0.88), (0.055, 0.925), (-0.055, 0.925), (-0.09, 0.88), (-0.085, 0.84)]),
        ("Silver", [(-0.016, 0.922), (0.016, 0.922), (0.010, 0.932), (-0.010, 0.932)]),
    ):
        pile.add(look_, *loft([[p + way(i) * a + Vector((0, 0, b)) for a, b in profile] for i, p in enumerate(fine)]))
    lacework(pile, spot, length, step)
    for i in range(n):
        p = spot(length * (i + 0.5) / n)
        t = spot(length * min((i + 0.6) / n, 1)) - spot(length * max((i + 0.4) / n, 0))
        face = at(*p) @ turn(math.degrees(math.atan2(t.y, t.x)))
        lathe(pile, "Ice", [(0.040, 0.08), (0.040, 0.13), (0.022, 0.17), (0.034, 0.36), (0.040, 0.44), (0.034, 0.52), (0.020, 0.68), (0.034, 0.73), (0.034, 0.81)], 6, face)
        lathe(pile, "Silver", [(0.036, 0.42), (0.052, 0.44), (0.036, 0.46)], 6, face, caps=(False, False))


def lacework(pile, spot, length, step):
    """Pointed arches under the rail, from baluster to baluster."""
    n = max(2, round(length / step))
    for i in range(n - 1):
        p, q = spot(length * (i + 0.5) / n), spot(length * (i + 1.5) / n)
        half = Vector((q.x - p.x, q.y - p.y, 0)).length / 2
        points = arch(half - 0.012, 0.62, 0.19, steps=3)
        way = (q - p) / (2 * half)
        # Follows the slope: every point rises with the foot of the rail.
        flat = Pile()
        sweep(flat, "IceDark", points, bar(0.026, 0.036, 0.008), solid=True, place=at(0, 0.018, 0))
        side = Vector((-way.y, way.x, 0))
        pile.merge(flat, bend=lambda v: p + way * (v.x + half) + side * v.y + Vector((0, 0, v.z)))


def rails(pile):
    side = Pile(51)
    # The front, bowed, from its middle post to the corner.
    a, b = 2.2, HALF - 0.1
    balustrade(side, lambda d: Vector(bow(Vector((a + d, 0.10, TOP)))), b - a)
    # The outer rail of the stair runs on over the landing; the inner one ends at the corner.
    for r, low, high in ((OUT + 0.12, -1.2, reach(OUT + 0.12)), (IN - 0.11, -1.2, reach(IN) - 1.0)):
        size = math.radians(high - low) * r
        balustrade(side, lambda d, r=r, low=low: swing(r, low + math.degrees(d / r), pitch(low + math.degrees(d / r)) + 0.09), size)
        newel(side, at(*swing(r, low - 1.6, 0)), 1.42, 0.17, 0.72)
    end = swing(OUT, reach(OUT)).y
    balustrade(side, lambda d: Vector((4.9, end + 0.1 + d, TOP)), 19.6 - end - 0.1)
    newel(side, at(4.93, end + 0.05, TOP))
    newel(side, at(*bow(Vector((HALF - 0.06, 0.10, TOP)))))
    newel(side, at(*bow(Vector((a, 0.10, TOP)))), 1.22, 0.15, 0.62)
    pile.merge(side)
    pile.merge(side, grow(-1, 1, 1))


icelib.reset()
dais, rail = Pile(30), Pile(50)
floor(dais)
front(dais)
stair(dais)
rails(rail)
shown = dais.objects("dais")
icelib.export("dais", shown)
more = rail.objects("dais-rail")
icelib.export("dais-rail", more)
NIGHT = [((-8, 2, 10), 2600, (0.6, 0.82, 1), 4.0), ((9, 5, 4), 700, (0.35, 0.5, 1), 3.0), ((0, 24, 9), 2500, (0.35, 0.85, 1), 5.0)]
if wants("front"):
    person(-2, 11.5, 0)
    look("dais-front", (0, 0.5, 2.6), (0, 14, 1.6), 32, (960, 540), 40, NIGHT)
if wants("near"):
    look("dais-near", (3.4, 8.2, 1.65), (3.2, 14, 1.3), 28, (800, 600), 40, NIGHT)
if wants("top"):
    look("dais-top", (0, 6, 14), (0, 15, 1.5), 35, (900, 700), 40, NIGHT)
if wants("landing"):
    look("dais-landing", (2.0, 17.6, 4.2), (6.0, 14.3, 2.2), 26, (800, 600), 40, NIGHT)
if wants("side"):
    look("dais-side", (13, 9, 3), (5.5, 15, 1.4), 32, (900, 600), 40, NIGHT)
