"""The ice throne: a half snowflake of crystal blades behind a carved seat.

For whoever sits on it (metres, Blender axes, facing -Y, pivot on the floor under the middle of the seat):
  seat top z 0.55, from y -0.31 (front edge) to y 0.31 (back), so 0.62 deep
  arm tops z 0.72, inner faces at x -0.375 and 0.375 (0.75 clear), hand rests centred on x +-0.56, claws from y -0.36 to -0.60
  back rest starts at y 0.27, z 0.55 and leans back 7 degrees; the gem is at z 2.04
"""
import math
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import icelib
from mathutils import Matrix, Vector
from throne_lib import *

SEAT, DEPTH, ARM, CLEAR, LEAN = 0.55, 0.62, 0.72, 0.75, 7
HUB = 1.50  # height of the snowflake's middle up the back
BACK = at(0, 0.36, SEAT) @ turn(-LEAN, "X")


def mirrored():
    return ((1, Matrix.Identity(4)), (-1, grow(-1, 1, 1)))


def cushion(pile, half, deep, low, top, place=None):
    """A stuffed cloth pad: flat in the middle, round at the rim, with a dip where one sits."""
    nx, ny = 14, 12
    verts, faces = [], []

    def swell(u):
        return (1 - abs(u) ** 5) ** 0.45

    for side in (1, -1):
        for j in range(ny + 1):
            for i in range(nx + 1):
                u, v = math.sin(math.pi / 2 * (2 * i / nx - 1)), math.sin(math.pi / 2 * (2 * j / ny - 1))
                h = swell(u) * swell(v)
                dip = 0.012 * math.exp(-((u / 0.6) ** 2 + (v / 0.6) ** 2)) if side > 0 else 0
                middle = (low + top) / 2
                verts.append(Vector((u * half * (0.97 + 0.03 * h), v * deep, middle + side * (top - low) / 2 * h - dip)))
    row = nx + 1
    sheet = row * (ny + 1)
    for s in range(2):
        for j in range(ny):
            for i in range(nx):
                a = s * sheet + j * row + i
                f = (a, a + 1, a + row + 1, a + row)
                faces.append(f if s == 0 else f[::-1])
    build = bmesh.new()
    made = [build.verts.new(v) for v in verts]
    for f in faces:
        build.faces.new([made[i] for i in f])
    bmesh.ops.remove_doubles(build, verts=build.verts[:], dist=0.0005)
    build.verts.index_update()
    pile.add("Carpet", [v.co.copy() for v in build.verts], [[v.index for v in f.verts] for f in build.faces], place)
    build.free()


def quilt(pile, outline, front, puff, place):
    """The back pad: cloth inside an outline, sewn in diamonds with a silver stud at every crossing."""
    step = 0.019
    xs = [p.x for p in outline]
    zs = [p.z for p in outline]
    centre = Vector((0, 0, (min(zs) + max(zs)) / 2))
    columns, rows = int((max(xs) - min(xs)) / step), int((max(zs) - min(zs)) / step)
    verts, faces, index = [], [], {}

    def rim(x, z):
        return min((Vector((x, 0, z)) - near(a, b, x, z)).length for a, b in zip(outline, outline[1:] + outline[:1]))

    def near(a, b, x, z):
        p, d = Vector((x, 0, z)), b - a
        return a + d * max(0, min(1, (p - a).dot(d) / max(d.length_squared, 1e-9)))

    cell = 0.18
    for j in range(rows + 1):
        for i in range(columns + 1):
            x = min(xs) + (max(xs) - min(xs)) * i / columns
            z = min(zs) + (max(zs) - min(zs)) * j / rows
            if not inside(outline, x, z):
                # Pull points just outside onto the edge, so the rim is clean.
                best = min((near(a, b, x, z) for a, b in zip(outline, outline[1:] + outline[:1])), key=lambda q: (q - Vector((x, 0, z))).length)
                if (best - Vector((x, 0, z))).length > step * 1.05:
                    continue
                x, z = best.x, best.z
            edge = min(rim(x, z) / 0.05, 1) ** 0.5
            a, b = (x + z * 0.62) / cell, (x - z * 0.62) / cell
            tuft = (abs(math.sin(math.pi * a)) * abs(math.sin(math.pi * b))) ** 0.45
            index[i, j] = len(verts)
            verts.append(Vector((x, front - puff * edge * (0.25 + 0.75 * tuft), z)))
    for j in range(rows):
        for i in range(columns):
            quad = [index.get(k) for k in ((i, j), (i + 1, j), (i + 1, j + 1), (i, j + 1))]
            quad = [q for q in quad if q is not None]
            if len(quad) >= 3:
                faces.append(quad)
    pile.add("Carpet", verts, faces, place, facing=(0, -1, 0))
    for m in range(-6, 7):
        for n in range(-12, 13):
            x, z = (m + n) * cell / 2, (m - n) * cell / 2 / 0.62
            if inside(outline, x, z) and rim(x, z) > 0.045:
                lathe(pile, "Silver", [(0.013, 0), (0.010, 0.007), (0, 0.011)], 6, place @ at(x, front - puff * 0.34, z) @ UPRIGHT, caps=(False, False))


