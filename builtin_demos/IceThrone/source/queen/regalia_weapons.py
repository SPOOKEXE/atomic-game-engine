"""The queen's weapons: two ice rapiers and the sceptre. They face the viewer, blades down."""
import math
import os
import sys

from mathutils import Matrix, Vector

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import regalia_lib as lib
from regalia_lib import PALE, Piece, folded, frame, lit, polar
from regalia_jewels import cut, rimmed

DOWN = (0, 0, -1)


def slim_blade(piece, top, length, width, thick):
    """A needle blade from `top` down: clear sides, a blue spine and a lit groove that fades out."""
    levels = ((0.0, 0.62), (0.03, 1.0), (0.06, 0.8), (0.5, 0.62), (0.86, 0.42), (0.95, 0.3))
    rings = []
    for t, full in levels:
        w, h = width / 2 * full, thick / 2 * (0.5 + 0.5 * full)
        rings.append([Vector((x, y, top - length * t)) for x, y in ((-w, 0), (-w * 0.38, -h), (w * 0.38, -h), (w, 0), (w * 0.38, h), (-w * 0.38, h))])
    vertices = [v for r in rings for v in r] + [Vector((0, 0, top - length))]
    faces = [list(range(6))]
    for r in range(len(rings) - 1):
        faces += [[r * 6 + i, r * 6 + (i + 1) % 6, r * 6 + 6 + (i + 1) % 6, r * 6 + 6 + i] for i in range(6)]
    last = (len(rings) - 1) * 6
    faces += [[last + i, last + (i + 1) % 6, len(vertices) - 1] for i in range(6)]
    piece.add(lambda n: "Gem" if abs(n.y) > 0.96 else PALE, (vertices, faces), bevel=0.0006)
    for side in (-1, 1):
        groove = lib.bar((0, 0, 0), (0, 0, -length * 0.46), width * 0.16, 0.0012, 2, 0.4)
        piece.add("Rune", groove, frame((0, side * thick * 0.47, top - length * 0.075), (0, 0, 1), (0, side, 0)))
        for i in range(5):
            piece.add("Silver", lib.bar((-width * 0.2, 0, 0), (width * 0.2, 0, 0), 0.0022, 0.0014), frame((0, side * thick * 0.47, top - length * (0.565 + i * 0.022)), (0, 0, 1), (0, side, 0)))


def grip(piece, low, high, radius, turns):
    """A waisted handle wound with silver wire, between two collars."""
    long = high - low
    piece.add("Gem", lib.lathe([(radius * (0.8 + 0.28 * math.sin(math.pi * t)), low + long * t) for t in (i / 8 for i in range(9))], 10), smooth=True)
    for start in (0, math.pi):
        path = []
        steps = int(turns * 12)
        for i in range(steps + 1):
            t = i / steps
            a, r = start + t * turns * math.tau, radius * (0.8 + 0.28 * math.sin(math.pi * t)) + 0.0004
            path.append(Vector((math.cos(a) * r, math.sin(a) * r, low + long * t)))
        piece.add("Silver", lib.sweep(path, lib.wire(0.0012, 4), up=lambda i, path=path: Vector((path[i].x, path[i].y, 0))), smooth=True)
    for z in (low, high):
        piece.add("Silver", lib.lathe([(radius * f, z + h) for f, h in ((0.8, -0.006), (1.25, -0.0045), (1.0, -0.0015), (1.45, 0.0), (1.0, 0.0015), (1.25, 0.0045), (0.8, 0.006))], 12), smooth=True)


def heart(piece, at, radius, tall=1.35):
    """The violet stone of a guard, front and back, in a silver hexagon."""
    place = frame(at)
    outline = [(0, -radius * tall), (radius * 0.72, 0), (0, radius * tall), (-radius * 0.72, 0)]
    piece.add("Violet", lib.brilliant(outline, radius * 0.95, radius * 0.95, 0.42), place, bevel=radius * 0.02)
    piece.add("Silver", lib.sweep([polar(radius * 1.62, 60 * k) for k in range(6)], [(-0.0045, -0.0035), (0.0, -0.0065), (0.0045, -0.0035), (0.0045, 0.0035), (0, 0.0065), (-0.0045, 0.0035)], True, (0, -1, 0)), place, bevel=0.0004)
    for k in range(4):
        a = 90 * k
        near = radius * (tall if k % 2 == 0 else 0.72) * 0.96
        piece.add("Silver", lib.bar(polar(near, a), polar(radius * 1.6, a), 0.004, 0.005, 0.4), place)


