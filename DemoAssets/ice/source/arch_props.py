"""Lights and cloth: `brazier`, `sconce`, `chandelier`, `banner`."""
import math
import os
import sys

from mathutils import Vector

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from arch_lib import FRONT, chamfered, dense, grow, main, move, ngon, polar, rect, roll, turn


def curl(c, look, points, radii, sides=6):
    """A smooth bar through a few points."""
    path = []
    p = [Vector(points[0]) * 2 - Vector(points[1]), *map(Vector, points), Vector(points[-1]) * 2 - Vector(points[-2])]
    for k in range(1, len(p) - 2):
        for n in range(4):
            t = n / 4
            path.append(0.5 * ((2 * p[k]) + (p[k + 1] - p[k - 1]) * t + (2 * p[k - 1] - 5 * p[k] + 4 * p[k + 1] - p[k + 2]) * t * t + (3 * p[k] - p[k - 1] - 3 * p[k + 1] + p[k + 2]) * t ** 3))
    path.append(p[-2])
    count = len(path) - 1
    size = [radii[0] + (radii[1] - radii[0]) * (k / count) for k in range(count + 1)]
    c.tube(look, path, size, sides)


def brazier(c):
    # Three curled feet, a hexagonal stem with a knot, and a bowl of six petals.
    c.turned("IceDark", [(0, 0.34), (0.05, 0.34), (0.08, 0.31), (0.1, 0.26), (0.14, 0.2), (0.2, 0.12), (0.26, 0.08), (0.5, 0.06), (0.56, 0.07)], ends=(True, False))
    for k in range(3):
        with c.at(turn(120 * k + 90)):
            curl(c, "Silver", [(0.06, 0, 0.42), (0.17, 0, 0.36), (0.27, 0, 0.18), (0.38, 0, 0.06), (0.48, 0, 0.07), (0.5, 0, 0.14), (0.45, 0, 0.165)], (0.03, 0.017))
            c.crystal("Silver", (0.39, 0, 0.1), (0.42, 0, 0.27), 0.03, 6)
    c.turned("Silver", [(0.54, 0.075), (0.57, 0.12), (0.62, 0.14), (0.67, 0.12), (0.7, 0.075), (0.74, 0.06), (0.92, 0.06), (0.96, 0.1), (0.99, 0.1), (1.01, 0.08)], ends=(False, False))
    for k in range(6):
        with c.at(turn(60 * k), move(0, -0.125, 0.62), FRONT):
            c.steps("Violet", ngon(0.032, 6, 30), [(0, -0.01), (0, 0.008), (0.014, 0.022)], "Violet")
    c.turned("IceDark", [(1.0, 0.09), (1.05, 0.2), (1.12, 0.3), (1.2, 0.35), (1.24, 0.36), (1.25, 0.31), (1.18, 0.24)], ends=(False, True))
    for k in range(6):
        with c.at(turn(60 * k + 30)):
            # A petal over each side of the bowl and an arm that curls out at each corner.
            curl(c, "Silver", [(0.09, 0, 0.98), (0.24, 0, 1.02), (0.37, 0, 1.14), (0.42, 0, 1.28), (0.5, 0, 1.36), (0.55, 0, 1.3), (0.5, 0, 1.25)], (0.022, 0.012))
        with c.at(turn(60 * k), move(0, -0.29, 1.12), turn(-32, "X"), FRONT):
            c.flake("Silver", 0.1, 0.02, style=0, start=30)
        with c.at(turn(60 * k), move(0, -0.325, 1.235), FRONT):
            c.sweep("Silver", [(-0.19, 0), (0.19, 0)], roll(0.04, 0.03))
    # The flame: crystals that lean out and twist round the tallest.
    c.crystal("Violet", (0, 0, 1.16), (0.02, 0.01, 1.98), 0.085)
    for ring, count, far, tall, lean in ((1, 5, 0.1, 0.56, 0.1), (2, 7, 0.19, 0.34, 0.15)):
        for k in range(count):
            a = math.tau * k / count + ring
            b = a + 0.5
            high = tall * c.random.uniform(0.8, 1.15)
            c.crystal("Violet", (far * math.cos(a), far * math.sin(a), 1.17), ((far + lean) * math.cos(b), (far + lean) * math.sin(b), 1.19 + high), high * 0.125)
    for k in range(9):
        a = math.tau * k / 9 + 0.2
        c.crystal("IceDark", (0.23 * math.cos(a), 0.23 * math.sin(a), 1.17), (0.31 * math.cos(a), 0.31 * math.sin(a), 1.17 + c.random.uniform(0.1, 0.2)), 0.034)