def seat(pile):
    # Foot: a cut hexagonal plinth, open under the knees so the feet stand on the floor.
    plan = [(-0.80, -0.36), (0.80, -0.36), (1.02, 0.10), (0.78, 0.60), (-0.78, 0.60), (-1.02, 0.10)]
    for low, high, k, look in ((0.0, 0.07, 1.0, "IceDark"), (0.07, 0.125, 0.94, "IceDark")):
        rings = []
        for z, s in ((low, k), (high - 0.018, k), (high, k - 0.022)):
            rings.append([Vector((x * s, (y - 0.12) * s + 0.12, z)) for x, y in plan])
        pile.add(look, *loft(rings))
    front = [Vector((x * 1.002, (y - 0.12) * 1.002 + 0.12, 0.03)) for x, y in plan]
    sweep(pile, "Silver", front[::-1], [(-0.004, -0.008), (0.006, 0), (-0.004, 0.008)], up=(0, 0, 1), closed=True, solid=True)

    # Runes run along the step, between the posts and round the cut corners.
    for i in range(9):
        rune(pile, i * 3 + 1, 0.036, at((i - 4) * 0.16, -0.12 + (-0.36 + 0.12) * 1.0 - 0.001, 0.047) @ grow(1.25, 1, 1), lift=0.003)

    # The block under the seat, its front a sunk panel with a snowflake.
    half = CLEAR / 2 + 0.02
    box(pile, "IceDark", (-half, -0.25, 0.10), (half, 0.36, 0.44), 0.01)
    frame = [Vector(p) for p in ((-half, 0, 0.13), (-half, 0, 0.43), (half, 0, 0.43), (half, 0, 0.13))]
    sweep(pile, "IceDark", [p + Vector((0, -0.25, 0)) for p in frame], [(-0.055, 0), (-0.045, 0.022), (-0.012, 0.03), (0, 0.03)], closed=True)
    sweep(pile, "Silver", [p + Vector((0, -0.25, 0)) for p in frame], [(-0.072, 0.0), (-0.066, 0.008), (-0.06, 0.0)], closed=True)
    flake(pile, "Silver", 0.105, "fern", 0.013, 0.012, at(0, -0.25, 0.28))
    for s in (-1, 1):
        for i in range(2):
            rune(pile, 2 + i * 3 + (s > 0), 0.10, at(s * (0.165 + i * 0.085), -0.25, 0.28))

    # The seat slab and its cushion.
    rings = [[Vector((x * w, y, z)) for x, y in ((-1, -0.31 + c), (1, -0.31 + c), (1, 0.36), (-1, 0.36))] for z, w, c in ((0.415, half - 0.005, 0.03), (0.44, half, 0.0), (0.475, half, 0.0), (0.487, half - 0.005, 0.012))]
    pile.add("Ice", *loft(rings))
    sweep(pile, "Silver", [(-half, -0.31, 0.457), (half, -0.31, 0.457)], [(-0.010, 0), (0, 0.008), (0.010, 0)])
    cushion(pile, CLEAR / 2 - 0.004, 0.31, 0.455, SEAT + 0.004, at(0, 0.0, 0))


