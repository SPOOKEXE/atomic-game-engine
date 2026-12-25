"""The crouching snow griffins of the hall stairs: statue-guardian-a and its mirror image statue-guardian-b.

blender.sh statue_guardian.py -- [look] [rough]
A cat's body crouched to spring, an eagle's head and fore claws, wings half raised, on a newel block 1.1 wide. Front at -Y.
"""
import math
import os
import random
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import icelib
from statue_lib import Frame, Sculpt, ball, bundle, carve, feather, finish, halfspace, lathe, lock, loft, place, sheet, settle, spin, spline, unit, vec

BLOCK = 0.84  # top of the newel
WIDE = 0.55


def g(f, z, x=0.0):
    """A place from forward, above the block, and left."""
    return vec(x, -f, z)


def beast():
    """Body, legs and head as one field, and the frame of the head."""
    s = Sculpt()
    r = lambda f, z, w, up, low, n=2.2, egg=0.0: (0, -f, z, w, up, low, n, egg)
    s.add(loft([r(-0.36, 0.31, 0.10, 0.11, 0.12), r(-0.22, 0.36, 0.155, 0.15, 0.17), r(-0.02, 0.36, 0.135, 0.125, 0.13), r(0.16, 0.42, 0.165, 0.15, 0.17, 2.2, 0.1), r(0.30, 0.52, 0.15, 0.15, 0.17)], samples=40))
    s.add(loft([(0, -0.20, 0.46, 0.13, 0.14, 0.15), (0, -0.31, 0.62, 0.105, 0.12, 0.125), (0, -0.365, 0.76, 0.085, 0.10, 0.09), (0, -0.40, 0.86, 0.075, 0.085, 0.07)]), 0.035)
    s.add(ball(g(0.33, 0.45), (0.12, 0.12, 0.16), spin((1, 0, 0), 20)), 0.025)
    # head of an eagle: flat crown, deep brow, hooked bill
    h = Frame(g(0.42, 0.90), spin((1, 0, 0), 16))
    s.add(loft([(0, 0.07, -0.01, 0.075, 0.07, 0.075), (0, -0.02, 0.005, 0.088, 0.075, 0.085), (0, -0.10, -0.01, 0.070, 0.058, 0.070), (0, -0.16, -0.022, 0.048, 0.044, 0.050)], h, n=2.5), 0.03)
    bill = [(0, -0.12, -0.012, 0.050, 0.044, 0.030), (0, -0.20, -0.012, 0.040, 0.040, 0.026), (0, -0.27, -0.032, 0.027, 0.032, 0.022), (0, -0.312, -0.075, 0.014, 0.018, 0.016), (0, -0.312, -0.115, 0.003, 0.004, 0.004)]
    s.add(loft(bill, h, n=1.8), 0.006)
    s.add(loft([(0, -0.10, -0.075, 0.040, 0.016, 0.018), (0, -0.20, -0.085, 0.028, 0.012, 0.016), (0, -0.262, -0.095, 0.008, 0.006, 0.010)], h), 0.008)
    for x in (1, -1):
        s.add(loft([(*h.at((0.050 * x, -0.150, 0.032)), 0.017, 0.012, 0.012), (*h.at((0.080 * x, -0.075, 0.046)), 0.026, 0.017, 0.012), (*h.at((0.094 * x, 0.03, 0.075)), 0.016, 0.020, 0.010), (*h.at((0.105 * x, 0.12, 0.120)), 0.003, 0.004, 0.003)]), 0.006)
        s.cut(ball(h.at((0.086 * x, -0.082, 0.018)), (0.024, 0.034, 0.020), h.turn), 0.004)
        s.add(ball(h.at((0.069 * x, -0.084, 0.014)), 0.0190), 0.0)
        s.cut(ball(h.at((0.040 * x, -0.172, 0.006)), (0.008, 0.014, 0.007), h.turn))
        # ears
        s.add(loft([(*h.at((0.055 * x, 0.02, 0.055)), 0.026, 0.018, 0.018), (*h.at((0.085 * x, 0.07, 0.135)), 0.024, 0.014, 0.014), (*h.at((0.105 * x, 0.125, 0.215)), 0.003, 0.003, 0.003)]), 0.012)
        # hind leg folded under, thigh high
        hip, knee, hock, toe = g(-0.22, 0.38, 0.13 * x), g(0.06, 0.22, 0.225 * x), g(-0.30, 0.09, 0.215 * x), g(-0.10, 0.035, 0.225 * x)
        s.add(loft([(*hip, 0.09, 0.15, 0.15), (*(hip * 0.45 + knee * 0.55), 0.085, 0.125, 0.13), (*knee, 0.062, 0.07, 0.075)]), 0.016)
        s.add(loft([(*knee, 0.055, 0.062, 0.062), (*(knee * 0.5 + hock * 0.5), 0.05, 0.048, 0.05), (*hock, 0.034, 0.038, 0.038)]), 0.014)
        s.add(loft([(*hock, 0.036, 0.04, 0.036), (*(hock * 0.45 + toe * 0.55), 0.040, 0.036, 0.036), (*toe, 0.05, 0.034, 0.034)]), 0.014)
        # fore leg: shoulder, planted straight, feathered to the wrist
        blade, elbow, wrist, paw = g(0.20, 0.50, 0.125 * x), g(0.13, 0.28, 0.185 * x), g(0.30, 0.10, 0.19 * x), g(0.37, 0.045, 0.195 * x)
        s.add(loft([(*blade, 0.065, 0.12, 0.11), (*(blade * 0.5 + elbow * 0.5), 0.068, 0.105, 0.095), (*elbow, 0.055, 0.065, 0.065)]), 0.014)
        s.add(loft([(*elbow, 0.055, 0.062, 0.062), (*(elbow * 0.5 + wrist * 0.5), 0.046, 0.05, 0.05), (*wrist, 0.032, 0.034, 0.034)]), 0.016)
        s.add(loft([(*wrist, 0.033, 0.034, 0.034), (*paw, 0.045, 0.03, 0.03)]), 0.012)
        for foot, size in ((paw, 1.0), (toe, 0.9)):
            for a in (-26, 0, 26):
                way = vec(math.sin(math.radians(a + 6 * x)), -math.cos(math.radians(a)), 0)
                a0, a1, a2, a3 = foot, foot + way * 0.07 * size + vec(0, 0, 0.012), foot + way * 0.115 * size + vec(0, 0, -0.008), foot + way * 0.165 * size + vec(0, 0, -0.045)
                s.add(loft([(*a0, 0.022, 0.026, 0.026), (*a1, 0.022, 0.024, 0.022), (*a2, 0.015, 0.017, 0.017), (*a3, 0.002, 0.003, 0.003)]), 0.006)
    s.keep(halfspace(vec(0, 0, 0), (0, 0, -1)))
    return s, h


