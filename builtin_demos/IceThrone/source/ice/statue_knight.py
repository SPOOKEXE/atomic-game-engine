"""The two rearing war horses with their knights: statue-knight-a (lance raised) and statue-knight-b (lance lowered).

blender.sh statue_knight.py -- [a|b] [look]    `look` draws pictures into ~/.cache/ice-throne-demo/statues
"""
import math
import os
import random
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import icelib
from statue_horse import HIP, Horse, reach, sag
from statue_lib import (
    Field, Frame, Sculpt, aim, ball, box, bundle, carve, cloth, drape, finish, flake, halfspace, lathe, limb, lock, loft, place, plate, polygon, prism, saw,
    shard, sheet, spin, spline, turned, unit, vec,
)

SCALE = 1.2
PLINTH = 0.62  # where the hooves stand
DRUM = 0.47
POSES = {
    "a": dict(
        hip=1.13, pitch=48, neck=-17, head=60, turn=-14, jaw=0.03,
        hind={"left": ((0.36, 0.18), -72, -58), "right": ((0.12, 0.17), -78, -60)},
        fore={"left": ((1.13, 0.98), 14, -98, -122), "right": ((1.10, 0.94), -20, -124, -148)},
        lean=1, twist=0, look=16, lance=(-0.12, 0.76, 0.62), hand=(-0.46, 0.07, 0.40), rein=(0.13, -0.36, 0.24),
    ),
    "b": dict(
        hip=1.15, pitch=43, neck=-14, head=66, turn=20, jaw=0.05,
        hind={"left": ((0.10, 0.18), -78, -60), "right": ((0.34, 0.17), -72, -58)},
        fore={"left": ((1.10, 0.94), -28, -118, -140), "right": ((1.13, 0.98), 6, -92, -112)},
        lean=5, twist=-8, look=-28, lance=(0.04, 0.95, -0.24), hand=(-0.36, -0.12, 0.26), rein=(0.13, -0.36, 0.26),
    ),
}


def tri(x):
    """A wave of straight lines between -1 and 1."""
    return 4 * np.abs(x - np.floor(x + 0.5)) - 1