def sconce(c):
    """Stands off the wall behind it (y 0); its pivot is on the wall under it, at the height of its lowest tip."""
    with c.at(move(0, 0, 0.5), FRONT):
        plate = [(0, -0.42), (0.17, -0.16), (0.17, 0.2), (0, 0.42), (-0.17, 0.2), (-0.17, -0.16)]
        c.steps("Silver", plate, [(0, 0), (0, 0.03), (0.02, 0.045), (0.045, 0.045), (0.06, 0.025)], "IceDark")
        with c.at(move(0, 0.2, 0.025)):
            c.flake("Silver", 0.11, 0.025, style=0, start=30)
    for x in (-1, 1):
        curl(c, "Silver", [(0.03 * x, -0.03, 0.24), (0.12 * x, -0.1, 0.16), (0.16 * x, -0.2, 0.24), (0.11 * x, -0.24, 0.35), (0.05 * x, -0.23, 0.4)], (0.018, 0.012))
    curl(c, "Silver", [(0, -0.03, 0.3), (0, -0.12, 0.22), (0, -0.23, 0.27), (0, -0.24, 0.4)], (0.024, 0.02))
    with c.at(move(0, -0.24, 0)):
        c.turned("Silver", [(0.36, 0.02), (0.4, 0.06), (0.45, 0.11), (0.5, 0.13), (0.52, 0.12), (0.5, 0.09)], ends=(True, True))
        for k in range(6):
            with c.at(turn(60 * k)):
                c.crystal("Silver", (0.115, 0, 0.47), (0.17, 0, 0.62), 0.018, 4)
        c.cut("Rune", "Ice", (0, 0, 0.48), (0, 0, 1.0), 0.07)
        for k in range(5):
            a = math.tau * k / 5
            c.crystal("Rune", (0.05 * math.cos(a), 0.05 * math.sin(a), 0.48), (0.11 * math.cos(a), 0.11 * math.sin(a), 0.48 + c.random.uniform(0.18, 0.32)), 0.032)
        c.crystal("IceClear", (0, 0, 0.38), (0, 0, 0.12), 0.035)


