"""Stairs and their rails: `stair-hall`, `stair-side`, `balustrade` (level, and sloped for each stair), `newel`."""
import math
import os
import sys

from mathutils import Matrix

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from arch_lib import FRONT, chamfered, grow, main, move, ngon, pointed, rect, ridge, swell, turn

STRING = 0.32  # width of the raised string on either side, inside the full width


def flight(c, wide, steps, rise, run, side_panels=True):
    """Steps that climb to the north from (y 0, z 0), with strings, and side walls down to the floor."""
    half = wide / 2
    inner = half - STRING
    # The treads as one folded sheet: a riser that leans in under a cut nosing, broad enough to be seen from the far end of a room.
    profile = []
    for k in range(steps):
        y, z = k * run, k * rise
        profile += [(y + 0.03, z), (y + 0.03, z + rise - 0.095), (y - 0.012, z + rise - 0.075), (y - 0.012, z + rise - 0.02), (y + 0.012, z + rise)]
    profile.append((steps * run, steps * rise))
    points = [(x, y, z) for y, z in profile for x in (-inner, inner)]
    c.write("Ice", points, [(2 * k, 2 * k + 1, 2 * k + 3, 2 * k + 2) for k in range(len(profile) - 1)], False)
    for k in range(steps):
        with c.at(move(0, k * run + 0.03, k * rise), FRONT):
            for x in (-inner + 0.36, inner - 0.36):
                c.gem("IceDark", [(x - 0.26, rise * 0.22), (x, rise * 0.05), (x + 0.26, rise * 0.22), (x, rise * 0.39)], 0.02)
    # Strings: a slab that follows the slope, with a moulded cap and a sunk side.
    long, high = steps * run, steps * rise
    for side in (-1, 1):
        with c.at(grow(side, 1, 1)):
            foot, over = 0.3, 0.2
            line = lambda y: y * high / long
            body = [(-foot, 0.0), (long, 0.0), (long, high + over), (0.0, over + 0.02), (-foot, over + 0.02)]
            with c.at(Matrix(((0, 0, 1, 0), (1, 0, 0, 0), (0, 1, 0, 0), (0, 0, 0, 1)))):
                c.loft("IceDark", [[(*p, x) for p in body] for x in (inner, half)])
                cap = [(-foot - 0.05, over + 0.02), (0.0, over + 0.02), (long, high + over)]
                with c.at(move(0, 0, inner + STRING / 2)):
                    # The cap's section runs across the string: `a` is up from the slope and `b` is sideways.
                    w = STRING / 2
                    c.sweep("Ice", cap, [(0, -w - 0.03), (0.05, -w - 0.045), (0.09, -w), (0.11, -w * 0.5), (0.11, w * 0.5), (0.09, w), (0.05, w + 0.045), (0, w + 0.03)], closed=False)
                if side_panels and high > 2:
                    # Pointed panels grow with the stair up its open side.
                    for n in range(5):
                        y0, y1 = 1.45 + n * 1.08, 2.35 + n * 1.08
                        top = line(y0) + over - 0.28
                        if top > 0.75 and y1 < long:
                            middle, w = (y0 + y1) / 2, (y1 - y0) / 2 - 0.08
                            with c.at(move(0, 0, half)):
                                c.steps("Ice", pointed(w, top - 0.62, top, 5, 0.32, middle), [(0, 0), (0.03, 0.045), (0.07, 0.045), (0.12, 0.004)], "IceDark")
                                with c.at(move(middle, max(top - 0.72, 0.5), 0.004)):
                                    c.star("Frost", 0.24, 0.045)
                                if top > 1.9:
                                    with c.at(move(middle, 0.95, 0.004)):
                                        c.rune(n * 5 + 2, 0.54, 0.03, weight=0.26)
                c.loft("Ice", [[(*p, x) for p in rect(-foot - 0.03, 0, long, 0.16)] for x in (half - 0.02, half + 0.035)], (False, True))
    # Snow has blown into the corners of the treads.
    for k in range(0, steps):
        for side in (-1, 1):
            if c.random.random() < 0.6:
                w = c.random.uniform(0.25, 0.7)
                x0 = side * inner - (w if side > 0 else 0)
                c.drift("Frost", x0, x0 + w, k * run + 0.12, (k + 1) * rise, run - 0.1, 0.045, 0.14)


def stair_hall(c):
    with c.at(move(0, -4.0, -1.6)):
        flight(c, 5.0, 10, 0.16, 0.4)


def stair_side(c):
    with c.at(move(0, -3.5, 0)):
        flight(c, 5.0, 26, 4.2 / 26, 7.0 / 26)
        # The end wall under the top step, for a stair that stands free.
        with c.at(move(0, 7.0, 0), turn(180), FRONT):
            c.fill("IceDark", rect(-2.5, 0, 2.5, 4.2))


