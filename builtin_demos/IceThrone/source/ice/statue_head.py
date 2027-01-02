"""statue-head: an ice dragon's head that grows out of a wall on a six-pointed plaque.

blender.sh statue_head.py -- [look] [rough]
The back is flat on the plane y = 0 and the head reaches 0.8 m to -Y; the middle of the plaque is the origin.
"""
import math
import os
import random
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import icelib
from statue_lib import Frame, Sculpt, ball, bundle, carve, feather, finish, halfspace, lathe, lock, loft, saw, settle, sheet, shard, spin, spline, unit, vec


def skull():
    """Neck, upper and lower jaw as one field, with the head's frame: -Y out of the wall, tipped down."""
    s = Sculpt()
    bands = lambda u, v, t: saw(1 - t, 0.125, 0.013, 0.16) * np.clip(-v / 0.03, 0, 1)
    s.add(loft([(0, 0.06, -0.055, 0.145, 0.155, 0.15), (0, -0.10, -0.045, 0.120, 0.135, 0.135), (0, -0.24, 0.01, 0.095, 0.11, 0.115), (0, -0.34, 0.045, 0.085, 0.095, 0.10)], n=2.2, samples=30, bulge=bands))
    h = Frame(vec(0, -0.33, 0.085), spin((1, 0, 0), 13))
    # cranium and muzzle: a flat wedge, wide at the cheeks
    s.add(loft([(0, 0.06, -0.01, 0.085, 0.060, 0.07), (0, -0.04, 0.0, 0.108, 0.062, 0.07), (0, -0.14, -0.008, 0.096, 0.056, 0.052), (0, -0.25, -0.018, 0.070, 0.050, 0.038), (0, -0.36, -0.026, 0.066, 0.046, 0.034), (0, -0.425, -0.036, 0.050, 0.032, 0.028)], h, n=2.8, samples=36), 0.02)
    j = Frame(h.at((0, -0.02, -0.075)), h.turn @ spin((1, 0, 0), 24))
    s.add(loft([(0, 0.03, 0.0, 0.080, 0.045, 0.045), (0, -0.10, -0.012, 0.070, 0.026, 0.034), (0, -0.24, -0.010, 0.050, 0.018, 0.026), (0, -0.35, 0.002, 0.036, 0.018, 0.022), (0, -0.385, 0.010, 0.020, 0.014, 0.016)], j, n=2.6), 0.018)
    s.cut(loft([(0, -0.05, 0.026, 0.045, 0.016, 0.016), (0, -0.20, 0.018, 0.036, 0.014, 0.014), (0, -0.34, 0.024, 0.020, 0.012, 0.012)], j), 0.006)
    s.add(loft([(0, 0.0, 0.018, 0.022, 0.012, 0.012), (0, -0.16, 0.020, 0.024, 0.011, 0.011), (0, -0.27, 0.048, 0.016, 0.008, 0.008), (0, -0.32, 0.070, 0.003, 0.003, 0.003)], j), 0.004)  # tongue
    s.add(loft([(0, 0.02, 0.065, 0.016, 0.014, 0.014), (0, -0.20, 0.028, 0.012, 0.012, 0.012), (0, -0.38, 0.010, 0.008, 0.008, 0.008)], h), 0.012)  # ridge of the nose
    for x in (1, -1):
        s.add(loft([(*h.at((0.040 * x, -0.265, 0.012)), 0.012, 0.012, 0.012), (*h.at((0.072 * x, -0.165, 0.040)), 0.020, 0.018, 0.018), (*h.at((0.104 * x, -0.06, 0.062)), 0.020, 0.018, 0.018), (*h.at((0.120 * x, 0.05, 0.088)), 0.010, 0.010, 0.010)]), 0.010)  # brow
        s.cut(ball(h.at((0.094 * x, -0.125, 0.014)), (0.026, 0.040, 0.022), h.turn), 0.006)
        s.add(loft([(*h.at((0.100 * x, 0.02, -0.03)), 0.026, 0.026, 0.026), (*h.at((0.092 * x, -0.10, -0.030)), 0.018, 0.018, 0.018), (*h.at((0.064 * x, -0.24, -0.040)), 0.010, 0.010, 0.010), (*h.at((0.058 * x, -0.37, -0.050)), 0.009, 0.010, 0.010)]), 0.010)  # lip
        s.add(ball(h.at((0.034 * x, -0.395, 0.002)), (0.021, 0.030, 0.020), h.turn), 0.010)
        s.cut(ball(h.at((0.042 * x, -0.415, 0.006)), (0.010, 0.017, 0.008), h.turn @ spin((1, 0, 0), 30)), 0.003)
        s.add(ball(h.at((0.098 * x, 0.01, -0.045)), (0.030, 0.055, 0.050), h.turn), 0.012)  # hinge of the jaw
    s.keep(halfspace(vec(0, 0, 0), (0, 1, 0)))
    return s, h, j


