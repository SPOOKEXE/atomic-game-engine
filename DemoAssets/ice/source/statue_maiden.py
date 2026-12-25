"""The draped ice maidens at the foot of the gallery stairs: statue-maiden-a (lamp held to the breast) and -b (lamp held out).

blender.sh statue_maiden.py -- [a|b] [look] [rough]
A woman of 1.72 m, seven and a half heads, in a pleated gown, mantle and veil; scaled up onto a six-sided base. Front at -Y.
"""
import math
import os
import random
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import icelib
from statue_lib import Field, Frame, Sculpt, ball, bundle, carve, finish, halfspace, lathe, loft, place, settle, sheet, shard, spin, unit, vec

SCALE = 1.36
BASE = 0.44
POSES = {
    # hands are (left, back, up); the lamp hangs over the first hand
    "a": dict(bow=30, turn=0, tilt=0, hands={-1: (-0.055, -0.27, 1.06), 1: (0.055, -0.27, 1.06)}, lamp=(0, -0.30, 1.13), knee=1),
    "b": dict(bow=24, turn=-18, tilt=6, hands={-1: (-0.27, -0.33, 1.20), 1: (0.09, -0.19, 0.93)}, lamp=(-0.28, -0.36, 1.27), knee=-1),
}


def pleat(angle, count, phase=0.0):
    """Round pipes with narrow valleys between them, 0 to 1. The valley floor is as wide as the grid can hold: a true cusp tears the mesh."""
    return (np.sqrt(np.sin(angle * count / 2 + phase) ** 2 + 0.07) - 0.2646) / 0.7698


def gown(pose):
    """Bodice and skirt. The free knee presses through and the folds fall away from it."""
    k = pose["knee"]

    def folds(u, v, s):
        a = np.arctan2(u, -v)
        deep = np.clip((s - 0.06) / 0.94, 0, 1) ** 0.8
        knee = np.exp(-(((a - 0.45 * k) / 0.42) ** 2)) * np.clip(1.25 - s * 1.1, 0, 1)
        sway = 0.7 * np.sin(s * 2.6 + a * 2)
        main = pleat(a, 21, sway) * (0.65 + 0.35 * np.sin(a * 3 + 1.0))
        fine = pleat(a, 43, sway * 1.7 + 0.6) * 0.26
        return (0.006 + 0.046 * deep) * (main + fine - 0.4) * (1 - 0.88 * knee)

    s = Sculpt()
    s.add(
        loft(
            [(0, 0, 1.06, 0.128, 0.095, 0.10), (0, 0.005, 0.95, 0.165, 0.125, 0.115), (0, 0.01, 0.78, 0.178, 0.135, 0.125), (0, 0.01, 0.45, 0.190, 0.165, 0.150), (0, 0.02, 0.15, 0.235, 0.215, 0.195), (0, 0.03, -0.02, 0.285, 0.265, 0.235)],
            side=(-1, 0, 0), samples=110, caps=(0.04, 0.02), bulge=folds,
        )
    )
    hip, knee, foot = vec(0.085 * k, -0.02, 0.90), vec(0.105 * k, -0.155, 0.52), vec(0.10 * k, -0.10, 0.06)
    s.add(loft([(*hip, 0.075, 0.08, 0.08), (*knee, 0.066, 0.066, 0.066), (*foot, 0.05, 0.06, 0.06)], samples=16), 0.07)
    s.add(loft([(*foot, 0.036, 0.034, 0.03), (*(foot + vec(0.02 * k, -0.15, -0.03)), 0.030, 0.022, 0.022), (*(foot + vec(0.03 * k, -0.225, -0.038)), 0.012, 0.012, 0.012)]), 0.012)

    def gathers(u, v, s):
        a = np.arctan2(u, -v)
        return 0.0075 * (pleat(a, 34, 0.8 * np.sin(s * 3)) - 0.5) * np.clip(1.0 - s * 1.7, 0, 1)

    s.add(
        loft(
            [(0, 0, 1.05, 0.125, 0.092, 0.095), (0, 0.0, 1.14, 0.128, 0.095, 0.105), (0, -0.005, 1.25, 0.150, 0.108, 0.122), (0, 0.005, 1.36, 0.158, 0.092, 0.092), (0, 0.015, 1.43, 0.095, 0.062, 0.060)],
            samples=30, n=2.2, caps=(0.03, 0.03), bulge=gathers,
        ),
        0.012,
    )
    for x in (1, -1):
        s.add(ball(vec(0.068 * x, -0.085, 1.255), (0.060, 0.052, 0.060)), 0.035)
    girdle = lambda u, v, s: 0.006 * (np.abs(s - 0.5) < 0.18)
    s.keep(halfspace(vec(0, 0, 0.004), (0, 0, -1)))
    s.add(loft([(0, 0, 1.035, 0.134, 0.102, 0.106), (0, 0, 1.085, 0.132, 0.100, 0.104)], caps=(0.004, 0.004), bulge=girdle, samples=6), 0.0)
    return s