def arms(pile):
    for s, flip in mirrored():
        side = Pile(7 + s)
        x = 0.5625
        # Front post: a six-sided shaft between a foot and a flared head.
        lathe(side, "IceDark", [(0.155, 0.12), (0.165, 0.15), (0.165, 0.19), (0.125, 0.225), (0.108, 0.25), (0.100, 0.40), (0.108, 0.52), (0.14, 0.57), (0.165, 0.60), (0.165, 0.645)], 6, at(x, -0.25, 0))
        for z in (0.243, 0.535):
            lathe(side, "Silver", [(0.106, z - 0.011), (0.124, z), (0.106, z + 0.011)], 6, at(x, -0.25, 0), caps=(False, False))
        rune(side, 1, 0.17, at(x, -0.25 - 0.1005 * math.cos(math.pi / 6) + 0.001, 0.39), lift=0.007)
        # Outer and inner cheeks with a pointed panel sunk between their mouldings.
        for face, way in ((0.735, 1), (0.392, -1)):
            wall = at(face, 0.09, 0) @ turn(90 * way)
            outline = [Vector(p) for p in ((-0.27, 0, 0.12), (-0.27, 0, 0.64), (0.27, 0, 0.64), (0.27, 0, 0.12))]
            hole = arch(0.17, 0.36, 0.21, 0.19, steps=6)
            plate(side, "IceDark", [outline, hole], 0.0, 0.05, 0.006, wall)
            sweep(side, "Silver", arch(0.17, 0.36, 0.21, 0.19, 0.022, 6), vee(0.012, 0.008), place=wall)
            box(side, "IceDark", (-0.25, 0.04, 0.14), (0.25, 0.07, 0.62), 0.004, wall)
            if way > 0:
                flake(side, "Silver", 0.12, "star", 0.014, 0.014, wall @ at(0, 0.04, 0.375))
                for i, z in enumerate((0.235, 0.515)):
                    rune(side, 5 + i, 0.07, wall @ at(0, 0.04, z))
        # The arm itself: a long cut beam, flat on top for the hand.
        section = [(-0.15, 0.645), (-0.185, 0.668), (-0.185, 0.70), (-0.155, ARM), (0.150, ARM), (0.183, 0.70), (0.183, 0.668), (0.15, 0.645)]
        rings = [[Vector((x + a * k, y, z if z > 0.70 else z + drop)) for a, z in section] for y, k, drop in ((-0.375, 0.72, 0.012), (-0.33, 0.95, 0), (-0.25, 1.0, 0), (0.33, 1.0, 0), (0.40, 0.96, 0))]
        side.add("IceDark", *loft(rings))
        for a in (-0.115, 0.112):
            stroke(side, "Silver", (0, 0.0), (0, 0.60), 0.012, 0.004, at(x + a, -0.27, ARM) @ Matrix(((1, 0, 0, 0), (0, 0, 1, 0), (0, -1, 0, 0), (0, 0, 0, 1))))
        for i in range(4):
            rune(side, i * 2 + 1, 0.075, at(x, -0.08 + i * 0.1, ARM) @ turn(-90, "X"), lift=0.004)
        # The claw: four crystal talons out of a silver cuff that hold a glowing ball.
        hold = at(x, -0.372, 0.672)
        lathe(side, "Silver", [(0.10, 0), (0.115, 0.012), (0.10, 0.03), (0.088, 0.035)], 6, hold @ UPRIGHT, phase=30)
        ball = hold @ at(0, -0.105, -0.010)
        lathe(side, "Rune", [(0.036 * math.cos(a), 0.036 * math.sin(a)) for a in [math.radians(d) for d in (-90, -45, 0, 45, 90)]], 6, ball, caps=(False, False))
        for spread in (-62, -21, 21, 62, 180):
            t = math.radians(spread)
            path, radii = [], []
            for i in range(7):
                a = math.radians(8 + 138 * i / 6)
                reach = 0.108 * (1.0 + 0.12 * math.sin(math.pi * i / 6))
                out = math.sin(a) * reach * 0.92
                path.append(ball @ Vector((math.sin(t) * out, math.cos(a) * reach, math.cos(t) * out)))
                radii.append((0.026, 0.024, 0.029, 0.020, 0.019, 0.011, 0.0)[i])
            tube(side, "Ice", path, radii, 6)
        # Ice that grows up the outside of the arm and hangs under it.
        icicles(side, (0.745, -0.22, 0.655), (0.745, 0.34, 0.655), 9, 0.13)
        rime(side, [(0.745, -0.3, 0.69), (0.745, 0.36, 0.69)], 0.012, 0.03, 46, (0.7, 0, 0.7))
        for foot, tip, r, look_ in (
            ((0.80, 0.36, 0.05), (1.12, 0.42, 1.42), 0.085, "IceDark"), ((0.84, 0.22, 0.05), (1.22, 0.16, 0.98), 0.075, "Ice"),
            ((0.78, 0.50, 0.05), (0.95, 0.62, 1.72), 0.090, "Ice"), ((0.88, 0.08, 0.05), (1.16, -0.06, 0.60), 0.060, "IceDark"),
            ((0.84, -0.06, 0.05), (1.02, -0.20, 0.42), 0.048, "Ice"), ((0.92, 0.30, 0.03), (1.36, 0.36, 0.56), 0.050, "Ice"),
            ((0.84, -0.17, 0.04), (0.98, -0.36, 0.25), 0.035, "Ice"), ((0.95, 0.12, 0.02), (1.32, 0.02, 0.33), 0.036, "IceDark"),
        ):
            crystal(side, look_, foot, tip, r, edge=0.16, tip=0.3)
        rime(side, [(0.86, -0.22, 0.12), (0.98, 0.10, 0.12), (0.80, 0.55, 0.12)], 0.05, 0.075, 60)
        pile.merge(side, flip)