def build(fine):
    rng = random.Random(3)
    field, h, j = skull()
    v = 0.0042 if fine else 0.007
    out = [carve("skull", field, v, 12000, "Ice", low=(-0.3, -0.85, -0.45), high=(0.3, 0.006, 0.3))]
    teeth, horns, eyes = [], [], []
    for row in range(6):  # pointed scales down the back and sides of the neck, each row over the next
        t = row / 5
        centre = vec(0, -0.125 - 0.165 * t, -0.040 + 0.068 * t)
        for i in range(9):
            a = math.radians(-112 + 224 * (i + 0.5 * (row % 2)) / 8.5)
            around = vec(math.sin(a), 0, math.cos(a))
            root, skin = settle(field, centre + around * 0.19, -around)
            back = vec(0, 1, -0.2)
            back = unit(back - skin * np.dot(back, skin))
            horns.append(feather(root - skin * 0.004, unit(back + skin * 0.30), skin, 0.092 - 0.022 * t, 0.030 - 0.007 * t, 0.10, 0.012))
    for x in (1, -1):
        eyes.append((lambda q: (q[0] * 0.021 + h.at((0.077 * x, -0.122, 0.014)), q[1]))(lathe([(0, -1), (0.7, -0.7), (1, 0), (0.7, 0.7), (0, 1)], 10)))
        for i in range(8):
            t = i / 7
            at = h.at((x * (0.074 - 0.030 * t**0.8), -0.12 - 0.285 * t, -0.052 - 0.006 * t))
            long = (0.060 if i in (6,) else 0.030 + 0.010 * (i % 2)) * (1.15 if i > 3 else 0.9)
            teeth.append(lathe([(0.0095, 0.012), (0.0085, 0.0), (0.0055, -long * 0.55), (0, -long)], 6, Frame(at, h.turn @ spin((1, 0, 0), -10))))
        for i in range(7):
            t = i / 6
            at = j.at((x * (0.060 - 0.032 * t), -0.10 - 0.255 * t, 0.014 + 0.010 * t))
            long = (0.050 if i == 5 else 0.026 + 0.008 * (i % 2))
            teeth.append(lathe([(0.0085, -0.012), (0.0080, 0.0), (0.005, long * 0.55), (0, long)], 6, Frame(at, j.turn)))
        # great horns, then a fan of smaller spines down the cheek
        root = h.at((0.070 * x, 0.045, 0.040))
        horns.append(lock([root - h.way((0, -0.02, 0.02)), root + vec(0.035 * x, 0.075, 0.085), root + vec(0.085 * x, 0.155, 0.175), root + vec(0.10 * x, 0.18, 0.285), root + vec(0.075 * x, 0.13, 0.375)], 0.034, 0.034, up=(0.4 * x, -0.4, 0.8), rows=14, grow=0.05))
        for i, (up, out_, long) in enumerate(((0.02, 0.100, 0.20), (-0.025, 0.112, 0.17), (-0.065, 0.108, 0.15), (-0.10, 0.092, 0.12))):
            root = h.at((out_ * x, 0.03, up))
            horns.append(lock([root, root + vec(0.05 * x, 0.05, 0.02 - 0.012 * i), root + vec(long * 0.62 * x, long * 0.62, (0.42 - 0.26 * i) * long), root + vec(long * 0.86 * x, long * 1.05, (0.75 - 0.35 * i) * long)], 0.020, 0.014, up=(0, -0.5, 1), rows=8, grow=0.12))
    horns.append(shard(h.at((0, -0.375, 0.012)), h.way((0, 0.045, 0.085)), 0.017, 6, 0.85))  # the horn of the nose
    crest = spline([h.at((0, -0.02, 0.066)), h.at((0, 0.07, 0.062)), vec(0, -0.18, 0.135), vec(0, -0.06, 0.085)], 7)
    for i, c in enumerate(crest):
        horns.append(lock([c - vec(0, 0, 0.02), c + vec(0, 0.02, 0.045), c + vec(0, 0.065, 0.085 - 0.004 * i)], 0.012, 0.030, up=(0, -0.7, 0.7), rows=6, grow=0.1))
    beard = [j.at((0.014 * (i - 1), -0.335 + 0.03 * (i % 2), -0.012)) for i in range(3)]
    for i, c in enumerate(beard):
        horns.append(shard(c, vec(0.02 * (i - 1), 0.05, -0.085 - 0.045 * (i % 2)), 0.013, 6, 0.8, i))
    out.append(bundle("horns", horns + teeth, "Ice", 28))
    out.append(bundle("eyes", eyes, "Rune", 50))
    # the plaque: six carved leaves behind a moulded ring
    f = Frame((0, 0, -0.03), spin((1, 0, 0), 90))
    parts = [lathe([(0.250, 0), (0.250, 0.022), (0.236, 0.034), (0.222, 0.036), (0.212, 0.050), (0.196, 0.054), (0.182, 0.044), (0.176, 0.030), (0, 0.030)], 36, f)]
    for i in range(6):
        a = math.radians(60 * i + 90)
        d, e = vec(math.cos(a), math.sin(a), 0), vec(-math.sin(a), math.cos(a), 0)
        rows = [(0.215, 0.050), (0.265, 0.066), (0.315, 0.046), (0.385, 0.0)]
        verts, faces = [], []
        for r, w in rows:
            verts += [f.at(d * r - e * w), f.at(d * r - e * w + vec(0, 0, 0.022)), f.at(d * r + vec(0, 0, 0.046 if w else 0.02)), f.at(d * r + e * w + vec(0, 0, 0.022)), f.at(d * r + e * w)]
        for k in range(3):
            faces += [(k * 5 + n, k * 5 + n + 1, k * 5 + n + 6, k * 5 + n + 5) for n in range(4)]
        parts.append((np.array(verts), faces))
    out.append(bundle("plaque", parts, "Marble", 24))
    return out


def main():
    words = sys.argv[sys.argv.index("--") + 1 :] if "--" in sys.argv else []
    icelib.reset()
    made = build("rough" not in words)
    icelib.report(made)
    if "look" in words:
        sheet("/home/declan/.cache/ice-throne-demo/statues/head-clay.png", made, yaws=(0, 40, 90, 180), size=560, samples=12, tilt=6)
    finish("statue-head", made, 20000)


main()