class Knight:
    """The rider: measured on a man 1.8 m tall, sitting in the saddle of the given horse."""

    def __init__(self, pose, horse):
        self.pose, self.horse = pose, horse
        self.seat = Frame(horse.on(0.57, 1.62), spin((0, 0, 1), pose["twist"]) @ spin((1, 0, 0), pose["lean"]))
        self.body, self.limbs, self.helm = Sculpt(), Sculpt(), Sculpt()
        self._trunk()
        self._helm()
        at = self.seat.at
        self.hand = {-1: at(vec(*pose["hand"])), 1: at(vec(*pose["rein"]))}
        self.ankle = {}
        for x in (1, -1):
            self._arm(x)
            self._leg(x)
        self.all = Sculpt().add(self.body, 0).add(self.limbs, 0).add(self.helm, 0)

    def _trunk(self):
        f, s = self.seat, self.body
        s.add(ball(f.at(vec(0, 0, 0.08)), (0.17, 0.14, 0.13), f.turn))
        breast = loft(
            [(0, 0.0, 0.17, 0.142, 0.105, 0.108), (0, -0.005, 0.25, 0.142, 0.105, 0.120), (0, -0.01, 0.38, 0.176, 0.125, 0.150), (0, 0, 0.49, 0.180, 0.118, 0.128), (0, 0.01, 0.575, 0.125, 0.085, 0.085)],
            f, n=2.3, caps=(0.02, 0.04),
            bulge=lambda u, v, h: 0.016 * np.clip(1 - np.abs(u) / 0.05, 0, 1) * (v < 0) + 0.006 * (np.abs(np.abs(u) - 0.10 - 0.05 * h) < 0.006),
        )
        s.add(breast, 0.0)
        s.add(turned(f, [(0.0, 0.17), (0.150, 0.17), (0.158, 0.185), (0.150, 0.20), (0.0, 0.20)]), 0.0)  # belt
        skirt = loft([(0, 0.01, 0.19, 0.152, 0.118, 0.122), (0, 0.01, 0.02, 0.235, 0.175, 0.185)], Frame(f.origin, f.turn), side=(-1, 0, 0), caps=(0.01, 0.01), bulge=lambda u, v, h: saw(h, 0.25, 0.016))
        s.add(skirt, 0.0)
        s.add(loft([(0, 0.01, 0.55, 0.085, 0.08, 0.085), (0, -0.005, 0.66, 0.072, 0.075, 0.085)], f, caps=(0.02, 0.02), bulge=lambda u, v, h: saw(h, 0.34, 0.010)), 0.0)  # gorget

    def _helm(self):
        turn = self.seat.turn @ spin((0, 0, 1), self.pose["look"]) @ spin((1, 0, 0), 6)
        self.head = h = Frame(self.seat.at(vec(0, -0.01, 0.64)), turn)
        s = self.helm
        s.add(loft([(0, 0.01, 0.0, 0.082, 0.09, 0.095), (0, 0.0, 0.09, 0.100, 0.115, 0.105), (0, 0.0, 0.17, 0.103, 0.12, 0.112), (0, 0.005, 0.235, 0.080, 0.09, 0.085), (0, 0.01, 0.268, 0.03, 0.04, 0.04)], h, caps=(0.01, 0.02)))
        comb = [(0.125, 0.09), (0.145, 0.20), (0.10, 0.285), (0.0, 0.312), (-0.085, 0.27), (-0.10, 0.20)]
        s.add(prism(Frame(h.origin, h.turn @ np.array([[0, 0, 1], [1, 0, 0], [0, 1, 0]])), comb, 0.009), 0.012)
        visor = Sculpt().add(ball(h.at(vec(0, -0.045, 0.115)), (0.112, 0.155, 0.105), h.turn))
        for x in (1, -1):
            visor.keep(halfspace(h.at(vec(0, -0.205, 0.10)), h.way((0.78 * x, -0.62, 0.05))))
            visor.keep(halfspace(h.at(vec(0, -0.205, 0.105)), h.way((0.25 * x, -0.62, -0.62))))
        visor.keep(halfspace(h.at(vec(0, -0.185, 0.135)), h.way((0, -0.55, 0.83))))
        visor.keep(halfspace(h.at(vec(0, 0.035, 0)), h.way((0, 1, 0.12))))
        s.add(visor, 0.0)
        s.cut(box(Frame(h.at(vec(0, -0.12, 0.166)), h.turn), (0.082, 0.09, 0.0065)))
        for x in (1, -1):
            for i in range(3):
                s.cut(box(Frame(h.at(vec((0.035 + 0.02 * i) * x, -0.15 + 0.012 * i, 0.085)), h.turn @ spin((0, 1, 0), 12 * x)), (0.0045, 0.05, 0.022)))
            s.add(ball(h.at(vec(0.106 * x, -0.0, 0.135)), (0.012, 0.022, 0.022), h.turn))
        s.add(turned(Frame(h.at(vec(0, 0.008, -0.005)), h.turn), [(0, 0), (0.128, -0.012), (0.132, 0.0), (0.100, 0.035), (0, 0.035)]))

    def _arm(self, x):
        f, s, hand = self.seat, self.limbs, self.hand[x]
        joint = f.at(vec(0.205 * x, 0.01, 0.50))
        gap = hand - joint
        far = min(np.linalg.norm(gap), 0.565)
        way = unit(gap)
        along = (0.30**2 - 0.28**2 + far**2) / (2 * far)
        out = math.sqrt(max(0.30**2 - along**2, 0))
        pole = f.way((0.75 * x, 0.45, -0.75))
        elbow = joint + way * along + unit(pole - way * np.dot(pole, way)) * out
        hand = joint + way * far
        self.hand[x] = hand
        m = lambda a, b, t: a + (b - a) * t
        side = unit(np.cross(elbow - joint, hand - elbow))
        s.add(loft([(*joint, 0.062, 0.062, 0.062), (*m(joint, elbow, 0.5), 0.060, 0.062, 0.062), (*elbow, 0.048, 0.048, 0.048)], side=side), 0.0)
        s.add(loft([(*elbow, 0.050, 0.050, 0.050), (*m(elbow, hand, 0.3), 0.058, 0.060, 0.060), (*m(elbow, hand, 0.72), 0.043, 0.043, 0.043)], side=side), 0.0)
        s.add(ball(elbow, 0.066), 0.0)
        outer = elbow - unit(m(joint, hand, 0.5) - elbow) * 0.012
        s.add(turned(aim(outer, side), [(0, -0.075), (0.055, -0.082), (0.088, -0.066), (0.088, -0.056), (0.0, -0.050)]), 0.0)
        s.add(turned(aim(outer, -side), [(0, -0.075), (0.055, -0.082), (0.088, -0.066), (0.088, -0.056), (0.0, -0.050)]), 0.0)
        cuff = aim(hand, elbow - hand, side)
        s.add(turned(cuff, [(0, 0.03), (0.042, 0.03), (0.050, 0.075), (0.076, 0.155), (0.070, 0.160), (0.0, 0.10)]), 0.0)
        s.add(box(Frame(hand, cuff.turn), (0.046, 0.050, 0.046), 0.022), 0.01)
        # shoulder: three lames over a round cap, the top one with a raised guard
        up = unit(joint - m(elbow, f.at(vec(0, 0, 0.42)), 0.30))
        cap = aim(joint + f.way((0.012 * x, 0, 0.012)), up, f.way((0, 1, 0)))
        for size, low in ((0.108, -0.125), (0.120, -0.070), (0.132, -0.015)):
            shell = Sculpt().add(ball(cap.origin, (size * 1.12, size * 0.98, size), cap.turn)).keep(halfspace(cap.at((0, 0, low)), cap.way((0, 0, -1))))
            shell.low, shell.high = cap.origin - 0.16, cap.origin + 0.16
            s.add(shell, 0.0)
        s.add(turned(Frame(cap.at((0, 0, 0.0)), cap.turn), [(0.10, 0.05), (0.118, 0.052), (0.100, 0.082), (0.084, 0.088)]), 0.0)

    def _leg(self, x):
        horse, s = self.horse, self.limbs
        hip = self.seat.at(vec(0.12 * x, -0.02, 0.05))
        knee, ankle = horse.on(0.76, 1.20, 0.385 * x), horse.on(0.63, 0.80, 0.43 * x)
        self.ankle[x] = ankle
        m = lambda a, b, t: a + (b - a) * t
        s.add(loft([(*hip, 0.10, 0.10, 0.10), (*m(hip, knee, 0.5), 0.088, 0.095, 0.092), (*knee, 0.064, 0.066, 0.064)], bulge=lambda u, v, h: 0.010 * (h < 0.50) + saw(1 - h, 0.17, 0.009) * (h >= 0.50)), 0.01)
        s.add(loft([(*knee, 0.062, 0.062, 0.062), (*m(knee, ankle, 0.32), 0.060, 0.056, 0.078), (*m(knee, ankle, 0.75), 0.044, 0.044, 0.048), (*ankle, 0.043, 0.045, 0.045)], bulge=lambda u, v, h: 0.012 * np.clip(1 - np.abs(u) / 0.024, 0, 1) * (v > 0) + 0.008 * (h > 0.90)), 0.0)
        s.add(ball(knee + unit(knee - m(hip, ankle, 0.5)) * 0.012, (0.074, 0.078, 0.078)), 0.0)
        s.add(turned(aim(knee, vec(-x, 0, 0), (0, 0, 1)), [(0, -0.088), (0.06, -0.096), (0.098, -0.080), (0.098, -0.068), (0.0, -0.06)]), 0.0)
        toe = unit(vec(0.10 * x, -0.95, -0.12))
        heel = ankle + vec(0, 0.05, -0.055)
        s.add(loft([(*heel, 0.036, 0.045, 0.030), (*(ankle + toe * 0.05 + vec(0, 0, -0.045)), 0.045, 0.050, 0.035), (*(ankle + toe * 0.15 + vec(0, 0, -0.058)), 0.048, 0.032, 0.022), (*(ankle + toe * 0.27 + vec(0, 0, -0.064)), 0.010, 0.012, 0.010)], bulge=lambda u, v, h: saw(1 - h, 0.17, 0.007)), 0.0)