def fan(pile):
    """The half snowflake. Long arms every 60 degrees carry side branches; plain blades fill the gaps behind them."""

    def set_blade(angle, start, reach, width, depth, layer, look_, cup, branches=()):
        place = BACK @ at(0, layer, HUB) @ turn(angle, "Y") @ turn(cup, "X") @ at(0, 0, start)
        length = reach - start
        blade(pile, look_, length, width, depth, place, tip=pile.rng.uniform(-0.1, 0.1), skew=pile.rng.choice((-1, 1)) * (0.02 if branches else 0.05))
        for where, size in branches:
            for s in (-1, 1):
                root = place @ at(s * blade_width(where) * width * 0.30, -0.012, where * length) @ turn(60 * s, "Y") @ turn(6, "X")
                blade(pile, "Ice", size, 0.055 + size * 0.15, depth * 0.62, root, belly=0.34, foot=0.86, tip=0, skew=0.03 * s)
        return place, length

    def face(t, depth):
        return -depth / 2 * (0.55 + 0.45 * blade_width(t)) - 0.0005

    main = []
    for angle, reach, width in ((0, 2.46, 0.40), (60, 1.86, 0.34), (-60, 1.86, 0.34)):
        branches = ((0.36, 0.52), (0.50, 0.74), (0.64, 0.60), (0.78, 0.36)) if angle == 0 else ((0.40, 0.38), (0.55, 0.56), (0.70, 0.42), (0.83, 0.24))
        main.append((*set_blade(angle, 0.30, reach, width, 0.13, 0.17, "IceDark", 7, branches), width, 0.13))
    for s in (-1, 1):
        place, length = set_blade(30 * s, 0.30, 2.02, 0.30, 0.11, 0.26, "Ice", 6)
        # The plain blades carry a silver chevron every hand's breadth.
        for i in range(6):
            t = 0.36 + i * 0.075
            x = 0.055 * blade_width(t)
            for q in (-1, 1):
                stroke(pile, "Silver", (q * x, t * length), (0, t * length + 0.055), 0.014, 0.008, place @ at(0, face(t, 0.11), 0))
        for angle, reach, width in ((15, 1.72, 0.24), (45, 1.52, 0.24), (76, 1.36, 0.24), (92, 1.12, 0.22), (108, 0.90, 0.20)):
            set_blade(angle * s, 0.28, reach, width, 0.10, 0.34, "IceDark" if angle in (15, 45, 92) else "Ice", 7)

    # Silver spine and runes let into the flat face of the three long arms.
    for place, length, width, depth in main:
        for i, t in enumerate((0.27, 0.355, 0.44, 0.525, 0.61)):
            rune(pile, i * 3 + int(length * 7), 0.115, place @ at(0, face(t, depth), t * length), lift=0.007)
        for s in (-1, 1):
            for a, b in ((0.22, 0.40), (0.42, 0.63), (0.67, 0.86)):
                xa, xb = (s * width / 2 * (0.42 + 0.02) * blade_width(t) for t in (a, b))
                ya, yb = face(a, depth), face(b, depth)
                stroke(pile, "Silver", (xa, a * length), (xb, b * length), 0.013, 0.008, place @ Matrix(((1, 0, 0, 0), (0, 1, (yb - ya) / ((b - a) * length), ya - (yb - ya) / (b - a) * a), (0, 0, 1, 0), (0, 0, 0, 1))))
        flake(pile, "Silver", 0.075, "plate", 0.012, 0.010, place @ at(0, face(0.72, depth), 0.71 * length))

    # Young crystals crowd the roots of the blades and hide where they leave the panel.
    rng = pile.rng
    for i in range(46):
        a = math.radians(-118 + 236 * i / 45 + rng.uniform(-2, 2))
        if abs(math.degrees(a)) < 8 or 54 < abs(math.degrees(a)) < 66:
            continue
        root = Vector((math.sin(a) * 0.46, rng.uniform(0.10, 0.20), math.cos(a) * 0.50))
        tall = rng.uniform(0.14, 0.40)
        crystal(pile, "Ice" if i % 3 else "IceDark", BACK @ (root + Vector((0, 0, HUB))), BACK @ (root + Vector((math.sin(a) * tall, -0.03, math.cos(a) * tall + HUB))), 0.022 + tall * 0.07, edge=0.14)


