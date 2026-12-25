"""The ribbed roofs, one bay each: `vault-throne` (30 wide, 5.5 long) and `vault-hall` (28 wide, 8 long), and the walls
that close their ends: `gable-throne` and `gable-hall` over the great doorway, `gable-hall-south` with
a round window over the plain south wall.

The net of ribs is drawn flat, x along the curve of the vault from its crown and y along the room, and then bent. Out of
the sheet is down into the room. The ribs cross at 60 degrees, so every crossing is a six-armed star.
"""
import math
import os
import sys

from mathutils import Vector

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from arch_lib import FRONT, dense, inset, main, move, ngon, pointed, polar, ridge, sway, swell, turn


class Curve:
    """Half a vault as a tight haunch and a long flat arc, upright at the wall and with a point at the crown."""

    def __init__(self, half, spring, crown, haunch=4.6, lean=7.0):
        rise, low, high = crown - spring, 1.0, 88.0
        last = math.radians(lean)
        for _ in range(80):
            sweep = math.radians((low + high) / 2)
            first = math.pi / 2 - sweep
            radius = (half - haunch * (1 - math.cos(sweep))) / max(math.sin(first) - math.sin(last), 1e-6)
            reached = haunch * math.sin(sweep) + radius * (math.cos(last) - math.cos(first))
            # A longer haunch leaves less climb to the arc, so the crown comes down.
            if first > last and radius > 0 and reached > rise:
                low = math.degrees(sweep)
            else:
                high = math.degrees(sweep)
        self.half, self.spring, self.crown, self.haunch, self.sweep, self.radius, self.first, self.last = half, spring, crown, haunch, sweep, radius, first, last
        self.short = haunch * sweep
        self.long = radius * (first - last)
        self.length = self.short + self.long

    def at(self, along):
        """The point (distance from the middle, height) and the way into the room at a distance from the crown."""
        away = min(abs(along), self.length)
        over = abs(along) - away
        if away <= self.long:
            slope = self.last + away / self.radius
            x = self.radius * (math.sin(slope) - math.sin(self.last))
            z = self.crown - self.radius * (math.cos(self.last) - math.cos(slope))
        else:
            part = (self.length - away) / self.haunch
            x = self.half - self.haunch * (1 - math.cos(part))
            z = self.spring + self.haunch * math.sin(part)
            slope = math.pi / 2 - part
        return x, z - over, slope

    def bend(self, p):
        x, z, slope = self.at(p.x)
        side = 1 if p.x >= 0 else -1
        lean = slope * min(1.0, abs(p.x) / 0.9)  # upright on the crown itself, so what hangs there does not fold
        return Vector((side * (x - p.z * math.sin(lean)), p.y, z - p.z * math.cos(lean)))