def chanfron(horse):
    """The plate over the horse's face: a keel down the nose, a rim, and a brow over each eye."""
    face = lambda p: (lambda q: (-q[:, 1], q[:, 2], q[:, 0]))(horse.face.into(p))

    def mask(p):
        f, z, x = face(p)
        # how far down the cheek it reaches: over the poll, then above the eye, then wide on the nose
        low = np.interp(f, [0.03, 0.09, 0.135, 0.235, 0.31, 0.40, 0.55], [0.105, 0.100, 0.034, 0.034, 0.092, 0.074, 0.035])
        return np.max([(-z - low) * 0.8, f - 0.545 + np.abs(x) * 1.2, 0.035 - f], axis=0)

    def keel(p):
        f, z, x = face(p)
        return 0.024 * np.clip(1 - np.abs(x) / 0.040, 0, 1)

    return plate(horse.brow, mask, 0.017, 0.010, 0.030, steps=keel)


def armour(horse):
    """Breast plate, rump plates, saddle and cloth, all grown from the skin of the horse."""
    s = Sculpt()
    on = horse.flat

    chest = polygon([(0.93, 1.60), (1.10, 1.95), (2.20, 1.95), (2.20, 0.90), (1.36, 0.96), (1.24, 1.10), (1.12, 1.20), (0.98, 1.24), (0.86, 1.30), (0.84, 1.50)])

    def front(p):
        f, z, x = on(p)
        return np.maximum(chest(f, z), (p - horse.throat[0]) @ horse.throat[1])

    def badge(p):
        f, z, x = on(p)
        lames = saw(-f + z * 0.5, 0.15, 0.014)
        star = 0.020 * np.clip(-flake(x, z - 1.235, 0.125, 0.0125) / 0.006, 0, 1)
        return np.where((f > 1.2) & (np.hypot(x, z - 1.235) < 0.15), star, lames)

    s.add(plate(horse.bare, front, 0.020, 0.022, 0.050, steps=badge), 0.0)

    rump = polygon([(0.22, 1.75), (0.24, 1.28), (0.14, 1.17), (0.04, 1.14), (-0.08, 1.16), (-0.18, 1.24), (-0.24, 1.34), (-0.40, 1.42), (-0.40, 1.75)])

    def back(p):
        f, z, x = on(p)
        dock = 0.075 - np.hypot(np.maximum(f + 0.17, 0) * 2.0 + 0, x)
        return np.maximum(rump(f, z), np.where(f < 0, dock, -1))

    s.add(plate(horse.bare, back, 0.018, 0.022, 0.050, steps=lambda p: saw(on(p)[0] + 0.02, 0.115, 0.016)), 0.0)

    def blanket(p):
        f, z, x = on(p)
        return np.max([np.abs(f - 0.56) - 0.31, 1.13 + 0.035 * tri(f / 0.124) - z], axis=0)

    s.add(plate(horse.trunk, blanket, 0.014, 0.010, 0.030), 0.0)

    def bow(centre, high, wide, lean):
        def region(p):
            f, z, x = on(p)
            g = f - centre - (z - 1.55) * lean
            return np.max([np.abs(g) - 0.020, 1.36 - z, np.hypot(x / wide, (z - 1.45) / high) * wide - wide], axis=0)

        return Field(region, horse.on(centre, 1.55) - 0.45, horse.on(centre, 1.55) + 0.45)

    s.add(bow(0.80, 0.265, 0.245, 0.35), 0.0)
    s.add(bow(0.35, 0.285, 0.27, -0.30), 0.0)
    s.add(loft([(0, -0.36, 1.555 - HIP, 0.20, 0.07, 0.07), (0, -0.56, 1.52 - HIP, 0.17, 0.05, 0.07), (0, -0.78, 1.56 - HIP, 0.13, 0.07, 0.07)], horse.body), 0.0)
    return s