def head(pose):
    """The bowed head: skull, face with closed lids, and the neck."""
    turn = spin((0, 0, 1), pose["turn"]) @ spin((0, 1, 0), pose["tilt"]) @ spin((1, 0, 0), pose["bow"])
    base = vec(0, 0.005, 1.475)
    h = Frame(base + turn @ vec(0, -0.012, 0.115), turn)
    s = Sculpt()
    s.add(ball(h.at((0, 0.012, 0.035)), (0.072, 0.092, 0.086), turn))
    s.add(loft([(0, -0.030, 0.045, 0.062, 0.05, 0.052), (0, -0.036, -0.005, 0.058, 0.05, 0.050), (0, -0.040, -0.055, 0.044, 0.05, 0.042), (0, -0.050, -0.090, 0.021, 0.024, 0.024)], h, side=(1, 0, 0)), 0.03)
    s.add(loft([(0, -0.079, 0.022, 0.0075, 0.012, 0.010), (0, -0.090, -0.004, 0.0080, 0.014, 0.012), (0, -0.0965, -0.019, 0.0120, 0.0115, 0.0115)], h, n=1.6), 0.010)
    s.add(ball(h.at((0, -0.084, -0.0505)), (0.0205, 0.012, 0.0060), turn), 0.005)
    s.add(ball(h.at((0, -0.083, -0.0610)), (0.0165, 0.012, 0.0068), turn), 0.004)
    for x in (1, -1):
        s.cut(ball(h.at((0.030 * x, -0.094, 0.008)), (0.019, 0.013, 0.011), turn), 0.014)
        s.add(ball(h.at((0.030 * x, -0.066, 0.006)), (0.0165, 0.0155, 0.0130), turn), 0.004)
        s.cut(loft([(*h.at((0.015 * x, -0.0845, 0.000)), 0.0016, 0.0016, 0.0016), (*h.at((0.031 * x, -0.0835, -0.005)), 0.0020, 0.0020, 0.0020), (*h.at((0.047 * x, -0.073, 0.000)), 0.0016, 0.0016, 0.0016)]), 0.002)
    s.add(loft([(0, 0.02, 1.40, 0.052, 0.052, 0.052), (*(base + vec(0, 0.0, 0.0)), 0.046, 0.048, 0.048), (*h.at((0, 0.01, -0.03)), 0.048, 0.05, 0.05)]), 0.015)
    return s, h


def hair(h):
    """Hair parted in the middle and drawn back in waves under the veil."""
    lines = lambda q: 0.0034 * (np.abs(np.sin(np.arctan2(q[:, 2] + 0.03, np.abs(q[:, 0]) + 0.012) * 13 + 22 * q[:, 1])) ** 0.7 - 0.5)
    cap = ball(h.at((0, 0.010, 0.036)), (0.0775, 0.099, 0.0905), h.turn)

    def fn(p):
        q = h.into(p)
        part = 0.009 * np.clip(1 - np.abs(q[:, 0]) / 0.008, 0, 1) * (q[:, 2] > 0)
        # the bare face: a pointed oval, highest at the parting
        x, z = np.abs(q[:, 0]), q[:, 2]
        oval = np.sqrt((x / 0.0585) ** 2 + (np.where(z > 0, z / 0.082, z / 0.16)) ** 2) + 0.10 * x / 0.0585 - 1.0
        bare = np.maximum(oval * 0.055, q[:, 1] + 0.004)
        return np.maximum(cap(p) - lines(q) + part, -bare)

    return Sculpt().add(Field(fn, cap.low - 0.01, cap.high + 0.01))