def vault(c, half, spring, crown, bay):
    curve = Curve(half, spring, crown)
    cells = round(curve.length / (bay / math.sqrt(3)))
    step = curve.length / cells
    end = bay / 2
    bend = lambda path: dense(path, 0.75)
    cross = [(s0 + step / 2) for s0 in (step * k - curve.length for k in range(2 * cells))]
    with c.bent(curve.bend, mirrored=True):
        # Webs. A lozenge lies between two crossings and a triangle against each end of the bay.
        def web(outline, deep):
            shape = dense(outline, 1.0, closed=True)
            c.steps("IceDark", shape, [(0, 0), (0.2, -0.02), (0.3, -0.24)], "IceDark", rough=0.07, step=1.05, spike=-deep)
        for k in range(2 * cells + 1):
            s = step * k - curve.length
            left, right = max(s - step / 2, -curve.length), min(s + step / 2, curve.length)
            shape = [(left, 0), (s, -end), (right, 0), (s, end)]
            if k == 0:
                shape = [(s, -end), (right, 0), (s, end)]
            elif k == 2 * cells:
                shape = [(left, 0), (s, -end), (s, end)]
            web(shape, 0.55)
        for s in cross:
            for side in (1, -1):
                shape = [(s - step / 2, -end * side), (s + step / 2, -end * side), (s, 0)]
                web(shape if side > 0 else shape[::-1], 0.45)
        # Ribs: the crossing pairs, the ridge, and half a heavy rib on each end that meets the next bay's half.
        lattice = [(-0.17, -0.05), (-0.17, 0.1), (-0.1, 0.16), (-0.06, 0.3), (0, 0.36), (0.06, 0.3), (0.1, 0.16), (0.17, 0.1), (0.17, -0.05)]
        for s in cross:
            for side in (1, -1):
                c.sweep("Ice", bend([(s - step / 2, -end * side), (s + step / 2, end * side)]), lattice, ends=False)
        c.sweep("Ice", bend([(0.0, -end), (0.0, end)]), [(a * 1.2, b * 1.15) for a, b in lattice], ends=False)
        for side in (1, -1):
            heavy = [(0, 0.62), (0.07, 0.6), (0.13, 0.46), (0.2, 0.4), (0.27, 0.4), (0.33, 0.26), (0.4, 0.2), (0.44, 0.1), (0.44, -0.05), (0, -0.05)]
            path = bend([(-curve.length, -end * side), (curve.length, -end * side)])
            c.sweep("Ice", path if side > 0 else path, [(a * side, b) for a, b in heavy], ends=False)
        # Stars at the crossings, great ones along the crown.
        for s in cross:
            with c.at(move(s, 0, 0.3)):
                big = abs(s) < step
                r = 0.52 if big else 0.4
                c.steps("Ice", ngon(r, 6, 30), [(0, -0.2), (0.02, 0.07), (0.05, 0.11), (0.09, 0.11), (0.13, 0.07)], "IceDark")
                c.star("Frost", r * 0.76, 0.12, base=0.07, core="Rune")
        for k in range(1, 2 * cells):
            s = step * k - curve.length
            for side in (1, -1):
                # Half a boss: the next bay brings the other half.
                shape = [(p[0] + s, p[1]) for p in ngon(0.5, 6, 0) if p[1] * side > -1e-6]
                shape = shape if side > 0 else shape
                with c.at(move(0, -end * side, 0.5)):
                    c.steps("Ice", shape, [(0, -0.4), (0, 0.16), (0.09, 0.24)], "Ice")
        with c.at(move(0, 0, 0.36)):
            c.steps("Ice", ngon(0.85, 6, 30), [(0, -0.3), (0, 0.1), (0.08, 0.18), (0.16, 0.18), (0.2, 0.1)], "IceDark")
            c.star("Rune", 0.58, 0.1, base=0.1, core="Ice")
        # A wall rib along the springing, over the cornice of the bays.
        for side in (1, -1):
            s = side * (curve.length - 0.14)
            c.sweep("Ice", dense([(s, -end), (s, end)], 1.0), swell(0.34, 0.2), ends=False)
    # Icicles hang from the lower crossings only, clear of heads and of the camera.
    for s in cross:
        x, z, slope = curve.at(s)
        side = 1 if s > 0 else -1
        for n in range(3):
            length = c.random.uniform(0.5, 1.3)
            c.icicle("Frost", side * (x - 0.42 * math.sin(slope)) + c.random.uniform(-0.2, 0.2), c.random.uniform(-0.25, 0.25), z - 0.42 * math.cos(slope) + 0.1, length, 0.07, 5)