def mane(horse, rng):
    """Frozen locks from the crest of the neck, thrown back by the leap."""
    parts = []
    crest = spline(horse.crest, 27)
    for i, c in enumerate(crest[4:]):
        t = i / 22
        for layer in range(2):
            x = (1 if (i + layer) % 3 else -1) * rng.uniform(0.02, 0.07)
            size = (0.22 + 0.16 * math.sin(math.pi * min(t * 0.9 + 0.12, 1))) * rng.uniform(0.8, 1.15) * (1 if layer else 0.8)
            lift = 0.05 + 0.06 * t + 0.03 * layer
            wave = rng.uniform(-0.03, 0.03)
            path = [
                c + vec(x * 0.3, -0.03, -0.01), c + vec(x * 1.0, size * 0.28, lift), c + vec(x * 1.7 + wave, size * 0.62, lift * 0.9 - size * 0.10),
                c + vec(x * 2.1 - wave, size * 0.92, lift * 0.35 - size * 0.42), c + vec(x * 2.0 + wave, size * 1.28, lift * 0.4 - size * 0.58),
            ]
            parts.append(lock(path, rng.uniform(0.045, 0.062), 0.030, up=(0.9 if x > 0 else -0.9, 0.2, 0.55), rows=8))
    return parts


def tail(horse, rng):
    """Long locks that rise from the dock and fall to the plinth, so they also carry the statue."""
    parts, root = [], horse.on(-0.20, 1.44)
    for i in range(20):
        a = (i / 19 - 0.5) * 2
        ring = 1 - 0.35 * (i % 3)
        swing = 0.10 * math.sin(i * 0.9)
        size = rng.uniform(0.9, 1.08)
        out = 0.34 + 0.14 * ring + rng.uniform(-0.03, 0.03)
        end = 0.10 + 0.28 * abs(a) + 0.12 * (i % 3) + rng.uniform(0, 0.08)
        z = root[2]
        path = [
            root + vec(0.03 * a, -0.03, 0), root + vec(0.07 * a, 0.15 * ring + 0.05, 0.10 * ring), root + vec(0.13 * a, out * 0.95, -0.12),
            vec(root[0] + 0.21 * a, root[1] + out * 1.05 * size, z * 0.52), vec(root[0] + 0.24 * a + 0.4 * swing, root[1] + out * 0.80, z * 0.30),
            vec(root[0] + 0.31 * a + 0.8 * swing, root[1] + out * 0.92 + 0.06 * math.cos(i * 1.7), end * 0.75 - 0.03),
        ]
        parts.append(lock(path, rng.uniform(0.060, 0.085), 0.045, up=(a * 0.9, 0.8, 0.25), rows=12, grow=0.45))
    return parts