def rapier_a():
    """The star guard: twelve ice thorns round the violet heart."""
    piece = Piece("rapier-a")
    slim_blade(piece, -0.045, 1.189, 0.030, 0.013)
    heart(piece, (0, 0, 0), 0.021)
    thorns = ((0, 0.098), (30, 0.082), (60, 0.112), (90, 0.128), (120, 0.112), (150, 0.09), (180, 0.10))
    for index, (angle, long) in enumerate(thorns):
        for side in ((1,) if angle in (0, 180) else (1, -1)):
            way = polar(1, angle * side)
            root = polar(0.031, angle * side)
            place = frame(root, way)
            piece.add(folded if side > 0 else lit, lib.blade(long, 0.029 if index % 2 == 0 else 0.022, 0.017, 11 + index, belly=0.3, base=0.5, table=0.04, wander=0.06), place, bevel=0.0005)
            for face in (-1, 1):
                piece.add("Silver", lib.bar((0, 0, -0.004), (0, 0, long * 0.42), 0.0068, 0.0042, 1.4, 0.4), frame(root + Vector((0, face * 0.0062, 0)), way, (0, face, 0)))
    # Small clear splinters fill the gaps between the thorns, leaning out of the plane.
    for k in range(12):
        for face in (-1, 1):
            way = polar(1, 30 * k + 15)
            piece.add(PALE, lib.spike(0.056 + 0.012 * (k % 3), 0.0058, 4, 0.1), frame(polar(0.03, 30 * k + 15, face * 0.004), way + Vector((0, face * 0.32, 0))))
    collar(piece)
    pommel(piece)
    return piece


def collar(piece):
    """Silver between guard and blade: a sheath with two leaves that run down the blade."""
    for side in (-1, 1):
        piece.add("Silver", lib.bar((0, 0, 0.012), (0, 0, -0.062), 0.017, 0.0055, 1.2, 0.6), frame((0, side * 0.0055, -0.042), front=(0, side, 0)), bevel=0.0004)
        for lean in (-1, 1):
            piece.add("Silver", lib.bar((0, 0, 0), (0.017 * lean, 0, -0.036), 0.0065, 0.004, 0.8, 0.6), frame((0, side * 0.004, -0.048), front=(0, side, 0)))


def pommel(piece):
    grip(piece, 0.062, 0.196, 0.0095, 5)
    piece.add("Silver", lib.sweep([polar(0.0125, 60 * k) for k in range(6)], lib.wire(0.0022, 6), True, (0, -1, 0)), frame((0, 0, 0.21)), smooth=True)
    piece.add(cut, lib.brilliant(lib.kite(0.080, 0.027, 0.36), 0.0105, 0.0105, 0.45), frame((0, 0, 0.2)), bevel=0.0004)
    for side in (-1, 1):
        piece.add(folded, lib.blade(0.036, 0.0105, 0.007, 5, table=0.04), frame((side * 0.007, 0, 0.202), (side * 0.75, 0, 1)), bevel=0.0003)