def veil(h, pose, joints):
    """The mantle over the head and shoulders, open in front, falling in pipes to the calf behind."""
    low = [(0, 0.030, 0.30, 0.300, 0.30, 0.10), (0, 0.030, 0.70, 0.268, 0.235, 0.10), (0, 0.030, 1.05, 0.242, 0.165, 0.10), (0, 0.022, 1.27, 0.226, 0.128, 0.105), (0, 0.022, 1.385, 0.170, 0.105, 0.085), (0, 0.025, 1.45, 0.105, 0.09, 0.08)]

    def folds(u, v, s):
        a = np.arctan2(u, v)
        deep = np.clip(1.02 - s, 0, 1) ** 0.7
        return 0.040 * deep * (pleat(a, 25, 0.6 * np.sin(s * 5 + a)) * (0.7 + 0.3 * np.sin(4 * a)) - 0.45)

    body = loft(low, samples=100, caps=(0.03, 0.03), n=2.1, bulge=folds)
    top = [h.at(p) for p in ((0, 0.022, 0.030), (0, 0.036, -0.02), (0, 0.055, -0.08))] + [vec(0, 0.045, 1.42)]
    # the first ring stays inside the skull ball, or its rim shows as a torn lip
    size = [(0.080, 0.060, 0.070), (0.098, 0.080, 0.112), (0.094, 0.075, 0.09), (0.12, 0.085, 0.07)]
    lines = lambda u, v, s: 0.007 * (pleat(np.arctan2(u, v), 20, 1.2 * s) - 0.5) * np.clip((s - 0.12) / 0.5, 0, 1)
    hood = loft([(*p, *w) for p, w in zip(top, size)], samples=80, caps=(0.07, 0.03), bulge=lines)
    s = Sculpt().add(body).add(hood, 0.05).add(ball(h.at((0, -0.004, 0.036)), (0.0965, 0.114, 0.102), h.turn), 0.09).add(ball(h.at((0, 0.055, -0.035)), (0.094, 0.090, 0.120), h.turn), 0.07)
    for joint, elbow in joints:
        lean = lambda t: joint + (elbow - joint) * t
        s.add(loft([(*lean(-0.02), 0.064, 0.064, 0.064), (*lean(0.35), 0.069, 0.070, 0.070), (*lean(0.75), 0.074, 0.078, 0.078)], caps=(None, 0.02), bulge=lambda u, v, t: 0.007 * pleat(np.arctan2(u, v), 9, 2.5 * t) * t), 0.05)
    edge = halfspace(h.at((0, -0.092, 0.09)), h.way((0, -1, 0.05)))
    # the front of the hood is cut straight above the chin and let go below it, so the shoulders stay whole
    s.keep(Field(lambda p: edge(p) + 2.0 * np.minimum(h.into(p)[:, 2] + 0.03, 0), np.full(3, -1e9), np.full(3, 1e9)), 0.003)
    # the face opening and the parting in front
    s.cut(ball(h.at((0, -0.100, -0.045)), (0.083, 0.135, 0.150), h.turn), 0.003)

    def parting(p):
        z = p[:, 2]
        half = 0.055 + 0.16 * np.clip((1.36 - z) / 0.5, 0, 1) ** 0.8 + 0.022 * np.clip(1.25 - z, 0, 1) * np.abs((z * 7) % 2 - 1)
        return np.maximum(np.abs(p[:, 0]) - half, p[:, 1] - 0.02)

    s.cut(Field(parting, (-0.4, -0.6, 0.0), (0.4, 0.03, 1.40)), 0.006)
    # a hem that rises in points
    s.keep(Field(lambda p: 0.33 + 0.10 * np.clip(np.abs(p[:, 0]) / 0.3, 0, 1) ** 2 + 0.03 * pleat(np.arctan2(p[:, 0], p[:, 1]), 25) - p[:, 2], np.full(3, -1e9), np.full(3, 1e9)))
    return s