def cloak(knight):
    """The mantle: hung from the shoulders, thrown back over the rump in deep sharp folds."""
    f = knight.seat
    line = np.array([f.at(p) for p in ((0, 0.085, 0.575), (0, 0.175, 0.47), (0, 0.32, 0.26), (0, 0.60, 0.10), (0, 0.92, 0.05), (0, 1.22, -0.13))])
    x_way = f.way((1, 0, 0))

    def surface(u, v):
        path = spline(line, 200)
        at = path[np.minimum((u * 199).astype(int), 199)]
        ahead = path[np.minimum((u * 199).astype(int) + 1, 199)] - path[np.maximum((u * 199).astype(int) - 1, 0)]
        ahead /= np.linalg.norm(ahead, axis=1, keepdims=True)
        normal = np.cross(np.broadcast_to(x_way, ahead.shape), ahead)
        s = v * 2 - 1
        wide = 0.21 + 0.36 * u**0.8
        droop = -(0.10 + 0.10 * u) * s**2 * (1.4 - u)
        wave = tri(v * 5.5 + 0.18 * np.sin(u * 4 + 1) + 0.25)
        fold = (0.012 + 0.075 * u) * np.sign(wave) * np.abs(wave) ** 0.8
        ripple = 0.05 * u**2 * np.sin(u * 9 + s * 2)
        hem = 0.10 * u**6 * np.abs(tri(v * 5.5 + 0.25))
        return at + x_way * (s * wide)[:, None] - normal * (droop + fold + ripple)[:, None] * -1 + ahead * hem[:, None]

    return cloth(surface, 19, 47, 0.018)


