"""A war horse sculpted by measure: anatomy in a standing horse's metres, posed by a few angles.

Standing numbers are (f, z, x): f forward of the hip joint, z above the ground, x to the horse's left. A head is 0.63 long,
withers 1.62 high, point of shoulder to buttock 1.6, so every length below can be checked against a horse chart.
"""
import math

import numpy as np

from statue_lib import Frame, Sculpt, ball, halfspace, limb, loft, spin, unit, vec

HIP = 1.22


def sag(f, z, x=0.0):
    """World place from forward, up and left."""
    return vec(x, -f, z)


def ray(degrees):
    """World direction in the horse's plane, 0 forward, 90 up."""
    return sag(math.cos(math.radians(degrees)), math.sin(math.radians(degrees)))


def reach(a, b, first, second, bend):
    """The joint between two bones from a to b, bent towards the forward side when `bend` is 1."""
    gap = b - a
    far = min(np.linalg.norm(gap), (first + second) * 0.999)
    way = unit(gap)
    along = (first**2 - second**2 + far**2) / (2 * far)
    out = math.sqrt(max(first**2 - along**2, 0))
    normal = unit(np.cross(way, (1, 0, 0)))
    if normal[1] > 0:
        normal = -normal
    return a + way * along + normal * out * bend


def stout(rows, **options):
    """A limb of a heavy horse: the bones of a riding horse, a fifth thicker."""
    return loft([(*row[:3], *(v * 1.2 for v in row[3:])) for row in rows], **options)


