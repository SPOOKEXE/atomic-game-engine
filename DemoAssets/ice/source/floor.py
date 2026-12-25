"""The floors of both rooms and their carpets. Names of assets to make come after `--`; none makes all.

Pivot in the middle of the top face, top at z 0. A carpet lies on a floor, so its underside is at z 0 instead.
"""
import math
import os
import random
import sys

import bpy

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import icelib
from floor_lib import *

SHOTS = "/home/declan/.cache/ice-throne-demo/shots/surfaces/"


def ground(outline, look, z):
    """One flat sheet, the deep that shows through openings."""
    return plate(outline, look, z, 0.0, 0.0)


# --- the medallion of the throne room -----------------------------------------


def spoke_leaf(scale=1.0):
    """The pointed leaf with two curls that ends a spoke, growing along +X from (0, 0)."""
    half = smooth([(0, 0.055), (0.10, 0.075), (0.20, 0.17), (0.16, 0.30), (0.05, 0.36), (0.12, 0.42), (0.27, 0.36), (0.33, 0.24), (0.40, 0.20),
                   (0.50, 0.225), (0.60, 0.19), (0.72, 0.10), (0.86, 0.035), (0.98, 0)], 4)
    return [(x * scale, -y * scale) for x, y in half] + [(x * scale, y * scale) for x, y in half[-2::-1]]