def plinth(rng):
    """A round moulded drum: twelve sunk panels with snowflakes between ribs, and a ring cut in its top."""
    r, h = 1.5, DRUM
    inner = r - 0.13
    parts = [lathe([(r, 0), (r, 0.06), (r - 0.022, 0.085), (r - 0.05, 0.09), (r - 0.075, 0.115), (inner, 0.125), (inner, h - 0.115), (r - 0.075, h - 0.105), (r - 0.04, h - 0.075), (r - 0.015, h - 0.07), (r - 0.015, h - 0.022), (r - 0.04, h), (r - 0.13, h), (r - 0.145, h - 0.014), (r - 0.185, h - 0.014), (r - 0.20, h), (0.6, h)], 60)]
    for i in range(12):
        a = 2 * math.pi * i / 12
        out, side = vec(math.cos(a), math.sin(a), 0), vec(-math.sin(a), math.cos(a), 0)
        rows = [(0.115, 0.066, 0.060), (0.150, 0.046, 0.045), (h - 0.150, 0.046, 0.045), (h - 0.105, 0.066, 0.068)]
        verts = []
        for z, w, d in rows:
            at = out * (inner - 0.01) + vec(0, 0, z)
            verts += [at - side * w, at - side * w * 0.55 + out * d, at + side * w * 0.55 + out * d, at + side * w]
        parts.append((np.array(verts), [(k * 4 + n, k * 4 + n + 1, k * 4 + n + 5, k * 4 + n + 4) for k in range(3) for n in range(3)]))
        a += math.pi / 12
        out = vec(math.cos(a), math.sin(a), 0)
        face = aim(out * (inner - 0.004) + vec(0, 0, h / 2), out, (-math.sin(a), math.cos(a), 0))
        for k in range(6):
            b = math.radians(60 * k + 30)
            d = vec(math.cos(b), math.sin(b), 0)
            e = vec(-d[1], d[0], 0)
            parts.append(_bar(face.at(d * 0.006), face.at(d * 0.100), out, 0.0125))
            for sign in (1, -1):
                parts.append(_bar(face.at(d * 0.052), face.at(d * 0.080 + e * sign * 0.036), out, 0.009))
    return parts


def mound(rng):
    """The broken ice the hooves stand on: slabs pushed up from the drum, in flat facets."""
    sides, top = 15, PLINTH
    rings = [(1.13, DRUM - 0.01, 0.13), (0.86, DRUM + 0.075, 0.12), (0.62, top - 0.03, 0.07), (0.30, top + 0.004, 0.03)]
    verts, faces = [], []
    for k, (r, z, rough) in enumerate(rings):
        for i in range(sides):
            a = 2 * math.pi * (i + 0.5 * (k % 2)) / sides
            far = r + rng.uniform(-rough, rough)
            verts.append((far * math.cos(a), 0.05 + far * math.sin(a), z + (rng.uniform(-0.035, 0.05) if k in (1, 2) else 0)))
    for k in range(3):
        for i in range(sides):
            j, shift = (i + 1) % sides, k % 2
            a, b, c, d = k * sides + i, k * sides + j, (k + 1) * sides + i, (k + 1) * sides + j
            faces += [(a, b, d), (a, d, c)] if shift else [(a, b, c), (b, d, c)]
    faces.append(tuple(3 * sides + i for i in range(sides)))
    return np.array(verts), faces


def _bar(a, b, out, width, high=0.018):
    """A roof-shaped bar on a surface, from a to b."""
    along = unit(b - a)
    side = np.cross(out, along)
    verts = [a - side * width, a + side * width, a + out * high, b - side * width * 0.6, b + side * width * 0.6, b + out * high * 0.8, b + along * width]
    return np.array(verts), [(0, 2, 5, 3), (1, 4, 5, 2), (3, 5, 6), (5, 4, 6)]


def eruption(rng, horse):
    """The ice that bursts up round the hind hooves and holds the tail: a few great crystals, then smaller ones at their feet."""
    parts = []
    centre = np.mean([h for h in horse.hooves if h[2] < 0.2], axis=0)

    def burst(count, near, far, tall, stout, spread):
        for i in range(count):
            a = 2 * math.pi * (i + rng.uniform(-0.35, 0.35)) / count
            r = rng.uniform(near, far)
            behind = 0.5 + 0.5 * math.sin(a)  # taller under the tail, low in front of the hooves
            lean = unit(vec(math.cos(a) * spread, math.sin(a) * spread, 1.0))
            long = tall * rng.uniform(0.65, 1.15) * (0.45 + 0.75 * behind)
            at = vec(centre[0] + r * math.cos(a), centre[1] + 0.10 + r * math.sin(a) * 1.05, -0.05)
            parts.append(shard(at, lean * long, long * stout * rng.uniform(0.85, 1.2), 6, rng.uniform(0.28, 0.5), rng.uniform(0, 6), rng.uniform(0.7, 1.0)))

    burst(9, 0.36, 0.50, 0.62, 0.13, 0.62)
    burst(15, 0.24, 0.56, 0.36, 0.15, 0.85)
    burst(24, 0.18, 0.70, 0.19, 0.19, 1.0)
    burst(11, 0.30, 0.52, 0.20, 0.62, 1.5)
    return parts