def arms(pose):
    """Upper arms in the mantle, wide hanging sleeves and hands."""
    s, hands, joints = Sculpt(), Sculpt(), []
    lamp = vec(*pose["lamp"])
    for x, hand in pose["hands"].items():
        hand = vec(*hand)
        joint = vec(0.138 * x, 0.02, 1.355)
        gap = hand - joint
        far = min(np.linalg.norm(gap), 0.50)
        way = unit(gap)
        along = (0.285**2 - 0.235**2 + far**2) / (2 * far)
        out = math.sqrt(max(0.285**2 - along**2, 0))
        pole = vec(0.55 * x, 0.35, -0.9)
        elbow = joint + way * along + unit(pole - way * np.dot(pole, way)) * out
        fore = hand - elbow
        joints.append((joint, elbow))
        s.add(loft([(*joint, 0.054, 0.056, 0.056), (*(joint * 0.4 + elbow * 0.6), 0.050, 0.052, 0.052), (*elbow, 0.046, 0.050, 0.050)]), 0.02)
        side = unit(np.cross((0, 0, 1), fore))

        def drape(u, v, t):
            return 0.010 * np.clip(-v / 0.12, 0, 1) * (pleat(v * 26 + u * 20 + t * 5, 2.2) - 0.4)

        s.add(loft([(*elbow, 0.048, 0.050, 0.055), (*(elbow + fore * 0.35), 0.046, 0.046, 0.135), (*(elbow + fore * 0.72), 0.046, 0.044, 0.235), (*(elbow + fore * 0.86), 0.047, 0.044, 0.275)], side=side, samples=20, caps=(None, 0.012), bulge=drape), 0.012)
        hands.add(loft([(*(elbow + fore * 0.80), 0.024, 0.024, 0.024), (*(hand - unit(fore) * 0.03), 0.021, 0.019, 0.019)]), 0.0)
        # palm under the lamp, fingers curling up round its foot
        toward = unit(lamp - hand)
        palm = unit(fore)
        across = unit(np.cross(palm, toward))
        hands.add(loft([(*(hand - palm * 0.03), 0.024, 0.014, 0.014), (*(hand + palm * 0.035), 0.036, 0.013, 0.013)], side=across, n=2.6), 0.012)
        for i in range(4):
            root = hand + palm * 0.035 + across * (i - 1.5) * 0.0185
            long = (0.066, 0.074, 0.070, 0.056)[i]
            a = root + unit(palm * 0.9 + toward * 0.35) * long * 0.5
            b = a + unit(palm * 0.35 + toward * 0.9) * long * 0.55
            hands.add(loft([(*root, 0.0092, 0.0092, 0.0092), (*a, 0.0086, 0.0086, 0.0086), (*b, 0.006, 0.006, 0.006)], samples=8), 0.004)
        thumb = hand + across * -0.030 * x
        hands.add(loft([(*thumb, 0.0105, 0.0105, 0.0105), (*(thumb + unit(palm * 0.5 + toward * 0.6 - across * 0.3 * x) * 0.035), 0.0095, 0.0095, 0.0095), (*(thumb + unit(palm * 0.4 + toward * 0.9) * 0.062), 0.006, 0.006, 0.006)], samples=8), 0.006)
    return s, hands, joints


def lamp(at):
    """A crystal lamp: a glowing six-sided heart in a cage of clear shards, on a small foot."""
    f = Frame(at)
    heart = lathe([(0, 0.012), (0.026, 0.055), (0.026, 0.095), (0, 0.165)], 6, f)
    foot = lathe([(0, -0.035), (0.040, -0.030), (0.046, -0.020), (0.022, -0.008), (0.022, 0.004), (0.046, 0.016), (0.046, 0.024), (0, 0.030)], 12, f)
    cage = []
    for i in range(6):
        a = math.radians(60 * i + 30)
        cage.append(shard(f.at((0.036 * math.cos(a), 0.036 * math.sin(a), 0.018)), vec(math.cos(a) * 0.050, math.sin(a) * 0.050, 0.135 + 0.03 * (i % 2)), 0.014, 5, 0.5, i))
    crown = lathe([(0, 0.150), (0.013, 0.170), (0.009, 0.21), (0, 0.255)], 6, f)
    return heart, foot, cage + [crown]