def wing(x):
    """A half raised wing: an arm of three bones with three ranks of overlapping feathers. Gives feathers and the arm field."""
    root, elbow, wrist, tip = g(0.14, 0.56, 0.10 * x), g(-0.10, 0.84, 0.25 * x), g(0.03, 1.10, 0.37 * x), g(-0.13, 1.24, 0.42 * x)
    arm = Sculpt().add(loft([(*root, 0.05, 0.08, 0.08), (*elbow, 0.036, 0.055, 0.055)]))
    arm.add(loft([(*elbow, 0.036, 0.055, 0.055), (*wrist, 0.030, 0.045, 0.045), (*tip, 0.014, 0.018, 0.018)], samples=20), 0.03)
    edge = spline([g(0.10, 0.60, 0.13 * x), g(-0.06, 0.82, 0.25 * x), g(-0.01, 0.98, 0.315 * x), g(0.01, 1.08, 0.36 * x), g(-0.11, 1.22, 0.415 * x)], 60)
    out = unit(vec(x, 0.10, -0.30))
    parts = []
    for rank, (count, start, stop, size, width, lift) in enumerate(((13, 0.10, 1.0, 1.0, 0.052, 0.0), (12, 0.06, 0.97, 0.56, 0.050, 0.016), (11, 0.03, 0.94, 0.30, 0.046, 0.030))):
        for i in range(count):
            t = i / (count - 1)
            at = edge[int((start + (stop - start) * t) * 59)]
            angle = math.radians(188 - 62 * t**1.3)  # from flat back to steep up
            along = vec(x * (0.02 + 0.20 * t), -math.cos(angle), math.sin(angle) + 0.02)
            long = (0.42 + 0.28 * math.sin(math.pi * min(0.25 + t * 0.55, 1))) * size
            parts.append(feather(at + out * (lift + 0.0016 * i), along, out, long, width * (1 + 0.15 * t), 0.05))
    return parts, arm