def floor_medallion():
    made = []
    add = lambda *things: made.extend(things)
    glow, field = -0.11, -0.028
    # Night ice under all of it, so no joint shows the void.
    add(ground(rectangle(13.7, 13.7), "IceDark", -0.119))
    # The frame: two carved bands with a run of small stones between them.
    add(sweep(rectangle(13.44, 13.44), moulding([(0.05, -0.12), (0.10, -0.016), (0.16, 0.0), (0.05, -0.035), (0.13, -0.035), (0.05, -0.055)]), "IceDark", True))
    add(sweep(rectangle(12.62, 12.62), moulding([(0.05, -0.055), (0.12, 0.0), (0.04, -0.03), (0.09, -0.008), (0.05, -0.10)]), "Ice", True))
    add(sweep(rectangle(13.03, 13.03), [(-0.13, -0.052), (0.13, -0.052)], "IceDark", True))
    for half in (6.60, 6.43):
        add(sweep(rectangle(half * 2, half * 2), rounded(0.022, 0.012, foot=-0.056), "Silver", True))
    for side in range(4):
        for k in range(-20, 21):
            at = turned([(k * 0.307, -6.515)], side * math.pi / 2)[0]
            turn = side * math.pi / 2
            if k % 4 == 0:
                add(plate(turned(flake(0.075, 0.10, ((0.5, 0.26),)), turn, at), "Silver", -0.034, 0.016, 0.004))
            else:
                add(facet(turned(lens(0.21, 0.07, 6), turn, turned([(k * 0.307 - 0.105, -6.515)], turn)[0]), "Rune" if k % 2 == 0 else "IceClear", -0.052, 0.022))
    # The corners between the frame and the great ring.
    for side in range(4):
        turn = side * math.pi / 2
        corner = [(6.13, 6.13)] + [(6.13, 0.62)] + arc(6.06, 0.1025, math.pi / 2 - 0.1025, 40) + [(0.62, 6.13)]
        add(plate(turned(corner, turn), "Slab", field, 0.08, 0.012))
        aim = turn + math.pi / 4
        way = lambda r: (r * math.cos(aim), r * math.sin(aim))
        # The diagonal spoke goes on over the ring and ends as a great leaf in the corner.
        path = [way(5.98 + 0.62 * t / 6) for t in range(7)]
        add(sweep(path, moulding([(0.05, -0.05), (0.09, -0.002), (0.045, -0.026), (0.09, -0.002), (0.05, -0.05)]), "IceDark", wide=lambda t: 1.0 - 0.3 * t))
        add(sweep(path, rounded(0.022, 0.012, foot=-0.028), "Silver"))
        leaf = turned(spoke_leaf(1.95), aim, way(6.36))
        add(plate(leaf, "IceDark", 0.004, 0.06, 0.030))
        add(sweep(inset(leaf, 0.075), rounded(0.022, 0.010, foot=-0.002), "Silver", True, lift=lambda t: 0.004))
        add(facet(turned(lens(1.12, 0.22, 8), aim, way(6.80)), "Rune", 0.004, 0.016))
        for flip in (1, -1):
            add(facet(turned(lens(0.92, 0.26, 8), aim + flip * 1.05, way(6.62)), "IceClear", field, 0.030))
        for flip in (1, -1):
            curl = smooth([(4.92, 5.86), (4.35, 5.93), (3.6, 5.90), (2.85, 5.93), (2.35, 5.82), (2.32, 5.72), (2.52, 5.74)], 8)
            curl = curl if flip == 1 else [(y, x) for x, y in curl]
            add(sweep(turned(curl, turn), rounded(0.085, 0.026, foot=-0.002), "Ice", wide=lambda t: 0.35 + 1.1 * math.sin(math.pi * min(t * 1.15, 1)), lift=lambda t: field))
            for at, size in ((6, 0.46), (13, 0.40), (20, 0.34), (27, 0.28), (34, 0.20)):
                p, q = curl[at], curl[at + 1]
                aim = math.atan2(q[1] - p[1], q[0] - p[0])
                add(facet(turned(lens(size, size * 0.42, 7), turn + aim - flip * 0.62, turned([p], turn)[0]), "Ice", field, 0.016))
    # The deep under everything inside the ring, with its light.
    add(ground(circle(6.05, 72), "Deep", glow))
    # The great ring.
    add(sweep(circle(5.72, 144), moulding([(0.05, -0.10), (0.13, 0.0), (0.035, -0.03), (0.32, -0.018), (0.035, -0.03), (0.10, 0.0), (0.05, -0.10)]), "Ice", True))
    for radius in (5.905, 5.525):
        add(sweep(circle(radius, 144), rounded(0.02, 0.010, foot=-0.032), "Silver", True))
    for k in range(48):
        a = TAU * (k + 0.5) / 48
        if k % 6 not in (2, 3):
            add(*rune(k * 5 + k // 7, 0.17, (5.715 * math.cos(a), 5.715 * math.sin(a)), a - math.pi / 2, top=-0.012))
        else:
            add(facet(turned(circle(0.035, 6), a, (5.715 * math.cos(a), 5.715 * math.sin(a))), "Silver", -0.018, 0.012))
    # Eight fields between the spokes, each pierced by pointed openings.
    for k in range(8):
        turn = TAU * k / 8
        half = math.pi / 8
        gap = lambda r: math.asin(0.15 / r)
        outline = arc(5.40, gap(5.40), 2 * half - gap(5.40), 24) + list(reversed(arc(3.42, gap(3.42), 2 * half - gap(3.42), 14)))
        big = turned(lens(1.66, 1.06, 18), half, (3.62 * math.cos(half), 3.62 * math.sin(half)))
        holes = [big]
        for flip in (-1, 1):
            at = half + flip * 0.215
            holes.append(turned(lens(0.78, 0.34, 10), at + flip * 0.20, (4.52 * math.cos(at), 4.52 * math.sin(at))))
            at = half + flip * 0.225
            holes.append(turned(lens(0.60, 0.20, 8), at + flip * 0.42, (3.55 * math.cos(at), 3.55 * math.sin(at))))
        add(plate(turned(outline, turn), "Slab", -0.03, 0.08, 0.012, [turned(h, turn) for h in holes]))
        add(sweep(turned(offset(big, -0.045), turn), rounded(0.075, 0.026, foot=0), "Ice", True, lift=lambda t: -0.03))
        for r, a0 in ((5.30, 0.045), (3.52, 0.075)):
            add(sweep(turned(arc(r, a0, 2 * half - a0, 20), turn), rounded(0.022, 0.010, foot=-0.002), "Silver", lift=lambda t: -0.03))
        # A crystal flower stands in each large opening.
        for size, spread in ((1.26, 0.0), (0.86, 0.44), (0.86, -0.44), (0.52, 0.86), (0.52, -0.86)):
            add(facet(turned(lens(size, size * 0.21, 9), turn + half + spread, turned([(3.76 * math.cos(half), 3.76 * math.sin(half))], turn)[0]), "IceClear", glow, 0.05))
    # The spokes, on top of the joints of the fields.
    for k in range(8):
        turn = TAU * k / 8
        path = [(3.24 + 0.95 * t / 12, 0) for t in range(13)]
        shape = lambda t: 1.0 - 0.35 * math.sin(math.pi * t)
        add(sweep(turned(path, turn), moulding([(0.05, -0.05), (0.09, -0.002), (0.045, -0.026), (0.09, -0.002), (0.05, -0.05)]), "IceDark", wide=shape))
        add(sweep(turned(path, turn), rounded(0.022, 0.012, foot=-0.028), "Silver"))
        leaf = turned(spoke_leaf(1.42), turn, (3.94 * math.cos(turn), 3.94 * math.sin(turn)))
        add(plate(leaf, "IceDark", 0.004, 0.06, 0.030))
        add(sweep(inset(leaf, 0.060), rounded(0.018, 0.009, foot=-0.002), "Silver", True, lift=lambda t: 0.004))
        add(facet(turned(lens(0.86, 0.17, 8), turn, (4.24 * math.cos(turn), 4.24 * math.sin(turn))), "Rune", 0.004, 0.014))
    # The inner ring with its beads.
    add(sweep(circle(3.20, 108), moulding([(0.05, -0.10), (0.11, 0.0), (0.03, -0.03), (0.16, -0.03), (0.03, -0.03), (0.09, 0.0), (0.05, -0.10)]), "Ice", True))
    for k in range(60):
        a = TAU * k / 60
        add(facet(turned(circle(0.052 if k % 5 else 0.074, 6), a, (3.205 * math.cos(a), 3.205 * math.sin(a))), "Silver" if k % 5 else "Rune", -0.030, 0.026, shoulder=0.45))
    # The sixfold flower: petals in relief over the deep, thin ones between them.
    for k in range(6):
        turn = TAU * k / 6 + math.pi / 2
        petal = lens(2.38, 1.42, 24, 0.86)
        at = (0.52 * math.cos(turn), 0.52 * math.sin(turn))
        add(sweep(turned(offset(petal, 0.05), turn, at), moulding([(0.04, -0.06), (0.075, 0.0), (0.04, -0.045)]), "Ice", True))
        add(plate(turned(offset(petal, 0.10), turn, at), "Slab", -0.050, 0.03, 0.02))
        add(sweep(turned(inset(petal, 0.21), turn, at), rounded(0.022, 0.012, foot=-0.002), "Silver", True, lift=lambda t: -0.050))
        rib = [(0.10 + 1.92 * t / 10, 0) for t in range(11)]
        add(sweep(turned(rib, turn, at), rounded(0.075, 0.040, 0.2, foot=-0.052), "Ice", wide=lambda t: 1.05 - t))
        for place, size in ((0.42, 0.52), (0.78, 0.62), (1.14, 0.58), (1.50, 0.40)):
            for flip in (1, -1):
                add(facet(turned(lens(size, 0.10, 6), turn + flip * 0.62, turned([(0.52 + place, 0)], turn)[0]), "Ice", -0.050, 0.020))
        between = turn + math.pi / 6
        add(sweep(turned(offset(lens(1.56, 0.44, 14), 0.02), between, (1.36 * math.cos(between), 1.36 * math.sin(between))), rounded(0.055, 0.06, foot=-0.02), "Ice", True, lift=lambda t: -0.075))
        add(facet(turned(lens(1.26, 0.28, 10), between, (1.48 * math.cos(between), 1.48 * math.sin(between))), "IceClear", glow, 0.055))
    # The heart.
    add(sweep(circle(0.52, 48), moulding([(0.03, -0.09), (0.06, 0.0), (0.03, -0.04)]), "Silver", True))
    add(plate(circle(0.475, 48), "Slab", -0.045, 0.02, 0.01))
    add(plate(flake(0.42, 0.055), "Rune", -0.030, 0.016, 0.006))
    add(facet(circle(0.10, 6), "IceClear", -0.03, 0.028, shoulder=0.5))
    return made


# --- the round medallion of the hall ------------------------------------------


def solid(wide, deep=0.1):
    """One raised band with a broad bevel on either side: it stays a line where a grooved one breaks into dashes."""
    w = wide / 2
    return [(-w, -deep), (-w, -0.05), (-w * 0.72, -0.004), (0, 0.0), (w * 0.72, -0.004), (w, -0.05), (w, -deep)]


def floor_collar():
    """The plain ring outside `floor-round` on the platform, for the rails to stand on: it covers the drum, whose top must
    lie under everything in the medallion (0.14 down)."""
    return [sweep(circle(10.17, 120), [(-0.25, -0.2), (-0.25, -0.05), (-0.23, -0.03), (0.23, -0.03), (0.25, -0.05), (0.25, -0.2)], "IceDark", True)]


def floor_round():
    made = []
    add = lambda *things: made.extend(things)
    low = -0.10
    add(ground(circle(9.9, 96), "IceDark", low))
    # The rim and its two rows of checks.
    add(sweep(circle(9.80, 160), moulding([(0.05, -0.12), (0.10, -0.006), (0.16, 0.0), (0.04, -0.03), (0.05, -0.06)]), "Marble", True))
    add(sweep(circle(9.62, 160), rounded(0.022, 0.02, foot=-0.05), "Silver", True, lift=lambda t: -0.02))
    count = 96
    for row, (inner, outer) in enumerate(((9.28, 9.57), (8.97, 9.26))):
        for k in range(count):
            a, b = TAU * (k + 0.03) / count, TAU * (k + 0.97) / count
            shape = arc(outer, a, b, 2) + list(reversed(arc(inner, a, b, 2)))
            dark = (k + row) % 2
            add(plate(shape, "IceDark" if dark else "Marble", -0.034 if dark else -0.012, 0.03, 0.008))
    add(sweep(circle(8.80, 120), solid(0.32), "Marble", True))
    # Four bands run from the rim to the heart's ring, as aisles to the stairs and the side doors.
    for k in range(4):
        turn = math.pi / 2 * k
        path = [(5.62 + 3.10 * t / 6, 0) for t in range(7)]
        add(sweep(turned(path, turn), moulding([(0.05, -0.08), (0.15, 0.0), (0.40, -0.03), (0.15, 0.0), (0.05, -0.08)]), "Marble"))
        for step in range(4):
            r = 6.75 + step * 0.52
            add(plate(turned(flake(0.17, 0.09, ((0.56, 0.22),)), turn, (r * math.cos(turn), r * math.sin(turn))), "Silver", -0.016, 0.016, 0.004))
    # Between the aisles: panels with scales, and a flake in each.
    for k in range(4):
        turn = math.pi / 2 * k
        a = 0.075
        outline = arc(8.70, a, math.pi / 2 - a, 40) + list(reversed(arc(6.42, 0.10, math.pi / 2 - 0.10, 30)))
        add(plate(turned(outline, turn), "Slab", -0.045, 0.05, 0.012))
        # Fish scales in rows, each hung between two of the row before.
        rows, near, far = 4, 6.56, 8.54
        high = (far - near) / rows
        for row in range(rows):
            r = near + row * high
            steps = 11
            for j in range(steps + (row % 2 == 0)):
                at = a + 0.035 + (math.pi / 2 - 2 * a - 0.07) * (j + (0.0 if row % 2 == 0 else 0.5)) / steps
                half = (math.pi / 2 - 2 * a - 0.07) / steps / 2
                first, last = (0 if row % 2 == 0 and j == 0 else -1), (0 if row % 2 == 0 and j == steps else 1)
                line = [((r + high * 0.98 * math.sqrt(max(1 - t * t, 0.0))) * math.cos(at + turn + half * t), (r + high * 0.98 * math.sqrt(max(1 - t * t, 0.0))) * math.sin(at + turn + half * t))
                        for t in (math.sin(math.pi / 2 * (first + (last - first) * q / 9)) for q in range(10))]
                middle = (7.52 * math.cos(math.pi / 4 + turn), 7.52 * math.sin(math.pi / 4 + turn))
                if any(math.dist(p, middle) < 0.93 for p in line):
                    continue
                add(sweep(list(reversed(line)), rounded(0.08, 0.030, foot=-0.002), "Ice", lift=lambda t: -0.045))
                if first and last:
                    add(facet(turned(lens(0.27, 0.16, 6), at + turn, ((r + high * 0.35) * math.cos(at + turn), (r + high * 0.35) * math.sin(at + turn))), "IceDark", -0.045, 0.012))
        at = math.pi / 4 + turn
        middle = (7.52 * math.cos(at), 7.52 * math.sin(at))
        add(sweep(circle(0.92, 48, middle), rounded(0.13, 0.040, foot=0), "Marble", True, lift=lambda t: -0.045))
        add(plate(turned(flake(0.80, 0.085, ((0.58, 0.25),)), at, middle), "Silver", -0.028, 0.016, 0.006))
        add(facet(turned(circle(0.11, 6), at, middle), "Rune", -0.028, 0.02, shoulder=0.5))
    # Interlaced petals: six circles that weave through each other and through one ring.
    add(sweep(circle(6.28, 108), solid(0.34), "Marble", True))
    add(ground(circle(6.2, 90), "Deep", low + 0.004))
    # Slab closes the gores outside the weave, so the light comes only from within it.
    away = [((d + math.pi / 6) % (math.pi / 3) - math.pi / 6, d) for d in (TAU * k / 180 for k in range(180))]
    rim = [(3.05 * math.cos(d) + math.sqrt(2.62**2 - (3.05 * math.sin(d)) ** 2) + 0.12, a + math.pi / 6) for d, a in away]
    add(plate(circle(6.12, 90), "Slab", -0.075, 0.03, 0.010, [[(q * math.cos(a), q * math.sin(a)) for q, a in rim]]))
    loops = [circle(2.62, 96, (3.05 * math.cos(a), 3.05 * math.sin(a)), a) for a in (TAU * k / 6 + math.pi / 6 for k in range(6))]
    loops.append(circle(3.92, 132, phase=0.02))
    lifts = interlace(loops, 0.016)
    for path, lift in zip(loops, lifts):
        add(sweep(path, solid(0.44), "Marble", True, lift=lambda t, f=lift: f(t) - 0.016))
    # Stones in the openings of the weave.
    for k in range(6):
        a = TAU * k / 6 + math.pi / 6
        add(facet(turned(lens(1.10, 0.52, 12), a, (4.30 * math.cos(a), 4.30 * math.sin(a))), "IceClear", low, 0.055))
        for flip in (1, -1):
            add(facet(turned(lens(0.74, 0.24, 9), a + flip * 0.55, (4.26 * math.cos(a + flip * 0.05), 4.26 * math.sin(a + flip * 0.05))), "IceClear", low, 0.045))
        b = a + math.pi / 6
        # Outside the weave: a dark stone in a rim, with a snowflake cut from pale ice on it.
        at = (5.42 * math.cos(b), 5.42 * math.sin(b))
        stone = turned(circle(0.36, 24), b, at)
        add(ground(stone, "IceDark", -0.062))
        add(sweep(stone, rounded(0.09, 0.03, foot=0), "Ice", True, lift=lambda t: -0.075))
        add(plate(turned(flake(0.30, 0.10, ((0.56, 0.24),)), b, at), "Ice", -0.034, 0.03, 0.006))
        add(facet(turned(lens(0.78, 0.28, 9), b, (4.12 * math.cos(b), 4.12 * math.sin(b))), "Slab", low, 0.06))
    # The six-petalled flower of the heart.
    add(plate(circle(1.98, 72), "Slab", -0.055, 0.04, 0.012))
    add(sweep(circle(1.98, 72), moulding([(0.03, -0.06), (0.07, 0.0), (0.03, -0.05)]), "Marble", True))
    for k in range(6):
        turn = TAU * k / 6
        petal = lens(1.62, 0.86, 18, 0.80)
        at = (0.22 * math.cos(turn), 0.22 * math.sin(turn))
        add(sweep(turned(offset(petal, 0.03), turn, at), rounded(0.11, 0.05, 0.4, foot=0), "Marble", True, lift=lambda t: -0.055))
        add(facet(turned(offset(petal, 0.08), turn, at), "Ice", -0.053, 0.030, turned([(0.95, 0)], turn, at)[0]))
        add(sweep(turned([(0.10 + 1.20 * t / 6, 0) for t in range(7)], turn, at), rounded(0.055, 0.014, foot=-0.02), "Silver", lift=lambda t: -0.03))
        b = turn + math.pi / 6
        add(facet(turned(lens(0.62, 0.20, 8), b, (1.22 * math.cos(b), 1.22 * math.sin(b))), "Rune", -0.055, 0.020))
    # A stone laid over the middle, where the weave and the petals all run together at one height: it stands clear of them.
    add(plate(circle(0.50, 48), "IceDark", 0.010, 0.07, 0.004))
    add(sweep(circle(0.50, 48), rounded(0.12, 0.078, 0.8, foot=0), "Silver", True, lift=lambda t: -0.060))
    add(plate(turned(flake(0.41, 0.10, ((0.56, 0.24),)), math.pi / 6), "Ice", 0.024, 0.018, 0.006))
    return made


# --- slabs and tiles ----------------------------------------------------------


def broken(outline, rng, chips=3, size=0.07):
    """The outline with small bites out of its corners and edges."""
    out, n = [], len(outline)
    for k in range(n):
        a, b = outline[k], outline[(k + 1) % n]
        dx, dy = b[0] - a[0], b[1] - a[1]
        length = math.hypot(dx, dy)
        dx, dy = dx / length, dy / length
        out.append(a)
        places = sorted(rng.uniform(0.12, 0.88) for _ in range(rng.randint(0, chips)))
        last = 0.0
        for p in places:
            wide, deep = rng.uniform(0.4, 1.4) * size, rng.uniform(0.15, 0.45) * size
            if p * length - wide < last + 0.02 or p * length + wide > length - 0.05:
                continue
            for along, inward in ((-wide, 0), (-wide * 0.35, deep), (wide * 0.3, deep * rng.uniform(0.5, 1.0)), (wide, 0)):
                s = p * length + along
                out.append((a[0] + dx * s - dy * inward, a[1] + dy * s + dx * inward))
            last = p * length + wide
    return out


def slab(kind):
    """A 2 x 2 m field of pale ice. The joints lie half in each tile, so any two match."""
    rng = random.Random(kind * 91 + 5)
    made, gap = [], 0.011
    layouts = {
        0: [(-1, -1, 1, 1)],
        1: [(-1, -1, 0, 0), (0, -1, 1, 0), (-1, 0, 0, 1), (0, 0, 1, 1)],
        2: [(-1, -1, 1, 0), (-1, 0, 0, 1), (0, 0, 1, 1)],
    }
    for index, (x0, y0, x1, y1) in enumerate(layouts[kind]):
        shape = [(x0 + gap, y0 + gap), (x1 - gap, y0 + gap), (x1 - gap, y1 - gap), (x0 + gap, y1 - gap)]
        made.append(plate(broken(shape, rng), "Slab", -rng.choice((0, 0.002, 0.004)), 0.10, 0.014))
        # A cut line runs round the larger slabs.
        if kind == 0 or (kind == 2 and index == 0):
            made.append(sweep(offset(shape, 0.13), [(-0.011, 0.0008), (0.011, 0.0008)], "Frost", True))
    if kind == 0:
        for k in range(4):
            made.append(plate(turned(flake(0.10, 0.09, ((0.5, 0.26),)), 0.26, turned([(0.72, 0.72)], k * math.pi / 2)[0]), "Frost", 0.0012, 0.0004, 0.0))
    made.append(ground(rectangle(2, 2), "Frost", -0.022))
    return made


def floor_dark():
    """The dark aisle: flakes in hexagons on night ice, tied by a net of ribs that runs on from tile to tile."""
    made = [ground(rectangle(2, 2), "IceDark", -0.030)]
    add = made.append
    low = lambda t: -0.030
    rib = [(-0.022, -0.002), (-0.009, 0.020), (0.009, 0.020), (0.022, -0.002)]
    for row in (0, 1):
        for column in (0, 1):
            middle = x, y = -0.75 + column + 0.5 * row, -0.5 + row
            add(sweep(circle(0.27, 6, middle, math.pi / 6), [(-0.026, -0.002), (-0.012, 0.026), (0.012, 0.026), (0.026, -0.002)], "Ice", True, lift=low))
            add(plate(turned(flake(0.205, 0.060), math.pi / 6, middle), "Silver", -0.014, 0.016, 0.005))
            add(facet(circle(0.035, 6, middle), "Rune", -0.014, 0.010, shoulder=0.5))
            # Half of each rib to a neighbour; the neighbour brings the other half.
            for dx, dy in ((0.25, 0.5), (0.25, -0.5), (-0.25, 0.5), (-0.25, -0.5)):
                size = math.hypot(dx, dy)
                add(sweep([(x + dx * t, y + dy * t) for t in (0.27 / size, 1.0)], rib, "Ice", lift=low))
        # The level ribs, from edge to edge of the tile between the hexagons.
        y, first = -0.5 + row, -0.75 + 0.5 * row
        for start, end in ((-1, first - 0.243), (first + 0.243, first + 0.757), (first + 1.243, 1)):
            if end - start > 0.01:
                add(sweep([(start, y), (end, y)], rib, "Ice", lift=low))
        # A three-leaved flower in each triangle of the net.
        for column in (0, 1):
            for way in (1, -1):
                x = -0.25 + column + 0.5 * row
                heart = (x - 2 if x > 1 else x, y + way / 3)
                for leaf in range(3):
                    add(facet(turned(lens(0.21, 0.105, 4), way * math.pi / 2 + leaf * TAU / 3, heart), "Ice", -0.030, 0.018))
                add(facet(circle(0.028, 6, heart), "Silver", -0.030, 0.022, shoulder=0.5))
    # The joint between tiles, half in each.
    add(sweep(offset(rectangle(2, 2), 0.012), [(-0.012, 0.0006), (0.012, 0.0006)], "Frost", True, lift=low))
    return made


def floor_compass():
    """A star of eight points in a ring, 2.6 m across. Low, since it is laid on top of the slabs: 15 mm from foot to top."""
    made = []
    add = made.append
    octagon = circle(1.30, 8, phase=math.pi / 8)
    add(ground(octagon, "IceDark", -0.030))
    add(sweep(offset(octagon, 0.05), moulding([(0.03, -0.06), (0.07, 0.0), (0.03, -0.03)]), "Marble", True))
    add(sweep(circle(0.86, 64), rounded(0.07, 0.026, 0.4, foot=0), "Marble", True, lift=lambda t: -0.030))
    add(sweep(circle(0.70, 64), rounded(0.02, 0.014, 0.4, foot=0), "Silver", True, lift=lambda t: -0.030))
    for k in range(8):
        turn = TAU * k / 8
        long = 1.19 if k % 2 == 0 else 0.84
        wide = 0.21 if k % 2 == 0 else 0.17
        shoulder = 0.30
        for flip in (1, -1):
            half = [(0, 0), (long, 0), (shoulder, wide)] if flip == 1 else [(0, 0), (shoulder, -wide), (long, 0)]
            ridge = 0.028 if k % 2 == 0 else 0.018
            points = turned(half, turn)
            look = "Marble" if flip == 1 else "Ice"
            tip, heart = points[half.index((long, 0))], points[0]
            side = next(p for p in points if p not in (tip, heart))
            tri = [(*heart, -0.030 + ridge), (*tip, -0.026), (*side, -0.029)]
            if flip == -1:
                tri = [tri[0], tri[2], tri[1]]
            add(mesh("ray", tri, [(0, 1, 2)], look))
        at = turn + math.pi / 8
        add(facet(turned(lens(0.26, 0.10, 6), at, (0.92 * math.cos(at), 0.92 * math.sin(at))), "Rune", -0.030, 0.014))
    add(facet(circle(0.17, 8, phase=math.pi / 8), "Silver", -0.012, 0.012, shoulder=0.6))
    add(facet(circle(0.085, 6), "Rune", -0.002, 0.008, shoulder=0.5))
    for obj in made:
        for vertex in obj.data.vertices:
            vertex.co.z *= 0.5
    return made


def floor_border():
    """A run of 2 m along X, 0.5 m wide, that edges a field of slabs."""
    made = []
    path = [(-1 + 2 * k / 4, 0) for k in range(5)]
    made.append(sweep(path, moulding([(0.02, -0.08), (0.08, 0.0), (0.03, -0.03), (0.24, -0.03), (0.03, -0.03), (0.08, 0.0), (0.02, -0.08)]), "Ice"))
    for side in (-0.128, 0.128):
        made.append(sweep([(x, side) for x, _ in path], rounded(0.014, 0.010, foot=-0.032), "Silver", lift=lambda t: 0.0))
    for k in range(4):
        x = -0.75 + k * 0.5
        made.append(plate(turned(flake(0.105, 0.075, ((0.5, 0.26),)), math.pi / 6, (x, 0)), "Silver", -0.018, 0.012, 0.005))
        made.append(facet(turned(lens(0.20, 0.10, 7), 0, (x + 0.15, 0)), "Rune", -0.030, 0.016))
    return made


# --- carpets ------------------------------------------------------------------


def cloth(wide, run, seed, look="Runner"):
    """A thick cloth over `run` = [(along Y, z), ...]. U crosses it once and V follows its length, once each four metres."""
    rng = random.Random(seed)
    edge = 0.030
    across = [(-wide / 2, 0.0), (-wide / 2 - 0.006, edge * 0.45), (-wide / 2 + 0.004, edge * 0.85), (-wide / 2 + 0.03, edge)]
    inner = 16
    across += [(-wide / 2 + 0.03 + (wide - 0.06) * k / inner, edge) for k in range(1, inner)]
    across += [(-x, z) for x, z in reversed(across[:4])]
    phase = [rng.uniform(0, TAU) for _ in range(4)]
    total = 0.0
    lengths = [0.0]
    for (y0, z0), (y1, z1) in zip(run, run[1:]):
        total += math.hypot(y1 - y0, z1 - z0)
        lengths.append(total)
    vertices, uvs, faces, m = [], [], [], len(across)
    for index, (y, z) in enumerate(run):
        before, after = run[max(index - 1, 0)], run[min(index + 1, len(run) - 1)]
        dy, dz = after[0] - before[0], after[1] - before[1]
        size = math.hypot(dy, dz) or 1
        ny, nz = -dz / size, dy / size
        for x, h in across:
            t = lengths[index]
            # Soft waves that close over four metres, so runs join.
            wave = 0.0045 * math.sin(TAU * t / 4 * 2 + x * 1.7 + phase[0]) + 0.003 * math.sin(TAU * t / 4 * 5 - x * 3.1 + phase[1]) if h == edge else 0.0
            up = h + wave
            vertices.append((x, y + ny * up, z + nz * up))
            uvs.append((x / wide + 0.5, t / 4))
    for k in range(len(run) - 1):
        for j in range(m - 1):
            a, b = k * m + j, (k + 1) * m + j
            faces.append((a, a + 1, b + 1, b))
    obj = mesh("cloth", vertices, faces, look, 60)
    layer = obj.data.uv_layers.new(name="UVMap")
    for loop in obj.data.loops:
        layer.data[loop.index].uv = uvs[loop.vertex_index]
    obj["own_uv"] = True
    return obj


def carpet(wide, seed):
    return [cloth(wide, [(-2 + 4 * k / 24, 0.0) for k in range(25)], seed)]


def carpet_end():
    """The pointed end of a 3.2 m carpet, 1.2 m towards -Y from the middle of its straight edge. The border turns round it."""
    wide, edge, strip = 3.2, 0.030, 0.56
    side = smooth([(-1.6, 0), (-1.6, -0.14), (-1.46, -0.40), (-1.10, -0.60), (-0.64, -0.71), (-0.27, -0.90), (0, -1.2)], 6)
    outer = side + [(-x, y) for x, y in side[-2::-1]]
    inner = [(x * (1.6 - strip) / 1.6, y * 0.50 / 1.2) for x, y in outer]
    arcs = [0.0]
    for a, b in zip(outer, outer[1:]):
        arcs.append(arcs[-1] + math.dist(a, b))
    vertices, uvs, faces, n = [], [], [], len(outer)
    # Four rows make the lip, the rest carry the border: U is the way in from the edge, V the way round.
    rows = [(0.0, 0.0), (0.002, edge * 0.85), (0.03, edge)] + [(0.03 + (strip - 0.03) * k / 4, edge) for k in range(1, 5)]
    for inward, z in rows:
        t = inward / strip
        for (ax, ay), (bx, by), run in zip(outer, inner, arcs):
            vertices.append((ax + (bx - ax) * t, ay + (by - ay) * t, z))
            uvs.append((inward / wide, run / 4))
    for r in range(len(rows) - 1):
        for k in range(n - 1):
            a, b = r * n + k, (r + 1) * n + k
            faces.append((a, a + 1, b + 1, b))
    # The field between the two sides, laid flat as in the runs.
    base, half, across = len(vertices), len(side), 8
    for x, y in inner[: half - 1]:
        for k in range(across + 1):
            q = x - 2 * x * k / across
            vertices.append((q, y, edge))
            uvs.append((q / wide + 0.5, y / 4))
    vertices.append((0, inner[half - 1][1], edge))
    uvs.append((0.5, inner[half - 1][1] / 4))
    for k in range(half - 2):
        for j in range(across):
            a, b = base + k * (across + 1) + j, base + (k + 1) * (across + 1) + j
            faces.append((a, b, b + 1, a + 1))
    last = base + (half - 2) * (across + 1)
    faces += [(last + j, len(vertices) - 1, last + j + 1) for j in range(across)]
    obj = mesh("cloth", vertices, faces, "Runner", 60)
    layer = obj.data.uv_layers.new(name="UVMap")
    for loop in obj.data.loops:
        layer.data[loop.index].uv = uvs[loop.vertex_index]
    obj["own_uv"] = True
    made = [obj]
    # Tassels, a knot and a fall each, a hand apart.
    gap = arcs[-1] / 34
    for place in range(2, 33):
        want = place * gap
        k = next(i for i in range(n - 1) if arcs[i + 1] >= want)
        t = (want - arcs[k]) / (arcs[k + 1] - arcs[k])
        x, y = (outer[k][i] + (outer[k + 1][i] - outer[k][i]) * t for i in (0, 1))
        way = math.atan2(outer[k + 1][1] - outer[k][1], outer[k + 1][0] - outer[k][0]) - math.pi / 2
        made.append(facet(turned([(0.012, -0.007), (0.03, -0.013), (0.135, -0.019), (0.135, 0.019), (0.03, 0.013), (0.012, 0.007)], way, (x, y)), "Silver", 0.0, 0.020))
        made.append(facet(turned(circle(0.017, 6), way, (x + 0.012 * math.cos(way), y + 0.012 * math.sin(way))), "Silver", 0.0, 0.026, shoulder=0.5))
    return made


def carpet_stair():
    """Down ten steps of 0.16 x 0.4, 3.6 m wide. The pivot is the middle of the top edge; it goes down towards -Y."""
    run = [(0.0, 0.0)]
    for k in range(10):
        y, z = -0.4 * k, -0.16 * k
        # Over the nose, down the riser, and into the corner with a small hollow.
        run += [(y - 0.02 if k else y - 0.10, z), (y - 0.36, z), (y - 0.395, z - 0.006), (y - 0.410, z - 0.030), (y - 0.408, z - 0.120), (y - 0.424, z - 0.152)]
    run.append((-4.03, -1.6))
    # From the foot up, since a cloth's upper side is on the left of its run.
    made = [cloth(3.6, run[::-1], 4)]
    for k in range(1, 10):
        rod = [(-1.92 + 3.84 * j, -0.4 * k - 0.446) for j in (0, 1)]
        made.append(sweep(rod, [(-0.012, 0), (-0.012, 0.012), (-0.006, 0.021), (0.006, 0.021), (0.012, 0.012), (0.012, 0)], "Silver", lift=lambda t, z=-0.16 * k - 0.16 + 0.03: z, sharp=80))
        for side in (-1, 1):
            made.append(facet(circle(0.032, 6, (side * 1.93, -0.4 * k - 0.446)), "Silver", -0.16 * k - 0.16, 0.05, shoulder=0.5))
    return made


ASSETS = {
    "floor-medallion": floor_medallion,
    "floor-round": floor_round, "floor-collar": floor_collar,
    "floor-slab-a": lambda: slab(0),
    "floor-slab-b": lambda: slab(1),
    "floor-slab-c": lambda: slab(2),
    "floor-dark": floor_dark,
    "floor-compass": floor_compass,
    "floor-border": floor_border,
    "carpet-hall": lambda: carpet(3.6, 1),
    "carpet-throne": lambda: carpet(3.2, 2),
    "carpet-end": carpet_end,
    "carpet-stair": carpet_stair,
}

wanted = [w for w in sys.argv[sys.argv.index("-P") + 2 :] if w != "--"]
look = "look" in wanted
for name in [w for w in wanted if w != "look"] or ASSETS:
    clear()
    parts = ASSETS[name]()
    print(f"{name}: {finish(name, parts)} triangles")
    if look:
        icelib.preview(SHOTS + name, ("top", (0.15, -1, 0.55)), size=900, samples=32)