def back(pile):
    # The carved panel: narrow at the seat, wide at the shoulders, a gothic point above the gem.
    def shape(inset=0.0, foot=-0.42):
        top = arch(0.56, 1.22, 0.98, None, -inset, 9)
        return [Vector((-0.47 + inset, 0, foot))] + top + [Vector((0.47 - inset, 0, foot))]

    plate(pile, "IceDark", [shape()], 0.02, 0.10, 0.014, BACK, back=True)
    sweep(pile, "IceDark", shape(0.035), [(-0.045, 0), (-0.04, 0.02), (-0.018, 0.045), (0.012, 0.05), (0.03, 0.036), (0.035, 0)], place=BACK @ at(0, 0.02, 0))
    sweep(pile, "Silver", shape(0.092), vee(0.018, 0.014), place=BACK @ at(0, 0.02, 0))

    pad = arch(0.35, 0.60, 0.36, 0.0, steps=8)
    quilt(pile, pad, 0.02, 0.070, BACK)
    sweep(pile, "Ice", arch(0.35, 0.60, 0.36, 0.0, 0.022, 8), [(-0.026, 0), (-0.02, 0.03), (0, 0.04), (0.02, 0.026), (0.026, 0)], place=BACK @ at(0, 0.02, 0))

    # Cut lozenges stand on the bare field beside the pad and under the ring.
    for s in (-1, 1):
        for i in range(9):
            z = 0.10 + i * 0.118
            x = s * (0.405 + 0.075 * min(z / 1.22, 1) * 0.55)
            lathe(pile, "Ice", [(0.040, 0), (0.030, 0.010), (0, 0.016)], 4, BACK @ at(x, 0.02, z) @ grow(0.55, 1, 1.35) @ UPRIGHT, caps=(False, False))
        for x, z in ((0.075, 1.055), (0.15, 1.03), (0.225, 0.985)):
            lathe(pile, "Ice", [(0.040, 0), (0.030, 0.010), (0, 0.016)], 4, BACK @ at(s * x, 0.02, z + 0.02) @ grow(0.7, 1, 1.1) @ UPRIGHT, caps=(False, False))

    # The gem, its silver setting and a ring of runes.
    hub = BACK @ at(0, 0.02, HUB)
    sweep(pile, "Silver", [Vector((0.36 * math.sin(TAU * i / 48), 0, 0.36 * math.cos(TAU * i / 48))) for i in range(48)], bar(0.016, 0.012), closed=True, place=hub)
    sweep(pile, "Silver", [Vector((0.245 * math.sin(TAU * i / 36), 0, 0.245 * math.cos(TAU * i / 36))) for i in range(36)], bar(0.012, 0.012), closed=True, place=hub)
    for i in range(12):
        rune(pile, i * 7 + 2, 0.075, hub @ turn(30 * i + 15, "Y") @ at(0, 0, 0.302))
    flake(pile, "Silver", 0.235, "star", 0.026, 0.028, hub, core=False)
    cut = lambda k, y: [Vector((0.12 * k * math.sin(TAU * i / 6), y, 0.185 * k * math.cos(TAU * i / 6))) for i in range(6)]
    pile.add("Violet", *loft([cut(0.86, -0.015), cut(1.0, -0.045), cut(0.62, -0.090), cut(0.40, -0.098)]), hub)
    for i in range(6):
        a = TAU * i / 6
        p = Vector((0.12 * math.sin(a), 0, 0.185 * math.cos(a)))
        tube(pile, "Silver", [p * 1.22 + Vector((0, -0.005, 0)), p * 1.16 + Vector((0, -0.045, 0)), p * 0.98 + Vector((0, -0.062, 0)), p * 0.80 + Vector((0, -0.078, 0))], [0.016, 0.014, 0.010, 0.0], 5, hub)
    # Behind: a boss that covers the roots of the blades, a frame, and a tall snowflake below it.
    rear = BACK @ turn(180) @ at(0, -0.12, 0)
    lathe(pile, "IceDark", [(0.50, -0.02), (0.50, 0.17), (0.44, 0.24), (0.30, 0.24), (0.27, 0.20)], 6, rear @ at(0, 0, HUB) @ UPRIGHT, phase=30, caps=(False, True))
    lathe(pile, "Silver", [(0.455, 0.232), (0.44, 0.252), (0.425, 0.24)], 6, rear @ at(0, 0, HUB) @ UPRIGHT, phase=30, caps=(False, False))
    flake(pile, "Silver", 0.25, "fern", 0.032, 0.026, rear @ at(0, -0.20, HUB))
    for i in range(6):
        rune(pile, i * 3, 0.10, rear @ at(0, -0.24, HUB) @ turn(60 * i, "Y") @ at(0, 0, 0.325))
    sweep(pile, "IceDark", arch(0.40, 0.62, 0.30, -0.32, steps=7), [(-0.05, 0), (-0.04, 0.03), (-0.01, 0.045), (0.03, 0.03), (0.05, 0)], place=rear)
    sweep(pile, "Silver", arch(0.40, 0.62, 0.30, -0.32, -0.08, 7), vee(0.014, 0.010), place=rear)
    flake(pile, "Silver", 0.27, "fern", 0.034, 0.024, rear @ at(0, 0, 0.42))
    runes(pile, 5, 0.12, 0.12, rear @ at(0, 0, 0.0), 2)

    # A small flake in each shoulder and three runes under the point.
    for s in (-1, 1):
        flake(pile, "Silver", 0.075, "plate", 0.011, 0.010, BACK @ at(s * 0.385, 0.02, 1.12))
    runes(pile, 1, 0.12, 0.1, BACK @ at(0, 0.02, HUB + 0.47), 4)

    # Side posts: six-sided shafts that end in crystals and clasp the blades.
    for s, flip in mirrored():
        post = BACK @ at(0.60, 0.03, 0)
        side = Pile(20 + s)
        lathe(side, "IceDark", [(0.10, -0.44), (0.10, -0.30), (0.078, -0.26), (0.070, 0.1), (0.066, 0.92), (0.092, 0.97), (0.092, 1.02), (0.06, 1.05)], 6, post)
        for z in (-0.27, 0.22, 0.60, 0.94):
            lathe(side, "Silver", [(0.070, z - 0.018), (0.090, z), (0.070, z + 0.018)], 6, post, caps=(False, False))
        crystal(side, "Ice", post @ Vector((0, 0, 1.03)), post @ Vector((0.05, 0, 1.52)), 0.062, edge=0.16)
        for i in range(5):
            a = TAU * i / 5 + 0.4
            crystal(side, "Ice", post @ Vector((0.05 * math.cos(a), 0.05 * math.sin(a), 1.02)), post @ Vector((0.13 * math.cos(a) + 0.03, 0.13 * math.sin(a), 1.17 + 0.03 * (i % 3))), 0.026)
        for z, k in ((0.41, 0), (0.77, 3)):
            rune(side, k, 0.13, post @ at(0, -0.0585, z), lift=0.007)
        pile.merge(side, flip)
    rime(pile, [BACK @ p for p in shape(-0.01)[2:-2]], 0.02, 0.045, 110)