def tack(horse, knight, plates):
    """Bit, reins, breast strap rings and stirrups."""
    s = Sculpt()
    f = horse.face
    for x in (1, -1):
        bit = f.at((0.062 * x, -0.475, -0.125))
        s.add(_ring(aim(bit, f.way((1, 0, 0.0)), f.way((0, 1, 0))), 0.034, 0.0085), 0.0)
        hold = knight.hand[1] + vec(0.02 * x - 0.02, -0.03, 0.02)
        side = horse.on(1.12, 1.60, 0.205 * x)
        path = spline([bit, bit * 0.55 + side * 0.45 + vec(0.06 * x, 0, -0.10), side, hold], 22)
        path[1:-3] = drape(path[1:-3], Sculpt().add(horse.bare, 0).add(plates, 0), 0.012)
        path[1:-1] = path[1:-1] * 0.4 + (path[:-2] + path[2:]) * 0.3
        s.add(loft([(*p, 0.0085, 0.015, 0.015) for p in path], samples=40, n=2.6), 0.0)
        s.add(loft([(*f.at((0.060 * x, -0.45, -0.10)), 0.007, 0.013, 0.013), (*f.at((0.098 * x, -0.24, -0.13)), 0.007, 0.013, 0.013), (*f.at((0.090 * x, -0.04, -0.06)), 0.007, 0.013, 0.013)], samples=16), 0.0)
        ankle = knight.ankle[x]
        sole = ankle + vec(0.012 * x, -0.085, -0.085)
        s.add(box(Frame(sole, spin((1, 0, 0), 7)), (0.062, 0.034, 0.009), 0.004), 0.0)
        for e in (1, -1):
            s.add(limb(sole + vec(0.058 * e, 0, 0), sole + vec(0.012 * e, 0.03, 0.17), 0.0095), 0.0)
        s.add(limb(sole + vec(0, 0.03, 0.17), horse.on(0.66, 1.30, 0.335 * x), 0.012), 0.0)
    return s


def _ring(frame, radius, thick):
    """A torus round a frame's Z."""
    reach = np.full(3, radius + thick)

    def fn(p):
        q = frame.into(p)
        return np.hypot(np.hypot(q[:, 0], q[:, 1]) - radius, q[:, 2]) - thick

    return Field(fn, frame.origin - reach, frame.origin + reach)


def lance(knight, pose):
    """A tournament lance: turned grip, bell guard and long tapered shaft. The head is returned on its own."""
    hand = knight.hand[-1]
    way = sag(pose["lance"][1], pose["lance"][2], pose["lance"][0])
    f = aim(hand, way)
    shaft = [(0, -0.80), (0.030, -0.78), (0.036, -0.72), (0.028, -0.66), (0.040, -0.20), (0.046, -0.14), (0.024, -0.10), (0.022, 0.085), (0.045, 0.10), (0.125, 0.115), (0.130, 0.128), (0.085, 0.17), (0.058, 0.24), (0.050, 0.30), (0.054, 0.33), (0.046, 0.36), (0.030, 1.70), (0.044, 1.72), (0.044, 1.75), (0.026, 1.78), (0, 1.80)]
    tip = [(0, 1.77), (0.022, 1.79), (0.060, 1.88), (0.020, 2.12), (0, 2.22)]
    return lathe(shaft, 12, f), lathe(tip, 6, f)


def shield(knight):
    """A heater shield on the rein arm with a raised snowflake."""
    f = knight.seat
    hand = knight.hand[1]
    out = f.way(unit((0.93, -0.30, 0.10)))
    face = aim(hand + out * 0.10 + f.way((0, 0.10, 0.02)), out, f.way((0.2, 1, 0)))
    if np.dot(face.way((0, 1, 0)), (0, 0, 1)) < 0:
        face = Frame(face.origin, face.turn @ np.diag([-1, -1, 1]))
    outline = [(-0.19, 0.25), (0.0, 0.275), (0.19, 0.25), (0.195, 0.05), (0.15, -0.12), (0.08, -0.24), (0.0, -0.32), (-0.08, -0.24), (-0.15, -0.12), (-0.195, 0.05)]
    shape = polygon(outline)

    def fn(p):
        q = face.into(p)
        r = shape(q[:, 0], q[:, 1])
        bend = 0.05 - 1.6 * q[:, 0] ** 2 - 0.35 * q[:, 1] ** 2
        rim = 0.012 * (r > -0.022)
        star = 0.014 * np.clip(-flake(q[:, 0], q[:, 1] - 0.02, 0.145, 0.0125) / 0.005, 0, 1)
        return np.maximum(np.abs(q[:, 2] - bend - (rim + star) / 2) - 0.012 - (rim + star) / 2, r)

    reach3 = np.full(3, 0.36)
    return Field(fn, face.origin - reach3, face.origin + reach3)