def rapier_b():
    """The snowflake guard: six branching silver arms tipped with ice, and two swept horns."""
    piece = Piece("rapier-b")
    slim_blade(piece, -0.045, 1.189, 0.027, 0.013)
    heart(piece, (0, 0, 0), 0.019, 1.2)
    for shape in lib.flake(0.105, 0.0092, 0.0062, 0.028, ((0.42, 0.24), (0.66, 0.24)), turn=30):
        piece.add("Silver", shape, bevel=0.0003)
    for k in range(6):
        a = 30 + 60 * k
        piece.add(folded, lib.blade(0.070, 0.024, 0.015, 20 + k, belly=0.3, base=0.3, table=0.04, wander=0.06), frame(polar(0.088, a), polar(1, a)), bevel=0.0005)
        for side in (-1, 1):
            root = polar(0.105 * 0.66, a) + polar(0.105 * 0.2, a + 60 * side)
            piece.add(folded, lib.blade(0.036, 0.0115, 0.008, 30 + k, belly=0.3, base=0.3, table=0.04), frame(root, polar(1, a + 52 * side)), bevel=0.0003)
        piece.add(folded, lib.blade(0.058, 0.026, 0.014, 40 + k, belly=0.3, base=0.45, table=0.04, wander=0.06), frame(polar(0.027, a + 30), polar(1, a + 30)), bevel=0.0004)
    for side in (-1, 1):
        piece.add(folded if side < 0 else lit, lib.blade(0.17, 0.027, 0.016, 51, belly=0.3, base=0.5, table=0.04, wander=0.05, sweep=-0.30 * side, steps=7), frame((side * 0.024, 0, -0.018), (side * 0.9, 0, -0.75)), bevel=0.0005)
        piece.add("Silver", lib.bar((0, 0, 0), (0, 0, 0.062), 0.008, 0.0085, 1.2, 0.4), frame((side * 0.024, 0, -0.018), (side * 0.9, 0, -0.75)))
    collar(piece)
    pommel(piece)
    return piece


def sceptre():
    """A twisted shaft of blue ice, 1.9 m, under an open snowflake that holds a floating heart."""
    piece = Piece("sceptre")
    low, high = -0.86, 0.46
    rings, steps = [], 80
    for i in range(steps + 1):
        t = i / steps
        radius = 0.0125 + 0.0025 * t
        turn = t * math.tau * 4
        rings.append([Vector((math.cos(turn + math.tau * k / 6) * radius, math.sin(turn + math.tau * k / 6) * radius, low + (high - low) * t)) for k in range(6)])
    faces = [[r * 6 + k, r * 6 + (k + 1) % 6, r * 6 + 6 + (k + 1) % 6, r * 6 + 6 + k] for r in range(steps) for k in range(6)]
    faces += [list(range(6))[::-1], [steps * 6 + k for k in range(6)]]
    piece.add("Gem", ([v for r in rings for v in r], faces), smooth=True)
    for start in (0, 3):
        path = [ring[start] for ring in rings]
        piece.add("Silver", lib.sweep(path, lib.wire(0.0027, 4), up=lambda i, path=path: Vector((path[i].x, path[i].y, 0))), smooth=True)
    # The foot: a silver socket with a long ice point.
    piece.add("Silver", lib.lathe([(0.013, low - 0.02), (0.019, low - 0.012), (0.016, low), (0.021, low + 0.008), (0.016, low + 0.016), (0.018, low + 0.045), (0.0145, low + 0.055)], 12), smooth=True)
    piece.add(PALE, lib.spike(0.115, 0.0155, 6, 0.2, 0.18), frame((0, 0, low - 0.005), DOWN), bevel=0.0005)
    for k in range(3):
        a = math.tau * k / 3
        out = Vector((math.sin(a), -math.cos(a), 0))
        piece.add("Gem", lib.blade(0.075, 0.017, 0.009, k, belly=0.3), frame(Vector((0, 0, low + 0.02)) + out * 0.016, out * 0.35 + Vector(DOWN), out), bevel=0.0003)
    # The hand's place and the collars.
    piece.add("Silver", lib.lathe([(0.0145, -0.10), (0.0175, -0.095)] + [(0.0165 + 0.0012 * math.sin(math.pi * t), -0.09 + 0.18 * t) for t in (i / 6 for i in range(7))] + [(0.0175, 0.095), (0.0145, 0.10)], 12), smooth=True)
    for start in range(3):
        path = [Vector((math.cos(a) * 0.0178, math.sin(a) * 0.0178, -0.088 + 0.176 * i / 36)) for i in range(37) for a in (math.tau * (start / 3 + 1.5 * i / 36),)]
        piece.add("Silver", lib.sweep(path, lib.wire(0.0012, 4), up=lambda i, path=path: Vector((path[i].x, path[i].y, 0))), smooth=True)
    for z in (-0.105, 0.105, -0.5, 0.30):
        piece.add("Silver", lib.lathe([(0.013, z - 0.012), (0.019, z - 0.009), (0.017, z - 0.004), (0.0225, z), (0.017, z + 0.004), (0.019, z + 0.009), (0.013, z + 0.012)], 12), smooth=True)
        for k in range(6):
            a = math.tau * k / 6 + math.tau / 12
            out = Vector((math.sin(a), -math.cos(a), 0))
            piece.add("Gem", lib.brilliant(lib.ngon(0.0042, 6), 0.0028, 0.002, 0.5), frame(Vector((0, 0, z)) + out * 0.0205, front=out))
    head(piece, 0.665)
    return piece