def gable(c, half, spring, crown, wheel, centre, notch=0.0, rose=False):
    """The end wall between the springing and the vault: a wheel of ice over the doorway and blind arches that climb to it.
    `notch` is how high the great doorway stands above the springing: the wall is left out behind it. With `rose` that
    place is closed with a round window between blind arches, for the end of the room that has no doorway."""
    curve = Curve(half, spring, crown)
    outline = [(curve.at(s)[0] * (1 if s > 0 else -1), curve.at(s)[1] - spring) for s in (curve.length * (1 - k / 24) for k in range(49))]
    over = lambda x: next(a[1] + (b[1] - a[1]) * (abs(x) - a[0]) / (b[0] - a[0]) for a, b in zip(outline[24:0:-1], outline[23::-1]) if a[0] <= abs(x) <= b[0])
    ring = ngon(wheel, 36, 0, (0, centre))
    arches, x = [], 6.75 if notch else wheel + 5.0
    while x < half - 1.0:
        top = over(x + 0.62) - 0.75
        arches += [(side * x, top, pointed(0.62, top - 0.95, top, 5, 0.55, side * x)) for side in (1, -1)]
        x += 1.7
    hexes = [(side * x, y, r) for side in (1, -1) for x, y, r in ((wheel + 1.35, centre - 0.25, 0.72), (wheel + 3.0, centre - 0.65, 0.5))]
    shapes = [ngon(r, 6, 30, (x, y)) for x, y, r in hexes]
    gap = 5.8 if notch and not rose else 0.0
    face = [*outline, (-gap, 0), (-gap, notch), (gap, notch), (gap, 0)] if gap else outline
    window = ngon(1.62, 30, 0, (0, 2.12))
    if rose:
        arches += [(x, 3.6, pointed(0.62, 2.65, 3.6, 5, 0.55, x)) for x in (-4.75, -2.95, 2.95, 4.75)]
    with c.at(move(0, 0, spring), FRONT):
        c.fill("IceDark", face, [ring, *shapes, *[a[2] for a in arches], *([window] if rose else [])], rough=0.06, step=0.95)
        if rose:
            # The night shines through a snowflake of ice bars.
            c.steps("Ice", window, [(0, 0), (0.05, 0.15), (0.12, 0.22), (0.2, 0.22), (0.27, 0.15), (0.32, -0.25)], "Glass")
            with c.at(move(0, 2.12, -0.25)):
                for k in range(6):
                    with c.at(turn(60 * k + 30)):
                        c.sweep("Ice", [(0.2, 0), (1.34, 0)], ridge(0.16, 0.16), ends=False)
                        for side in (1, -1):
                            for along, long in ((0.5, 0.36), (0.88, 0.42)):
                                x, y = polar(long, 60 * side)
                                c.blade("Ice", (along, 0), (along + x, y), 0.13, 0.13, 0.0, 0.1, 0.25)
                c.gem("Frost", ngon(0.3, 6, 0), 0.24, 0.0, 0.5)
        c.steps("Ice", ring, [(0, 0), (0.05, 0.15), (0.12, 0.22), (0.2, 0.22), (0.27, 0.15), (0.34, -0.3)], "IceDark", rough=0.05, step=0.5)
        with c.at(move(0, centre, -0.3)):
            c.star("Frost", wheel - 0.42, 0.26, core="Rune")
            for k in range(6):
                with c.at(turn(60 * k), move(wheel - 0.62, 0)):
                    c.steps("Rune", [(-0.13, 0), (0, -0.08), (0.13, 0), (0, 0.08)], [(0, 0), (0.04, 0.09)], "Rune")
        for shape, (x, y, r) in zip(shapes, hexes):
            c.steps("Ice", shape, [(0, 0), (0.03, 0.1), (0.07, 0.14), (0.11, 0.14), (0.15, 0.1), (0.2, -0.18)], "IceDark", rough=0.03, step=0.4)
            with c.at(move(x, y, -0.18)):
                c.star("Frost", r * 0.68, 0.14, style=1)
        for x, top, shape in arches:
            c.steps("Ice", shape, [(0, 0), (0.03, 0.09), (0.07, 0.13), (0.1, 0.13), (0.14, 0.09), (0.2, -0.18)], "IceDark", rough=0.03, step=0.4)
            if top > 2.2:
                with c.at(move(x, top - 0.85, -0.18)):
                    c.star("Frost", 0.3, 0.09)
                c.frond("Frost", sway(x, 0.75, top - 1.6, 0.05 if x > 0 else -0.05, 6), 0.24, -0.18, 0.08, 5)
        c.sweep("Ice", inset(outline, 0.3)[1:-1], swell(0.36, 0.22), ends=False)
        for x0, x1 in ((-half, -gap), (gap, half)):
            c.sweep("Ice", [(x0, 0.12), (x1, 0.12)], swell(0.3, 0.2), ends=False)
    for x0, x1 in ((-half + 0.5, -gap - 0.3), (gap + 0.3, half - 0.5)):
        c.icicles("Frost", x0, x1, -0.15, spring + 0.04, 0.5, 0.36, 0.05)


main({
    "vault-throne": lambda c: vault(c, 15.0, 11.0, 18.0, 5.5), "vault-hall": lambda c: vault(c, 14.0, 12.0, 19.0, 8.0),
    "gable-throne": lambda c: gable(c, 15.0, 11.0, 18.0, 1.75, 4.55, 1.8), "gable-hall": lambda c: gable(c, 14.0, 12.0, 19.0, 1.05, 5.6, 4.0),
    "gable-hall-south": lambda c: gable(c, 14.0, 12.0, 19.0, 1.05, 5.6, 4.0, rose=True),
})