def newel(rng):
    """The block it sits on: moulded foot and cap, sunk panels with a pointed arch. Gives the stone and its icicles."""
    w = WIDE
    parts, ice = [], []
    rows = [(w, 0), (w, 0.09), (w - 0.025, 0.12), (w - 0.045, 0.125), (w - 0.06, 0.15), (w - 0.06, BLOCK - 0.17), (w - 0.045, BLOCK - 0.145), (w - 0.02, BLOCK - 0.115), (w, BLOCK - 0.105), (w, BLOCK - 0.03), (w - 0.022, BLOCK)]
    verts, faces = [], []
    chamfer = 0.05
    for r, z in rows:
        c = chamfer
        verts += [(r - c, -r, z), (r, -r + c, z), (r, r - c, z), (r - c, r, z), (-r + c, r, z), (-r, r - c, z), (-r, -r + c, z), (-r + c, -r, z)]
    for i in range(len(rows) - 1):
        faces += [(i * 8 + j, i * 8 + (j + 1) % 8, i * 8 + 8 + (j + 1) % 8, i * 8 + 8 + j) for j in range(8)]
    faces.append(tuple(range(len(verts) - 8, len(verts))))
    parts.append((np.array(verts), faces))
    for k in range(4):
        turn = spin((0, 0, 1), 90 * k)
        frame = Frame((0, 0, 0), turn)
        y = -(w - 0.06)
        arch = [(-0.27, 0.185), (-0.27, 0.40), (-0.255, 0.47), (-0.21, 0.54), (-0.125, 0.61), (0.0, 0.668), (0.125, 0.61), (0.21, 0.54), (0.255, 0.47), (0.27, 0.40), (0.27, 0.185)]
        ring = []
        for grow, out in ((1.0, 0.0), (0.97, 0.026), (0.92, 0.026), (0.90, 0.012), (0.86, 0.012), (0.83, 0.0)):
            ring.append([frame.at((a * grow, y - out, 0.42 + (b - 0.42) * grow)) for a, b in arch])
        n = len(arch)
        parts.append((np.array([p for one in ring for p in one]), [(i * n + j, i * n + (j + 1) % n, i * n + n + (j + 1) % n, i * n + n + j) for i in range(5) for j in range(n)]))
        centre = frame.at((0, y, 0.39))
        for a in range(6):
            d = frame.way((math.sin(math.radians(60 * a)), 0, math.cos(math.radians(60 * a))))
            e = np.cross(d, frame.way((0, -1, 0)))
            leaf = [centre + d * 0.02, centre + d * 0.10 + e * 0.034, centre + d * 0.175, centre + d * 0.10 - e * 0.034, centre + d * 0.095 + frame.way((0, -0.026, 0))]
            parts.append((np.array(leaf), [(0, 1, 4), (1, 2, 4), (2, 3, 4), (3, 0, 4)]))
        # a slim shaft on the corner, and icicles under the cap
        corner = frame.at((w - 0.095, -(w - 0.095), 0))
        parts.append(lathe([(0.062, 0.15), (0.062, 0.18), (0.044, 0.20), (0.040, 0.225), (0.040, BLOCK - 0.235), (0.046, BLOCK - 0.22), (0.066, BLOCK - 0.185), (0.066, BLOCK - 0.15)], 8, Frame(corner)))
        for i in range(9):
            u = -0.46 + 0.115 * i + rng.uniform(-0.03, 0.03)
            drop = rng.uniform(0.04, 0.13) * (1.2 if i in (0, 8) else 0.9)
            ice.append(lathe([(0.017, 0.012), (0.012, -drop * 0.45), (0, -drop)], 5, Frame(frame.at((u, -(w - 0.012), BLOCK - 0.105)))))
    return parts, ice