icelib.reset()
pile = Pile(11)
seat(pile)
arms(pile)
fan(pile)
back(pile)
made = pile.objects("throne")
icelib.export("throne", made, budget=80000)

NIGHT = [((-3.5, -4, 5), 420, (0.6, 0.82, 1), 2.0), ((3.5, -2, 1.5), 90, (0.35, 0.5, 1), 2.0), ((0.5, 4, 5), 650, (0.35, 0.85, 1), 3.0)]
if wants("front"):
    look("throne-front", (0, -8.5, 2.0), (0, 0, 2.2), 58, (640, 800), 40, NIGHT)
if wants("near"):
    person_ = person(1.9, 0, 0, 1.75)
    look("throne-near", (1.1, -2.6, 1.65), (0, 0, 1.15), 28, (720, 720), 48, NIGHT)
if wants("side"):
    look("throne-side", (5.5, -6.0, 2.2), (0, 0.2, 2.1), 58, (640, 800), 40, NIGHT)
if wants("back"):
    look("throne-back", (-4.5, 7.0, 2.6), (0, 0.2, 2.1), 58, (640, 800), 32, [((-3.5, 5, 5), 420, (0.6, 0.82, 1), 2.0)])
if wants("claw"):
    look("throne-claw", (-0.1, -1.5, 1.25), (0.5, -0.2, 0.62), 40, (700, 600), 48, NIGHT)
if wants("gem"):
    look("throne-gem", (0.5, -1.7, 1.75), (0, 0.4, 2.25), 32, (700, 700), 48, NIGHT)
if wants("dark"):
    # The silhouette alone, as from the far end of the room.
    for obj in made:
        obj.data.materials.clear()
        obj.data.materials.append(icelib.material("IceDark"))
    look("throne-dark", (0, -40, 0.2), (0, 0, 2.2), 260, (400, 500), 16, [], (0.4, 0.6, 0.8))