class Horse:
    """Frames and fields of one posed horse. `bare` is the skin that armour is grown from."""

    def __init__(self, pose):
        self.pose = pose
        self.body = Frame(sag(0, pose["hip"]), spin((1, 0, 0), -pose["pitch"]))
        self.trunk = self._trunk()
        self.neck, self.crest = self._neck()
        self.skull = self._head()
        self.legs = Sculpt()
        self.hooves = []
        self.fetlocks = []
        for side, (foot, cannon, pastern) in pose["hind"].items():
            self._hind(1 if side == "left" else -1, foot, cannon, pastern)
        for side, angles in pose["fore"].items():
            self._fore(1 if side == "left" else -1, *angles)
        self.bare = Sculpt().add(self.trunk).add(self.neck, 0.07).add(self.legs, 0.022)
        self.whole = Sculpt().add(self.bare).add(self.skull, 0.035)

    def on(self, f, z, x=0.0):
        """A trunk place in standing numbers, in the world."""
        return self.body.at(vec(x, -f, z - HIP))

    def flat(self, p):
        """World points as standing (f, z, x) columns."""
        q = self.body.into(p)
        return -q[:, 1], q[:, 2] + HIP, q[:, 0]

    def _row(self, f, top, low, w, n=2.2, egg=0.0):
        return (0, -f, (top + low) / 2 - HIP, w, (top - low) / 2, (top - low) / 2, n, egg)

    def _trunk(self):
        r = self._row
        barrel = loft(
            [
                r(-0.22, 1.47, 1.20, 0.13), r(-0.08, 1.565, 1.05, 0.23), r(0.10, 1.605, 0.99, 0.275), r(0.30, 1.565, 0.945, 0.275, 2.2, 0.04),
                r(0.55, 1.51, 0.865, 0.305, 2.2, 0.08), r(0.80, 1.545, 0.815, 0.295, 2.2, 0.10), r(1.00, 1.61, 0.81, 0.255, 2.2, 0.14),
                r(1.18, 1.53, 0.87, 0.225, 2.2, 0.08), r(1.32, 1.36, 0.98, 0.17),
            ],
            self.body, samples=110,
        )
        s = Sculpt().add(barrel)
        for x in (1, -1):
            s.add(ball(self.on(0.06, 1.40, 0.145 * x), (0.15, 0.27, 0.20), self.body.turn @ spin((1, 0, 0), 18)), 0.02)  # croup muscle
            s.add(ball(self.on(-0.14, 1.27, 0.12 * x), (0.12, 0.13, 0.22), self.body.turn), 0.025)  # buttock
            blade = [(0.130, 1.03, 1.50, 0.05, 0.07), (0.172, 1.11, 1.37, 0.07, 0.125), (0.172, 1.21, 1.23, 0.072, 0.13), (0.140, 1.30, 1.11, 0.065, 0.10)]
            s.add(loft([(a * x, -f, z - HIP, w, h, h) for a, f, z, w, h in blade], self.body), 0.018)  # shoulder blade
            s.add(ball(self.on(1.06, 1.08, 0.205 * x), (0.07, 0.15, 0.13), self.body.turn @ spin((1, 0, 0), -30)), 0.016)  # upper arm
            s.add(ball(self.on(1.335, 1.10, 0.085 * x), (0.095, 0.085, 0.145), self.body.turn), 0.018)  # breast
        for x in (1, -1):
            s.cut(ball(self.on(0.20, 0.99, 0.31 * x), (0.09, 0.09, 0.14), self.body.turn), 0.08)  # flank hollow
        return s

    def _neck(self):
        base = self.on(0.95, 1.30)
        rise, turn = self.pose["neck"], self.pose.get("turn", 0.0)
        lean = lambda f, z, x: base + spin((1, 0, 0), -rise) @ sag(f, z, x * math.sin(math.radians(turn)))
        self.poll = lean(0.55, 0.97, 0.15)
        line = [lean(0, 0, 0), lean(0.10, 0.28, 0.0), lean(0.17, 0.55, 0.03), lean(0.30, 0.79, 0.09), lean(0.52, 0.89, 0.15)]
        self.throat = (line[1] * 0.45 + line[2] * 0.55, unit(line[2] - line[1]))
        size = [(0.185, 0.31, 0.33), (0.15, 0.245, 0.285), (0.112, 0.185, 0.20), (0.09, 0.15, 0.135), (0.08, 0.12, 0.10)]
        s = Sculpt().add(loft([(*c, *w, 2.1, 0.30) for c, w in zip(line, size)], samples=80, caps=(0.04, None)))
        for x in (1, -1):  # the long muscle from jaw to chest, and the groove under it
            a = [lean(0.41, 0.70, 0.09) + vec(0.055 * x, 0, 0), lean(0.30, 0.45, 0.03) + vec(0.09 * x, 0, 0), lean(0.27, 0.15, 0) + vec(0.115 * x, 0, 0), self.on(1.28, 1.24, 0.09 * x)]
            s.add(loft([(*p, 0.036, h, h) for p, h in zip(a, (0.045, 0.06, 0.07, 0.06))]), 0.016)
        across = lambda i: unit(np.cross(line[min(i + 1, 4)] - line[max(i - 1, 0)], (1, 0, 0)))
        return s, [c + across(i) * w[1] * 0.97 for i, (c, w) in enumerate(zip(line, size))]

    def _head(self):
        drop, turn = self.pose["head"], self.pose.get("turn", 0.0)
        self.face = Frame(self.poll, spin((0, 0, 1), turn) @ spin((1, 0, 0), drop))
        r = lambda s, top, low, w, n=2.3, egg=0.0: (0, -s, (top + low) / 2, w, (top - low) / 2, (top - low) / 2, n, egg)
        h = lambda s, z, x=0.0: self.face.at(vec(x, -s, z))
        self.brow = loft(
            [
                r(-0.02, -0.015, -0.17, 0.062), r(0.08, 0.003, -0.235, 0.082), r(0.17, 0.010, -0.275, 0.092, 2.5, -0.06), r(0.27, 0.004, -0.255, 0.084, 2.5, -0.10),
                r(0.36, -0.004, -0.165, 0.066, 2.6, -0.06), r(0.46, -0.010, -0.128, 0.053, 2.6), r(0.55, -0.018, -0.122, 0.055, 2.4), r(0.615, -0.038, -0.112, 0.046),
            ],
            self.face, samples=80,
        )
        s = Sculpt().add(self.brow)
        jaw = self.pose.get("jaw", 0.03)
        s.add(loft([(0, -0.24, -0.205, 0.055, 0.055, 0.055), (0, -0.40, -0.170 - jaw * 0.5, 0.044, 0.032, 0.032), (0, -0.52, -0.155 - jaw * 0.85, 0.040, 0.024, 0.028), (0, -0.59, -0.142 - jaw, 0.034, 0.018, 0.026)], self.face), 0.02)
        for x in (1, -1):
            s.add(ball(h(0.20, -0.175, 0.070 * x), (0.034, 0.095, 0.095), self.face.turn), 0.006)  # cheek
            s.add(loft([(*h(0.13, -0.050, 0.083 * x), 0.018, 0.018, 0.018), (*h(0.24, -0.082, 0.083 * x), 0.015, 0.015, 0.015), (*h(0.38, -0.092, 0.052 * x), 0.012, 0.012, 0.012)]), 0.014)
            s.cut(ball(h(0.185, -0.070, 0.104 * x), (0.022, 0.036, 0.024), self.face.turn), 0.008)
            s.add(ball(h(0.185, -0.070, 0.082 * x), 0.0225), 0.0)
            s.add(limb(h(0.145, -0.045, 0.088 * x), h(0.225, -0.047, 0.084 * x), 0.012), 0.008)
            s.add(ball(h(0.565, -0.055, 0.040 * x), (0.022, 0.036, 0.030), self.face.turn), 0.012)
            s.cut(ball(h(0.578, -0.052, 0.062 * x), (0.016, 0.022, 0.015), self.face.turn @ spin((1, 0, 0), 25)), 0.004)
            ear = self.face.turn @ unit((0.25 * x, 0.16 + self.pose.get("ears", 0.0), 1.0))
            root = h(0.015, -0.02, 0.048 * x)
            s.add(loft([(*(root + ear * t), w, w * 0.6, w * 0.6) for t, w in ((0, 0.026), (0.06, 0.034), (0.12, 0.025), (0.185, 0.003))]), 0.008)
            s.cut(loft([(*(root + ear * t + self.face.way((0, -0.022, 0))), w, w * 0.7, w * 0.7) for t, w in ((0.05, 0.012), (0.09, 0.017), (0.14, 0.009))]), 0.003)
        return s

    def _hoof(self, joint, along, toe, x):
        """A pastern from the fetlock and a hoof whose sole faces `along` away from the leg. `toe` points forward."""
        toe = unit(toe - along * np.dot(toe, along))
        self.fetlocks.append((joint, along, toe))
        hoof = Frame(joint + unit(along) * 0.0, np.stack([np.cross(along, toe) * -1, toe, -along], 1))
        # a cone that leans forward, cut flat under the sole
        s = Sculpt()
        rows = [(0.0, 0.052, 0.058), (0.030, 0.076, 0.084), (0.055, 0.080, 0.090), (0.120, 0.097, 0.112), (0.16, 0.103, 0.12)]
        s.add(loft([(*(joint + along * d + toe * (d * 0.42 - 0.01)), w, h, h, 2.2) for d, w, h in rows], side=np.cross(toe, along)))
        s.keep(halfspace(joint + along * 0.115, along))
        self.hooves.append(joint + along * 0.115 + toe * 0.04)
        return s

    def _hind(self, x, foot, cannon, pastern):
        """`foot` is where the sole stands (f, spread), the angles say how cannon and pastern run down."""
        hip = self.on(0.04, 1.24, 0.13 * x)
        sole = sag(foot[0], 0, foot[1] * x)
        coronet = sole + vec(0, 0.045, 0.115)
        fetlock = coronet - ray(pastern) * 0.115
        hock = fetlock - ray(cannon) * 0.36
        stifle = reach(hip, hock, 0.44, 0.46, 1)
        stifle = stifle + vec(0.035 * x, 0, 0)
        s = self.legs
        m = lambda a, b, t: a + (b - a) * t
        rump = self.on(-0.16, 1.28, 0.13 * x)
        s.add(loft([(*m(hip, stifle, -0.05), 0.12, 0.20, 0.20), (*m(hip, stifle, 0.35), 0.125, 0.19, 0.20), (*m(hip, stifle, 0.75), 0.105, 0.135, 0.17), (*stifle, 0.075, 0.085, 0.11)]), 0.03)
        s.add(loft([(*rump, 0.09, 0.09, 0.09), (*(m(rump, hock, 0.33) + vec(0.02 * x, 0.02, 0)), 0.085, 0.085, 0.085), (*m(stifle, hock, 0.42), 0.055, 0.06, 0.07)]), 0.022)  # hamstring
        s.add(ball(stifle + ray(self.pose["pitch"] - 60) * 0.03, (0.058, 0.062, 0.07)), 0.03)
        s.add(stout([(*m(stifle, hock, 0.0), 0.078, 0.09, 0.105), (*m(stifle, hock, 0.3), 0.074, 0.082, 0.095), (*m(stifle, hock, 0.65), 0.05, 0.05, 0.062), (*m(stifle, hock, 0.95), 0.040, 0.044, 0.050)]), 0.025)
        back = unit(np.cross(unit(hock - stifle), (1, 0, 0)))
        back = back if back[1] > 0 else -back
        heel = hock + unit(m(stifle, hock, 0.6) - hock) * 0.055 + back * 0.070
        s.add(limb(m(stifle, hock, 0.45) + back * 0.055, heel, 0.018, 0.022), 0.02)  # the great tendon
        s.add(stout([(*heel, 0.026, 0.026, 0.026), (*(hock + back * 0.03), 0.040, 0.034, 0.034), (*m(hock, fetlock, 0.22), 0.034, 0.034, 0.036)]), 0.018)
        s.add(ball(hock, (0.058, 0.066, 0.078)), 0.02)
        s.add(stout([(*m(hock, fetlock, 0.05), 0.044, 0.046, 0.048), (*m(hock, fetlock, 0.35), 0.033, 0.034, 0.040), (*m(hock, fetlock, 0.75), 0.031, 0.031, 0.042), (*fetlock, 0.042, 0.042, 0.046)]), 0.018)
        s.add(stout([(*fetlock, 0.043, 0.043, 0.047), (*m(fetlock, coronet, 0.55), 0.036, 0.036, 0.037), (*coronet, 0.052, 0.055, 0.05)]), 0.015)
        s.add(self._hoof(coronet, vec(0, 0, -1), vec(0, -1, 0), x), 0.0)

    def _fore(self, x, elbow_at, forearm, cannon, pastern, spread=0.0):
        """`elbow_at` is the elbow in standing numbers; the angles run down the lifted leg."""
        point = self.on(1.30, 1.10, 0.145 * x)
        elbow = self.on(*elbow_at, 0.165 * x)
        out = vec(spread * x, 0, 0)
        knee = elbow + unit(ray(forearm) + out) * 0.44
        fetlock = knee + unit(ray(cannon) - out * 0.5) * 0.29
        coronet = fetlock + ray(pastern) * 0.115
        s = self.legs
        m = lambda a, b, t: a + (b - a) * t
        s.add(loft([(*point, 0.085, 0.10, 0.10), (*m(point, elbow, 0.55), 0.09, 0.125, 0.12), (*elbow, 0.075, 0.10, 0.10)]), 0.03)
        s.add(stout([(*m(elbow, knee, -0.05), 0.075, 0.095, 0.105), (*m(elbow, knee, 0.22), 0.073, 0.09, 0.088), (*m(elbow, knee, 0.6), 0.051, 0.058, 0.058), (*m(elbow, knee, 0.92), 0.041, 0.044, 0.044)]), 0.028)
        s.add(stout([(*(knee + unit(elbow - knee) * 0.05), 0.044, 0.044, 0.040), (*knee, 0.050, 0.056, 0.046), (*m(knee, fetlock, 0.18), 0.040, 0.038, 0.040)], n=2.6), 0.012)
        s.add(stout([(*m(knee, fetlock, 0.1), 0.037, 0.037, 0.043), (*m(knee, fetlock, 0.45), 0.029, 0.029, 0.038), (*m(knee, fetlock, 0.8), 0.028, 0.028, 0.038), (*fetlock, 0.039, 0.039, 0.043)]), 0.014)
        s.add(stout([(*fetlock, 0.040, 0.040, 0.044), (*m(fetlock, coronet, 0.55), 0.033, 0.033, 0.034), (*coronet, 0.048, 0.052, 0.046)]), 0.014)
        along = ray(pastern - 14)
        toe = ray(pastern + 76)
        s.add(self._hoof(coronet, along, toe, x), 0.0)