def build(fine):
    rng = random.Random(12)
    body, head = beast()
    lift = vec(0, 0, BLOCK)
    feathers, arms = [], Sculpt().add(body)
    for x in (1, -1):
        made, arm = wing(x)
        feathers += made
        arms.add(arm, 0.03)
    v = 0.007 if fine else 0.014
    out = [carve("beast", arms, v, 19000, "Marble")]
    # ruff of the neck, chest feathers, mane down the spine, tail
    ruff = []
    whole = Sculpt().add(body)
    rows = 9
    for row in range(rows):
        t = row / (rows - 1)
        centre = g(0.395 - 0.14 * t, 0.86 - 0.42 * t)
        count = 11 + row // 2
        for i in range(count):
            a = math.radians(-150 + 300 * (i + 0.5 * (row % 2)) / (count - 0.5))
            around = vec(math.sin(a), -math.cos(a), -0.15)
            root, skin = settle(whole, centre + around * 0.11, -around)
            down = vec(0, 0.22, -1.0)
            down = unit(down - skin * np.dot(down, skin))
            size = 0.080 + 0.062 * math.sin(math.pi * min(t * 0.75 + 0.1, 1))
            ruff.append(feather(root - skin * 0.006, unit(down + skin * 0.26), skin, size, 0.25 * size + 0.008, 0.16, 0.011))
    # a crest swept back over the skull
    for i in range(4):
        for x in (1, -1, 0) if i else (1, -1):
            root = head.at((0.030 * x, -0.055 + 0.045 * i, 0.066 - 0.004 * i - 0.010 * abs(x)))
            ruff.append(feather(root, head.way((0.10 * x, 1, 0.16)), head.way((0.25 * x, 0, 1)), 0.115 + 0.022 * i, 0.021, 0.35, 0.012))
    spine = spline([g(0.36, 0.94), g(0.24, 0.80), g(0.13, 0.62), g(0.0, 0.50), g(-0.15, 0.51)], 14)
    for i, c in enumerate(spine):
        for x in (1, -1, 0.05):
            ruff.append(lock([c + vec(0.02 * x, 0, -0.03), c + vec(0.04 * x, 0.05, 0.035), c + vec(0.055 * x, 0.12, 0.03), c + vec(0.05 * x, 0.18, -0.01 + 0.02 * (i % 2))], 0.026, 0.018, up=(0.3 * x, 0, 1), rows=7))
    curl = spline([g(-0.36, 0.33), g(-0.47, 0.20, 0.06), g(-0.46, 0.08, 0.22), g(-0.30, 0.05, 0.36), g(-0.08, 0.06, 0.41), g(0.10, 0.09, 0.42)], 6)
    out.append(carve("tail", loft([(*p, w, w, w) for p, w in zip(curl, (0.040, 0.032, 0.028, 0.026, 0.024, 0.02))], side=(0, 0, 1)), v, 700, "Marble"))
    for i in range(7):
        a = (i - 3) / 3
        ruff.append(lock([curl[-1] - vec(0, -0.03, 0), curl[-1] + vec(0.03 * a, -0.06, 0.03), curl[-1] + vec(0.055 * a, -0.13, 0.04 - 0.02 * abs(a)), curl[-1] + vec(0.03 * a, -0.21, 0.08 - 0.04 * abs(a))], 0.028, 0.02, rows=7))
    out.append(bundle("feathers", feathers + ruff, "Ice", 24))
    place(out, 1.0, lift)
    stone, ice = newel(rng)
    return [bundle("icicles", ice, "Ice", 30), *out, bundle("newel", stone, "Marble", 24)]


def mirrored(objects):
    """The same thing seen in a mirror across X, with its faces and shading turned to match."""
    import bpy
    from mathutils import Matrix

    for obj in objects:
        obj.matrix_world = Matrix.Scale(-1, 4, (1, 0, 0))
    bpy.context.view_layer.update()
    return objects


def main():
    words = sys.argv[sys.argv.index("--") + 1 :] if "--" in sys.argv else []
    icelib.reset()
    made = build("rough" not in words)
    icelib.report(made)
    if "look" in words:
        to = "/home/declan/.cache/ice-throne-demo/statues/guardian"
        sheet(to + "-clay.png", made, size=560, samples=12)
        sheet(to + "-black.png", made, size=300, black=True)
        sheet(to + "-close.png", made, yaws=(0, 40, 90), size=760, samples=14, zoom=2.0, look=(0, -0.2, 1.5))
    finish("statue-guardian-a", made, 45000)
    finish("statue-guardian-b", mirrored(made), 45000)


if __name__ == "__main__":
    main()
