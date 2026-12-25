"""Six-armed snowflakes cut like gems, and the carved snowflake rosette. They face -Y.

Every line of a flake is a bar with a ridge along its middle, so each has two slopes that catch different light and bars
that cross meet in clean valleys. blender.sh crystal_flake.py [name ...] [--preview]
"""
import math
import os
import sys

from mathutils import Vector

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from crystal_lib import run

SIX = [k * math.pi / 3 for k in range(6)]


def turned(u, v, angle):
    """A point `u` out along an arm and `v` beside it, on the arm at that angle from straight up."""
    return (u * math.sin(angle) + v * math.cos(angle), u * math.cos(angle) - v * math.sin(angle))


class Relief:
    """Draws ridged shapes on the plane y = `level`. With `back` they have two equal sides, else a flat unseen back."""

    # The width of the bar whose ridge is as high as `high`; thinner bars are lower.
    widest = 0.05

    def __init__(self, build, high, rim, level=0.0, back=True):
        self.build, self.high, self.rim, self.level, self.back = build, high, rim, level, back

    def raised(self, name, outline, ridge, height):
        """A closed outline whose faces climb to the ridge points. `ridge` holds one index list per outline side."""
        corners, tops = outline, ridge[0]
        for sign in (-1, 1) if self.back else (-1,):
            low = [Vector((x, self.level + sign * self.rim, z)) for x, z in corners]
            high = [Vector((x, self.level + sign * (self.rim + height), z)) for x, z in tops]
            for k, owners in enumerate(ridge[1]):
                n = (k + 1) % len(low)
                points = [low[k], low[n], *(high[i] for i in owners)]
                self._out(name, points, sign)
        for p, q in zip(corners, corners[1:] + corners[:1]):
            far = self.level + (self.rim if self.back else 0.0)
            near = self.level - self.rim
            points = [Vector((p[0], near, p[1])), Vector((p[0], far, p[1])), Vector((q[0], far, q[1])), Vector((q[0], near, q[1]))]
            self._side(name, points, corners)

    def _out(self, name, points, sign):
        normal = (points[1] - points[0]).cross(points[2] - points[0])
        if normal.y * sign < 0:
            points = points[::-1]
        self.build.face(name, points, [(p.x, p.z) for p in points])

    def _side(self, name, points, corners):
        middle = Vector((sum(c[0] for c in corners) / len(corners), self.level, sum(c[1] for c in corners) / len(corners)))
        normal = (points[1] - points[0]).cross(points[2] - points[0])
        if normal.dot(points[0] - middle) < 0:
            points = points[::-1]
        self.build.face(name, points, [(p.x + p.z, p.y) for p in points])

    def bar(self, name, a, b, wide, narrow=None, tip=0.9):
        """A ridged bar from a to b with pointed ends; `narrow` is its width at b."""
        narrow = narrow or wide
        a, b = Vector(a), Vector(b)
        along = (b - a).normalized()
        side = Vector((-along.y, along.x))
        outline = [a - along * wide * tip * 0.5, a + side * wide / 2, b + side * narrow / 2, b + along * narrow * tip, b - side * narrow / 2, a - side * wide / 2]
        height = self.high * min(1.0, 0.45 + 0.55 * wide / self.widest)
        self.raised(name, [tuple(p) for p in outline], ([tuple(a), tuple(b)], [(0,), (1, 0), (1,), (1,), (0, 1), (0,)]), height)

    def gem(self, name, middle, long, wide, angle=0.0, sides=4, lift=1.0):
        """A flat pyramid: a diamond with 4 sides, or a plate with 6."""
        cx, cz = middle
        outline = []
        for k in range(sides):
            x, z = turned(*((long / 2 * math.cos(k * math.tau / sides), wide / 2 * math.sin(k * math.tau / sides))), angle)
            outline.append((cx + x, cz + z))
        self.raised(name, outline, ([(cx, cz)], [(0,)] * sides), self.high * lift)

    def arms(self, bars=(), gems=(), rings=(), name="Frost", scale=1.0, turn=0.0):
        """The same arm six times. Bars are (u0, v0, u1, v1, width0, width1), mirrored where v is not 0;
        gems (u, long, wide, material); rings (radius, width) join neighbouring arms."""
        for base in SIX:
            angle = base + turn
            for u0, v0, u1, v1, w0, w1 in bars:
                for mirror in (1, -1) if v0 or v1 else (1,):
                    self.bar(name, turned(u0 * scale, v0 * mirror * scale, angle), turned(u1 * scale, v1 * mirror * scale, angle), w0 * scale, w1 * scale)
            for u, long, wide, look in gems:
                # A glowing gem sits on the bars, so their ridges do not cut through it.
                seat = Relief(self.build, self.high * 0.5, self.rim + self.high, self.level, self.back) if look == "Rune" else self
                seat.gem(look, turned(u * scale, 0, angle), long * scale, wide * scale, angle)
            for radius, wide in rings:
                self.bar(name, turned(radius * scale, 0, angle), turned(radius * scale, 0, angle + math.pi / 3), wide * scale, None, 0.3)