def chandelier(c):
    low = -4.7
    # Chain: long hexagonal links, turned by a right angle each.
    c.turned("Silver", [(-0.12, 0.16), (-0.08, 0.2), (0.0, 0.22)], ends=(True, False))
    links = 11
    for k in range(links):
        z = -0.18 - 0.27 * k
        with c.at(move(0, 0, z), turn(90 * (k % 2) + 15), FRONT):
            shape = chamfered(rect(-0.055, -0.15, 0.055, 0.15), 0.05)
            c.sweep("Silver", shape, [(-0.018, 0), (0, 0.018), (0.018, 0), (0, -0.018)], closed=True, back=True)
    # The hub: a spindle of silver and dark ice with a long clear crystal under it.
    c.turned("Silver", [(-3.0, 0.02), (-3.06, 0.1), (-3.14, 0.13), (-3.22, 0.08), (-3.5, 0.07), (-3.56, 0.16), (-3.62, 0.18), (-3.68, 0.1), (-4.3, 0.12)], ends=(True, False))
    c.turned("IceDark", [(-4.25, 0.14), (-4.32, 0.3), (-4.45, 0.4), (-4.62, 0.44), (-4.78, 0.4), (-4.92, 0.26), (-5.0, 0.12)], ends=(True, True))
    c.crystal("IceClear", (0, 0, -4.95), (0, 0, -6.0), 0.17)
    c.crystal("Rune", (0, 0, -4.97), (0, 0, -5.72), 0.075)
    for k in range(6):
        with c.at(turn(60 * k)):
            a = math.radians(30)
            c.crystal("IceClear", (0.22 * math.cos(a), 0.22 * math.sin(a), -4.9), (0.3 * math.cos(a), 0.3 * math.sin(a), -5.45), 0.065)
            # Stays from the chain to the arms.
            curl(c, "Silver", [(0.12, 0, -3.6), (0.62, 0, -3.95), (1.2, 0, -4.35), (1.75, 0, low + 0.04)], (0.022, 0.016))
            # The great arm and the small one of the crown over it: a sharp back above and below, branches at 60 degrees.
            def beam(z, p, q, wide, tall, look="Ice"):
                for flip in (1, -1):
                    with c.at(move(0, 0, z), grow(1, 1, flip)):
                        c.blade(look, p, q, wide, tall, 0.0, 0.06, 0.16)
            beam(low, (0.2, 0), (2.5, 0), 0.26, 0.13)
            for along, long in ((0.72, 0.42), (1.2, 0.78), (1.78, 0.58)):
                for side in (1, -1):
                    tip = polar(long, 60 * side)
                    end = (along + tip[0], tip[1])
                    beam(low, (along, 0), end, 0.16, 0.08)
                    if along > 1:
                        lamp(c, end[0] - 0.03 * tip[0] / long, end[1] - 0.03 * tip[1] / long, low, 0.32)
                    else:
                        c.icicle("IceClear", *end, low - 0.03, 0.5, 0.045, 6)
            lamp(c, 2.42, 0, low, 0.52, 1.4)
            for x, long in ((0.9, 0.7), (1.5, 0.62), (2.1, 0.46)):
                c.icicle("IceClear", x, 0, low - 0.08, long, 0.055, 6)
            with c.at(turn(30)):
                beam(-3.86, (0.12, 0), (1.15, 0), 0.14, 0.07, "Frost")
                for side in (1, -1):
                    tip = polar(0.3, 60 * side)
                    beam(-3.86, (0.62, 0), (0.62 + tip[0], tip[1]), 0.09, 0.05, "Frost")
                lamp(c, 1.1, 0, -3.86, 0.32)
            # Hexagonal rings of silver tie the arms and carry drops.
            for r, drops in ((1.05, 4), (1.95, 7)):
                p, q = polar(r, 0), polar(r, 60)
                for up in (1, -1):
                    with c.at(move(0, 0, low), grow(1, 1, up)):
                        c.sweep("Silver", [p, q], [(-0.04, 0), (-0.024, 0.055), (0.024, 0.055), (0.04, 0)], ends=False)
                for n in range(1, drops):
                    t = n / drops
                    x, y = p[0] + (q[0] - p[0]) * t, p[1] + (q[1] - p[1]) * t
                    c.crystal("IceClear", (x, y, low - 0.05), (x, y, low - 0.05 - (0.24 + 0.16 * math.sin(math.pi * t))), 0.036)
            # Strings of beads swing from the crown to the outer lamps.
            start, end = Vector((1.1 * math.cos(a), 1.1 * math.sin(a), -3.9)), Vector((2.36, 0, low + 0.12))
            for other in (end, Vector((2.36 * math.cos(math.radians(60)), 2.36 * math.sin(math.radians(60)), low + 0.12))):
                for n in range(1, 9):
                    t = n / 9
                    p = start.lerp(other, t) - Vector((0, 0, 0.34 * math.sin(math.pi * t)))
                    c.crystal("IceClear", p + Vector((0, 0, 0.05)), p - Vector((0, 0, 0.06 if n % 2 else 0.1)), 0.026, 4)


def lamp(c, x, y, z, tall, size=1.0):
    """A cup on the end of an arm with a bright crystal, and a clear drop under it."""
    with c.at(move(x, y, z), grow(size)):
        tall /= size
        c.turned("Silver", [(-0.05, 0.03), (0.02, 0.06), (0.07, 0.11), (0.1, 0.12), (0.11, 0.09)], ends=(True, True))
        c.crystal("Rune", (0, 0, 0.09), (0, 0, 0.09 + tall), 0.05)
        c.crystal("IceClear", (0, 0, -0.04), (0, 0, -0.3), 0.04)