def build(which, fine=True):
    pose = POSES[which]
    rng = random.Random(41 if which == "a" else 67)
    horse = Horse(pose)
    knight = Knight(pose, horse)
    plates = armour(horse)
    v = 0.010 if fine else 0.02
    out = [
        carve("horse", horse.whole, v, 8600, "Marble", hidden=[plates, chanfron(horse), knight.all], depth=0.012),
        carve("plates", plates, v * 0.62, 7400, "Ice", hidden=[horse.whole], depth=0.010),
        carve("mask", chanfron(horse), v * 0.5, 1300, "Ice"),
        carve("rider", Sculpt().add(knight.body, 0).add(knight.limbs, 0), v * 0.6, 6800, "Ice", hidden=[plates, horse.whole], depth=0.012),
        carve("helm", knight.helm, v * 0.36, 2100, "Ice"),
        carve("shield", shield(knight), v * 0.45, 1300, "Ice"),
        carve("tack", tack(horse, knight, plates), v * 0.55, 1200, "Ice", hidden=[plates, horse.whole], depth=0.012),
    ]
    hair = mane(horse, rng) + tail(horse, rng)
    h = knight.head
    for i in range(11):  # plume
        t = i / 10
        root = h.at((0, 0.10 - 0.16 * t, 0.245 + 0.055 * math.sin(math.pi * (0.2 + 0.6 * t))))
        x = 0.03 * math.sin(i * 2.4)
        long = 0.26 + 0.12 * t
        hair.append(lock([root, root + h.way((x * 0.4, 0.05, 0.10)), root + h.way((x, long * 0.55, 0.12)), root + h.way((x * 1.6, long * 0.95, 0.0)), root + h.way((x * 1.2, long * 1.25, -0.09 - 0.05 * (i % 2)))], 0.030, 0.026, up=(0, 0.3, 1), rows=9))
    out.append(bundle("hair", hair, "Marble", 47))
    out.append(bundle("cloak", [cloak(knight)], "Marble", 50))
    shaft, tip = lance(knight, pose)
    horn = shard(horse.face.at((0, -0.10, 0.015)), horse.face.way((0, -0.10, 0.19)), 0.030, 6, 0.93)
    out.append(bundle("shaft", [shaft, horn], "Ice", 30))
    out.append(bundle("tip", [tip], "Rune", 10))
    ice = bundle("eruption", eruption(rng, horse), "Ice", 10)
    place(out + [ice], SCALE, (0, 0.10, PLINTH))
    out += [ice, bundle("mound", [mound(rng)], "Ice", 5), bundle("plinth", plinth(rng), "Marble", 30)]
    return out


def main():
    words = sys.argv[sys.argv.index("--") + 1 :] if "--" in sys.argv else []
    for which in [w for w in words if w in POSES] or list(POSES):
        icelib.reset()
        made = build(which, "rough" not in words)
        icelib.report(made)
        if "look" in words:
            to = os.path.expanduser("/home/declan/.cache/ice-throne-demo/statues/knight-" + which)
            sheet(to + "-clay.png", made, size=560, samples=12)
            sheet(to + "-black.png", made, size=300, black=True)
            close = (0, -0.75, 3.15) if which == "a" else (0, -0.6, 3.0)
            sheet(to + "-close.png", made, yaws=(35, 90, 270), size=760, samples=12, zoom=2.1, look=close)
            sheet(to + "-face.png", made, yaws=(20, 60, 270), size=700, samples=12, zoom=5.0, look=(0, -1.35, 3.75))
        if "ice" in words:
            icelib.preview("/home/declan/.cache/ice-throne-demo/statues/knight-" + which, ((0.55, -1, 0.12), (-0.9, -0.55, -0.02)), made, 900, 40, 72)
        finish("statue-knight-" + which, made, 45000)


main()