def plates(relief, corners, name="Ice", turn=0.0):
    """Six thin panes of ice between the bars; `corners` are (u, v) of one arm."""
    for angle in SIX:
        relief.raised(name, [turned(u, v, angle + turn) for u, v in corners], ([turned(sum(u for u, _ in corners) / len(corners), 0, angle + turn)], [(0,)] * len(corners)), 0.002)


def twigs(rows, slope=math.radians(60)):
    """Pairs of side branches (start, length, width) that leave the arm at 60 degrees, as in real snow."""
    return [(u, 0, u + math.cos(slope) * long, math.sin(slope) * long, w, w * 0.6) for u, long, w in rows]


FLAKES = {
    # Stellar dendrite: long fern arms.
    "flake-a": dict(bars=[(0.03, 0, 0.45, 0, 0.034, 0.022)] + twigs([(0.13, 0.085, 0.022), (0.21, 0.15, 0.024), (0.29, 0.125, 0.021), (0.36, 0.08, 0.018), (0.415, 0.045, 0.014)]),
                    gems=[(0.085, 0.075, 0.05, "Frost")], rings=[(0.105, 0.02)], heart=0.075),
    # Star of diamonds on a hexagon plate.
    "flake-b": dict(bars=[(0.05, 0, 0.36, 0, 0.03, 0.026)] + twigs([(0.24, 0.12, 0.026), (0.31, 0.07, 0.02)]),
                    gems=[(0.43, 0.14, 0.07, "Frost"), (0.17, 0.1, 0.05, "Rune")], rings=[(0.17, 0.028), (0.24, 0.016)], heart=0.1,
                    panes=[(0.05, 0), (0.147, 0.085), (0.17, 0), (0.147, -0.085)]),
    # Crossed bars, broad and graphic, as in the magic of the queen.
    "flake-c": dict(bars=[(0.02, 0, 0.455, 0, 0.044, 0.04)] + twigs([(0.12, 0.11, 0.036), (0.235, 0.14, 0.036), (0.345, 0.1, 0.032)]),
                    gems=[], rings=[], heart=0.09),
    # Needle star: twelve rays, long and short in turn, with split ends.
    "flake-d": dict(bars=[(0.04, 0, 0.44, 0, 0.032, 0.02), (0.36, 0, 0.43, 0.06, 0.02, 0.012), (0.27, 0, 0.36, 0.085, 0.022, 0.013)],
                    gems=[(0.2, 0.16, 0.062, "Frost")], rings=[(0.135, 0.024)], heart=0.085,
                    short=dict(bars=[(0.05, 0, 0.27, 0, 0.022, 0.016)] + twigs([(0.19, 0.06, 0.016)]), gems=[(0.3, 0.085, 0.04, "Rune")])),
    # Sectored plate: six broad petals inside a web.
    "flake-e": dict(bars=[(0.05, 0, 0.45, 0, 0.026, 0.02), (0.12, 0, 0.25, 0.085, 0.024, 0.022), (0.25, 0.085, 0.385, 0, 0.022, 0.02)] + twigs([(0.385, 0.07, 0.018), (0.17, 0.04, 0.014)]),
                    gems=[(0.265, 0.13, 0.055, "Rune")], rings=[(0.115, 0.026), (0.29, 0.016)], heart=0.08,
                    panes=[(0.12, 0), (0.25, 0.085), (0.385, 0), (0.25, -0.085)]),
    # Dendrite whose branches carry branches.
    "flake-f": dict(bars=[(0.03, 0, 0.45, 0, 0.032, 0.02)] + twigs([(0.115, 0.07, 0.02), (0.2, 0.17, 0.024), (0.33, 0.1, 0.02), (0.4, 0.05, 0.015)])
                    + [(0.2 + 0.085 * 0.72, 0.147 * 0.72, 0.2 + 0.085 * 0.72 + 0.062, 0.147 * 0.72, 0.016, 0.01),
                       (0.2 + 0.085 * 0.42, 0.147 * 0.42, 0.2 + 0.085 * 0.42 + 0.05, 0.147 * 0.42, 0.014, 0.01)],
                    gems=[(0.465, 0.06, 0.036, "Frost")], rings=[(0.075, 0.02)], heart=0.07),
}


def flake(name):
    def make(rng, build):
        design = FLAKES[name]
        relief = Relief(build, 0.011, 0.004)
        relief.arms(design["bars"], design["gems"], design["rings"])
        if "short" in design:
            relief.arms(design["short"]["bars"], design["short"]["gems"], turn=math.pi / 6)
        if "panes" in design:
            plates(Relief(build, 0.002, 0.003), design["panes"])
        # The heart: a six-sided plate with a small glowing one that stands proud of the bars.
        relief.gem("Frost", (0, 0), design["heart"] * 2, design["heart"] * 2, 0, 6, 0.7)
        heart = Relief(build, 0.005, 0.0165)
        heart.gem("Rune", (0, 0), design["heart"] * 0.9, design["heart"] * 0.9, math.pi / 6, 6)
        return {"views": ("front", (0.5, -1, 0.4)), "budget": 4000}
    return make