BALUSTER = [(0.0, 0.085), (0.05, 0.085), (0.07, 0.06), (0.1, 0.045), (0.17, 0.07), (0.25, 0.08), (0.33, 0.06), (0.41, 0.038), (0.44, 0.06), (0.47, 0.06), (0.5, 0.036), (0.6, 0.045), (0.64, 0.075), (0.7, 0.075)]


def balustrade(slope):
    """A run 2 m long on plan; the sloped ones keep their balusters upright and lean only the rails."""
    def make(c):
        shear = Matrix(((1, 0, 0, 0), (0, 1, 0, 0), (slope, 0, 1, 0), (0, 0, 0, 1)))
        with c.at(shear):
            with c.at(FRONT):
                for low, section in ((0.0, [(0, -0.15), (0.06, -0.16), (0.1, -0.13), (0.13, -0.09), (0.13, 0.09), (0.1, 0.13), (0.06, 0.16), (0, 0.15)]),
                                     (0.86, [(0, -0.07), (0.03, -0.12), (0.07, -0.145), (0.12, -0.14), (0.15, -0.09), (0.165, 0), (0.15, 0.09), (0.12, 0.14), (0.07, 0.145), (0.03, 0.12), (0, 0.07)])):
                    c.sweep("Ice" if low else "IceDark", [(-1, low), (1, low)], section)
                    # The underside of the rail shows from below.
                    if low:
                        with c.at(move(0, low, 0), turn(90, "X")):
                            c.fill("Ice", rect(-1, -0.07, 1, 0.07))
                for side in (0, 180):
                    with c.at(turn(side, "Y")):
                        for k in range(5):
                            x = -0.8 + 0.4 * k
                            c.sweep("Ice", pointed(0.2, 0.66, 0.86, 4, 0.6, x), ridge(0.07, 0.045), ends=True)
                            c.gem("Frost", [(x - 0.06, 0.74), (x, 0.665), (x + 0.06, 0.74), (x, 0.815)], 0.05)
            for k in range(5):
                with c.at(move(-0.8 + 0.4 * k, 0, 0.12)):
                    c.turned("IceDark" if k % 2 else "Ice", [(z * 1.06, r) for z, r in BALUSTER], 6, 0, (False, False))
            c.drift("Frost", -0.9, 0.35, -0.1, 1.02, 0.2, 0.05, 0.16)
        for k in range(6):
            x = -0.9 + 0.34 * k + c.random.uniform(-0.05, 0.05)
            c.icicle("Frost", x, -0.13, 0.94 + slope * x, c.random.uniform(0.1, 0.22), 0.026)
            c.icicle("Frost", x + 0.14, 0.13, 0.94 + slope * (x + 0.14), c.random.uniform(0.1, 0.22), 0.026)
    return make


def newel(c):
    hexed = lambda look, levels, ends=(False, False): c.loft(look, [[(*p, z) for p in chamfered(ngon(r), 0.03)] for z, r in levels], ends)
    hexed("IceDark", [(0, 0.34), (0.12, 0.34), (0.16, 0.31), (0.18, 0.28), (0.24, 0.25), (0.26, 0.23), (1.0, 0.23), (1.04, 0.25), (1.08, 0.32), (1.12, 0.35), (1.2, 0.35), (1.23, 0.32), (1.27, 0.24), (1.3, 0.2)], (False, True))
    for k in range(6):
        with c.at(turn(60 * k), move(0, -0.23 * math.cos(math.pi / 6)), FRONT):
            c.steps("Ice", pointed(0.085, 0.8, 0.94, 4, 0.33), [(0, 0), (0.012, 0.018), (0.03, 0.003)], "IceDark")
            with c.at(move(0, 0.58, 0.003)):
                c.rune(k * 2 + 1, 0.24, 0.014, weight=0.26)
        with c.at(turn(60 * k + 30), move(0, -0.225), FRONT):
            c.sweep("Ice", [(0, 0.26), (0, 1.02)], swell(0.08, 0.035), ends=False)
    c.icicles("Frost", -0.15, 0.15, -0.28, 1.1, 0.18, 0.11, 0.022)
    # The finial: a crown of ice leaves round a cut crystal that glows.
    c.cut("Rune", "Ice", (0, 0, 1.28), (0, 0, 1.94), 0.1)
    for k in range(6):
        with c.at(turn(60 * k + 30)):
            c.crystal("Ice", (0.1, 0, 1.26), (0.24, 0, 1.66 if k % 2 else 1.54), 0.055)
            c.crystal("Frost", (0.16, 0.04, 1.26), (0.29, 0.07, 1.4), 0.028)


main({
    "stair-hall": stair_hall, "stair-side": stair_side, "balustrade": balustrade(0.0), "balustrade-stair-hall": balustrade(0.4),
    "balustrade-stair-side": balustrade(0.6), "newel": newel,
})