def base(rng):
    """Six-sided moulded step with a drift of ice round the hem."""
    r, h = 0.62, BASE
    parts = [lathe([(r, 0), (r, 0.06), (r - 0.025, 0.085), (r - 0.05, 0.09), (r - 0.075, 0.12), (r - 0.075, h - 0.12), (r - 0.05, h - 0.095), (r - 0.02, h - 0.085), (r - 0.02, h - 0.03), (r - 0.045, h), (0, h)], 6, start=math.radians(30))]
    flat = (r - 0.075) * math.cos(math.radians(30))
    for i in range(6):
        a = math.radians(60 * i)
        out, side, up = vec(math.cos(a), math.sin(a), 0), vec(-math.sin(a), math.cos(a), 0), vec(0, 0, 1)
        c = out * flat + up * (h / 2)
        for k in range(6):
            b = math.radians(60 * k)
            d = up * math.cos(b) + side * math.sin(b)
            e = np.cross(out, d)
            parts.append((np.array([c + d * 0.008, c + d * 0.045 + e * 0.017, c + d * 0.088, c + d * 0.045 - e * 0.017, c + d * 0.043 + out * 0.016]), [(0, 1, 4), (1, 2, 4), (2, 3, 4), (3, 0, 4)]))
    ice = []
    for i in range(26):
        a = rng.uniform(0, 2 * math.pi)
        r0 = rng.uniform(0.38, 0.45)
        long = rng.uniform(0.07, 0.22) * (0.8 if -2.4 < a - 2 * math.pi < -0.7 else 1.0)
        ice.append(shard(vec(r0 * math.cos(a), 0.02 + r0 * math.sin(a), h - 0.03), unit(vec(math.cos(a) * 0.3, math.sin(a) * 0.3, 1)) * long, long * 0.2, 6, 0.45, rng.uniform(0, 6)))
    return parts, ice


def build(which, fine):
    pose = POSES[which]
    rng = random.Random(5 if which == "a" else 9)
    v = 0.0058 if fine else 0.010
    dress = gown(pose)
    face, h = head(pose)
    sleeves, hands, joints = arms(pose)
    mantle = veil(h, pose, joints)
    locks = hair(h)
    robe = Sculpt().add(dress, 0).add(sleeves, 0.008)
    out = [
        carve("robe", robe, v, 15500, "Marble", hidden=[mantle], depth=0.012),
        carve("veil", mantle, v, 14500, "Ice", hidden=[robe, face], depth=0.012),
        carve("face", face, v * 0.4, 3200, "Marble", hidden=[mantle, dress, locks], depth=0.006),
        carve("hair", locks, v * 0.4, 2600, "Marble", hidden=[mantle, face], depth=0.006),
        carve("hands", hands, v * 0.42, 2600, "Marble", hidden=[sleeves], depth=0.004),
    ]
    heart, foot, cage = lamp(vec(*pose["lamp"]))
    out += [bundle("heart", [heart], "Rune", 10), bundle("foot", [foot], "Marble", 30), bundle("cage", cage, "IceClear", 10)]
    place(out, SCALE, (0, 0.02, BASE))
    band = []
    for i in range(7):  # a diadem of ice on the edge of the hood
        a = math.radians((i - 3) * 19)
        tall = 0.075 - 0.011 * abs(i - 3)
        band.append(shard(h.at((0.094 * math.sin(a), 0.004 - 0.090 * math.cos(a), 0.092 - 0.011 * abs(i - 3))), h.way((0.35 * math.sin(a), 0.10, 1.0)) * tall, 0.0085, 6, 0.6, i))
    for i in range(7):  # a collar of drops
        a = math.radians((i - 3) * 16)
        root, skin = settle(dress, vec(0.16 * math.sin(a), 0.01 - 0.16 * math.cos(a), 1.405 - 0.034 * math.cos(a)), vec(-math.sin(a), math.cos(a), -0.25))
        band.append(shard(root + skin * 0.002 + vec(0, 0, 0.012), vec(0, -0.004, -1) * (0.050 - 0.005 * abs(i - 3)), 0.0085, 6, 0.55, i))
    out.append(place([bundle("diadem", band, "Ice", 10)], SCALE, (0, 0.02, BASE))[0])
    stone, ice = base(rng)
    out += [bundle("base", stone, "Marble", 20), bundle("drift", ice, "Ice", 10)]
    return out


def main():
    words = sys.argv[sys.argv.index("--") + 1 :] if "--" in sys.argv else []
    for which in [w for w in words if w in POSES] or list(POSES):
        icelib.reset()
        made = build(which, "rough" not in words)
        icelib.report(made)
        if "look" in words:
            to = "/home/declan/.cache/ice-throne-demo/statues/maiden-" + which
            sheet(to + "-clay.png", made, size=600, samples=12)
            sheet(to + "-close.png", made, yaws=(20, 90, 180), size=760, samples=16, zoom=2.9, look=(0, -0.15, 2.35))
        finish("statue-maiden-" + which, made, 45000)


main()