def head(piece, z):
    """The snowflake: an open silver hexagon, six branching arms, ice between them, and the heart afloat in the middle."""
    place = frame((0, 0, z))
    piece.add("Silver", lib.lathe([(0.014, 0.44), (0.021, 0.45), (0.0175, 0.46), (0.024, 0.475), (0.017, 0.49), (0.012, 0.53), (0.007, 0.56)], 12), smooth=True)
    hexagon = [polar(0.082, 60 * k) for k in range(6)]
    for radius, look, size in ((0.082, "Silver", 0.0062), (0.070, "Rune", 0.0022), (0.094, "Silver", 0.0026)):
        path = [polar(radius, 60 * k) for k in range(6)]
        piece.add(look, lib.sweep(path, [(size * x, size * y) for x, y in ((-1, 0), (-0.4, -1.2), (0.4, -1.2), (1, 0), (0.4, 1.2), (-0.4, 1.2))], True, (0, -1, 0)), place)
    for shape in lib.flake(0.190, 0.0165, 0.0100, 0.084, ((0.60, 0.27), (0.80, 0.20)), skip=(3,), taper=0.6):
        piece.add("Silver", shape, place, bevel=0.0004)
    for k in range(6):
        a = 60 * k
        if k != 3:
            piece.add(folded, lib.blade(0.105, 0.036, 0.022, 60 + k, belly=0.28, base=0.3, table=0.04, wander=0.05), place @ frame(polar(0.158, a), polar(1, a)), bevel=0.0006)
            for side in (-1, 1):
                root = polar(0.190 * 0.60, a) + polar(0.190 * 0.21, a + 60 * side)
                piece.add(folded, lib.blade(0.050, 0.017, 0.012, 65, belly=0.3, base=0.3, table=0.04), place @ frame(root, polar(1, a + 52 * side)), bevel=0.0004)
        piece.add("Gem", lib.brilliant(lib.ngon(0.0095, 6), 0.011, 0.011, 0.5), place @ frame(hexagon[k]), bevel=0.0003)
        piece.add(folded, lib.blade(0.118, 0.046, 0.022, 70 + k, belly=0.3, base=0.4, table=0.04, wander=0.05), place @ frame(polar(0.084, a + 30), polar(1, a + 30)), bevel=0.0006)
        piece.add("Silver", lib.bar(polar(0.074, a + 30), polar(0.128, a + 30), 0.0085, 0.0095, 1.4, 0.4), place)
    # Two long horns rise from the socket and cradle the flake.
    for side in (-1, 1):
        piece.add(folded if side < 0 else lit, lib.blade(0.29, 0.040, 0.022, 81, belly=0.3, base=0.4, table=0.04, wander=0.05, sweep=-0.24 * side, steps=7), frame((side * 0.012, 0, 0.485), (side * 0.95, 0, 0.55)), bevel=0.0006)
        piece.add("Silver", lib.bar((0, 0, 0), (0, 0, 0.1), 0.011, 0.0105, 1.4, 0.4), frame((side * 0.012, 0, 0.485), (side * 0.95, 0, 0.55)))
    core = [(0, -0.052), (0.023, -0.02), (0.027, 0.008), (0, 0.055), (-0.027, 0.008), (-0.023, -0.02)]
    piece.add("Violet", lib.brilliant(core, 0.021, 0.021, 0.45), place, bevel=0.0006)


if __name__ == "__main__":
    lib.run({"rapier-a": rapier_a, "rapier-b": rapier_b, "sceptre": sceptre})