def banner(c):
    """Hangs on a wall (y 0) with its lowest point on the floor of its box; scale and lift it as needed."""
    top, wide = 4.86, 0.72
    wave = lambda x, z: -0.13 - 0.045 * math.sin(x * 7.5 + 0.5) * (0.35 + 0.65 * (top - z) / top) - 0.03 * math.sin(z * 1.7 + x * 2)
    edge = lambda x: 0.55 * (1 - abs(x) / wide) ** 1.0
    columns, rows = 18, 16
    def cloth(c, look, lift, x0, x1, z_low, z_high, columns, rows, trim=0.0):
        points = []
        for r in range(rows + 1):
            for k in range(columns + 1):
                x = x0 + (x1 - x0) * k / columns
                floor = 0.62 - edge(x) + trim if z_low is None else z_low
                z = floor + (z_high - floor) * r / rows
                points.append((x, wave(x, z) - lift, z))
        n = columns + 1
        faces = [(r * n + k, r * n + k + 1, (r + 1) * n + k + 1, (r + 1) * n + k) for r in range(rows) for k in range(columns)]
        c.write(look, points, faces, False)
    cloth(c, "Carpet", 0.0, -wide, wide, None, top, columns, rows)
    with c.at(grow(-1, 1, 1)):
        # The back, so it can hang free.
        points = []
        for r in range(9):
            for k in range(10):
                x = -wide + 2 * wide * k / 9
                floor = 0.62 - edge(x)
                z = floor + (top - floor) * r / 8
                points.append((-x, wave(x, z) + 0.012, z))
        faces = [(r * 10 + k, (r + 1) * 10 + k, (r + 1) * 10 + k + 1, r * 10 + k + 1) for r in range(8) for k in range(9)]
        c.write("Carpet", points, [f[::-1] for f in faces], False)
    # Silver thread: borders, a snowflake, a small crown of stars and runes, all laid on the folds.
    lay = lambda p: Vector((p.x, wave(p.x, p.z) + p.y - 0.004, p.z))
    with c.bent(lay):
        with c.at(FRONT):
            for by, w in ((0.06, 0.05), (0.13, 0.018)):
                path = [(-wide + by, top), *[(x, 0.62 - edge(x) + by * 1.25) for x in (-wide + by, 0, wide - by)], (wide - by, top)]
                c.sweep("Silver", dense(path, 0.22), band_flat(w), ends=False)
            with c.at(move(0, 3.05)):
                emblem(c, 0.52)
                c.sweep("Silver", ngon(0.585, 24), band_flat(0.03), closed=True)
            for x, y, r in ((0, 4.2, 0.17), (-0.33, 4.05, 0.11), (0.33, 4.05, 0.11), (0, 0.72, 0.13)):
                with c.at(move(x, y)):
                    emblem(c, r)
            for n in range(3):
                with c.at(move(0, 1.95 - 0.42 * n)):
                    c.rune(n * 5 + 3, 0.32, 0.008, look="Silver")
            for y in (2.28, 3.78):
                c.sweep("Silver", dense([(-0.56, y), (0.56, y)], 0.15), band_flat(0.025), ends=False)
    # The pole, with crystal ends and chains to a hook.
    with c.at(move(0, -0.14, top + 0.02), turn(90, "Y")):
        c.turned("Silver", [(-0.8, 0.03), (0.8, 0.03)], 8)
    for side in (-1, 1):
        c.crystal("Silver", (0.76 * side, -0.14, top + 0.02), (0.96 * side, -0.14, top + 0.02), 0.05)
        c.block("Silver", (0.62 * side - 0.03, -0.16, top - 0.03), (0.62 * side + 0.03, 0.0, top + 0.07), 0.01)
    for k in range(7):
        x = -0.6 + 0.2 * k
        with c.at(move(x, -0.14, top + 0.02), turn(90, "Y")):
            c.turned("Carpet", [(-0.045, 0.042), (0.045, 0.042)], 8)


def band_flat(wide):
    return [(-wide / 2, 0), (-wide * 0.3, 0.008), (wide * 0.3, 0.008), (wide / 2, 0)]


def emblem(c, radius):
    c.flake("Silver", radius, 0.012, style=0, start=30)


main({"brazier": brazier, "sconce": sconce, "chandelier": chandelier, "banner": banner})