def band(build, name, profile, steps=96):
    """A moulding turned round the Y axis. `profile` is (radius, y) from the outer edge inward."""
    for k in range(steps):
        a, b = k * math.tau / steps, (k + 1) * math.tau / steps
        for (r0, y0), (r1, y1) in zip(profile, profile[1:]):
            points = [Vector((r * math.sin(t), y, r * math.cos(t))) for r, y, t in ((r0, y0, a), (r0, y0, b), (r1, y1, b), (r1, y1, a))]
            build.face(name, points, [(p.x, p.z) for p in points], smooth=True)


def rosette(rng, build):
    """A 5 m rosette: a stepped disc with three rings, a great flake over it, petals between its arms and gems on the rim."""
    # Every profile runs from the wall at y = 0 towards the viewer.
    band(build, "Ice", [(2.5, 0), (2.5, -0.10), (2.46, -0.15), (2.40, -0.17), (2.33, -0.17), (2.28, -0.13), (2.25, -0.13), (2.22, -0.10), (2.16, -0.10)])
    band(build, "IceDark", [(2.16, -0.10), (2.13, -0.05), (1.60, -0.05), (1.585, -0.08)])
    band(build, "Ice", [(1.585, -0.08), (1.55, -0.12), (1.49, -0.12), (1.46, -0.09), (1.42, -0.09), (1.40, -0.06)])
    band(build, "IceDark", [(1.40, -0.06), (0.74, -0.06), (0.73, -0.09)])
    band(build, "Ice", [(0.73, -0.09), (0.70, -0.14), (0.64, -0.15), (0.60, -0.13), (0.57, -0.09), (0.001, -0.09)])
    band(build, "Rune", [(2.20, -0.105), (2.195, -0.115), (2.185, -0.115), (2.18, -0.10)])
    band(build, "Rune", [(1.445, -0.085), (1.44, -0.105), (1.432, -0.105), (1.427, -0.085)])
    great = Relief(build, 0.12, 0.05, -0.08, back=False)
    great.widest = 0.3
    great.arms([(0.2, 0, 2.0, 0, 0.3, 0.19)] + twigs([(0.72, 0.5, 0.19), (1.14, 0.8, 0.2), (1.58, 0.5, 0.16), (1.88, 0.24, 0.11)]), [(2.2, 0.72, 0.38, "Frost")])
    # A long pointed petal and a short one inside it fill each wedge between the arms.
    lace = Relief(build, 0.06, 0.03, -0.055, back=False)
    lace.widest = 0.1

    def petal(low, high, half, wide):
        """Half the outline of a petal as bars: widest a little below its middle, pointed at both ends."""
        curve = [(low + (high - low) * t, half * math.sin(math.pi * t ** 0.85) ** 1.25) for t in (k / 9 for k in range(10))]
        return [(*p, *q, wide, wide) for p, q in zip(curve, curve[1:])]

    lace.arms(petal(0.62, 2.12, 0.42, 0.085) + petal(0.72, 1.62, 0.2, 0.06) + [(1.62, 0, 1.98, 0, 0.07, 0.04)] + twigs([(1.68, 0.2, 0.05)]),
              [(1.08, 0.5, 0.2, "Rune"), (1.98, 0.24, 0.12, "Frost")], name="Ice", turn=math.pi / 6)
    # Cut stones stand close on the outer ring, a pale one opposite each arm and each wedge.
    stones = Relief(build, 0.05, 0.02, -0.165, back=False)
    for k in range(60):
        angle = k * math.tau / 60
        if k % 5 == 0:
            stones.gem("Frost", turned(2.36, 0, angle), 0.26, 0.2, angle, 4, 1.4)
        else:
            stones.gem("Ice", turned(2.365, 0, angle), 0.15, 0.17, angle, 6, 0.8)
    heart = Relief(build, 0.14, 0.06, -0.12, back=False)
    heart.gem("Frost", (0, 0), 0.92, 0.92, 0, 6, 0.6)
    for angle in SIX:
        heart.gem("Ice", turned(0.36, 0, angle + math.pi / 6), 0.34, 0.2, angle + math.pi / 6, 4, 0.8)
    core = Relief(build, 0.12, 0.13, -0.12, back=False)
    core.gem("Rune", (0, 0), 0.34, 0.34, math.pi / 6, 6)
    return {"views": ("front", (0.6, -1, 0.3)), "budget": 14000, "stage": "wall"}


run({**{name: flake(name) for name in FLAKES}, "rose-snow": rosette})
