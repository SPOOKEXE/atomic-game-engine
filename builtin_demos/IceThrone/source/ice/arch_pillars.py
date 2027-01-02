"""The hexagonal pillars: `pillar` for the throne room walls, `pillar-short` with a glowing heart, and `pillar-hall`,
`pillar-hall-b`, `pillar-hall-c`, one body with three ornaments that stand in turn along the hall.

They are seen from 6 m and more, so what is over a visitor's head is cut broad; fine work stays below 2.4 m.
"""
import math
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from arch_lib import FRONT, chamfered, inset, main, move, ngon, pointed, polar, rect, ridge, roll, sway, swell, turn

FLAT = math.cos(math.pi / 6)  # a hexagon's middle to its side, for a corner radius of 1


def sides(carver, radius):
    """The sheet of each side of an upright hexagon in turn, its foot at sheet y 0."""
    for k in range(6):
        with carver.at(turn(60 * k), move(0, -radius * FLAT), FRONT):
            yield k


# Wraps the corner between two sides of a hexagon, on a sheet turned half way between them.
BEAD = [(-0.1, -0.07), (-0.092, -0.01), (-0.062, 0.045), (-0.02, 0.07), (0.02, 0.07), (0.062, 0.045), (0.092, -0.01), (0.1, -0.07)]


def hexed(carver, look, levels, cut=0.05, ends=(False, False)):
    """An upright hexagon with cut corners through (z, corner radius) levels."""
    carver.loft(look, [[(*p, z) for p in chamfered(ngon(r), min(cut, r * 0.2))] for z, r in levels], ends)


def pillar(c):
    # Foot: a wide step, a hollow, and a carved drum.
    hexed(c, "IceDark", [(0, 0.94), (0.2, 0.94), (0.27, 0.86), (0.4, 0.86), (0.5, 0.76), (0.62, 0.72), (0.76, 0.68)])
    hexed(c, "Ice", [(1.5, 0.66), (1.56, 0.74), (1.64, 0.77), (1.72, 0.74), (1.8, 0.63), (1.9, 0.5)], ends=(False, True))
    for k in sides(c, 0.68):
        w = 0.34 - 0.025
        outline = rect(-w, 0.75, w, 1.53)
        panel = inset(outline, 0.06)
        c.fill("Ice", outline, [panel])
        c.steps("Ice", panel, [(0, 0), (0.05, -0.05)], "IceDark", rough=0.008, step=0.16)
        with c.at(move(0, 1.14, -0.05)):
            c.star("Frost", 0.23, 0.06, style=k % 2)
        with c.at(move(-0.34, 0, 0), turn(-30, "Y")):
            c.sweep("Ice", [(0, 0.75), (0, 1.53)], [(a * 0.7, b * 0.7) for a, b in BEAD], ends=False)
    # Shaft: a dark core, six round shafts on its corners, runes low on the sides.
    core = 0.47
    hexed(c, "IceDark", [(1.84, core), (9.5, core)], cut=0.08)
    for k in range(6):
        x, y = polar(core + 0.03, 60 * k)
        with c.at(move(x, y)):
            c.turned("Ice", [(1.7, 0.2), (1.92, 0.2), (2.06, 0.13), (5.22, 0.122), (5.32, 0.17), (5.5, 0.17), (5.6, 0.12), (8.85, 0.115),
                             (8.94, 0.155), (9.06, 0.155), (9.14, 0.13), (9.5, 0.24)], 8, 22.5, (False, False))
    for k in sides(c, core):
        c.sweep("Ice", [(0, 6.0), (0, 8.6)], ridge(0.13, 0.07))
        # Runes on every other side only: a turn of 60 degrees shows the carved ones.
        if k % 2 == 0:
            for n in range(3):
                with c.at(move(0, 2.62 + 0.86 * n, 0.002)):
                    c.rune(k * 5 + n * 5, 0.5, 0.025, weight=0.3)
        else:
            c.frond("Frost", sway(0, 2.15, 4.75, 0.04, 6), 0.17, 0.002, 0.06, 6)
        # Where two shafts meet the capital, a small pointed arch joins them.
        c.sweep("Ice", pointed(0.15, 8.7, 9.2, 3, 8.6), swell(0.11, 0.08))
    # Capital: a bell that opens to a hexagonal slab, long ice leaves on its corners, a snowflake on every side.
    hexed(c, "Ice", [(9.4, 0.54), (9.5, 0.63), (9.62, 0.63), (9.72, 0.57), (10.0, 0.62), (10.24, 0.74), (10.42, 0.9)], cut=0.06)
    hexed(c, "IceDark", [(10.42, 0.86), (10.46, 0.99), (10.64, 0.99), (10.74, 0.93), (10.82, 1.08), (11.0, 1.08)], ends=(True, True))
    for k in range(6):
        with c.at(turn(60 * k)):
            for lean, foot, tall in ((0.0, 9.6, 1.0), (30.0, 9.6, 0.66)):
                with c.at(turn(lean)):
                    r = 0.55 if lean == 0 else 0.5
                    leaf = [(r, 0, foot), (r + 0.09, 0, foot + tall * 0.35), (r + 0.2, 0, foot + tall * 0.7), (r + 0.4, 0, foot + tall * 0.9), (r + 0.5, 0, foot + tall * 0.8)]
                    c.tube("Frost", leaf, [0.05, 0.11, 0.12, 0.08, 0.0], 4)
            c.icicles("Frost", -0.42, 0.42, -1.0 * FLAT, 10.46, 0.42, 0.2, 0.04)
    # Crystals that have grown at the foot.
    for angle, count in ((250, 6), (20, 4), (140, 6), (310, 3)):
        x, y = polar(0.86, angle)
        c.cluster("Ice", (x, y, -0.04), count, 0.62, 0.16, 0.45, 0.14)


def pillar_short(c):
    hexed(c, "IceDark", [(0, 0.86), (0.14, 0.86), (0.18, 0.82), (0.2, 0.78), (0.3, 0.78), (0.34, 0.75), (0.4, 0.68)], ends=(False, True))
    hexed(c, "IceDark", [(2.72, 0.66), (2.78, 0.76), (2.82, 0.8), (2.94, 0.8), (2.98, 0.77), (3.02, 0.62), (3.06, 0.6)], ends=(True, False))
    # The lid is a low cut crystal with a snowflake let into it.
    c.loft("Ice", [[(*p, z) for p in ngon(r, 6, s)] for z, r, s in ((3.06, 0.6, 0), (3.13, 0.46, 0), (3.15, 0.42, 0))], (False, True))
    with c.at(move(0, 0, 3.15)):
        c.star("Rune", 0.38, 0.04)
    # The clear body, cut to facets, over a glowing heart of crystals.
    levels = [(0.4, 0.6), (0.62, 0.64), (1.5, 0.61), (2.5, 0.64), (2.72, 0.6)]
    hexed(c, "IceClear", levels, cut=0.09)
    # One slim bright crystal among larger ones of plain ice, so the heart glows and does not glare.
    c.crystal("Rune", (0.02, 0, 0.42), (-0.04, 0.03, 2.35), 0.07)
    for k in range(5):
        a = 72 * k + 20
        far, tall = 0.2 + 0.05 * (k % 2), (1.55, 1.1, 1.35, 0.9, 1.2)[k]
        c.crystal("Ice", (*polar(far, a), 0.41), (*polar(far + 0.12, a + 14), 0.42 + tall), 0.085 + 0.02 * (k % 2))
        c.crystal("Rune", (*polar(0.3, a + 36), 0.41), (*polar(0.38, a + 40), 0.72 + 0.12 * (k % 3)), 0.03)
    for k in range(4):
        a = 90 * k + 50
        c.crystal("Ice" if k % 2 else "Rune", (*polar(0.24, a), 2.71), (*polar(0.18, a + 30), 2.0 - 0.18 * (k % 3)), 0.07 if k % 2 else 0.035)
    # Dark ribs on the corners and a silver belt hold the crystal.
    for k in range(6):
        with c.at(turn(60 * k + 30), move(0, -0.62), FRONT):
            c.sweep("Ice", [(0, 0.38), (0, 2.76)], [(-0.075, -0.05), (-0.07, 0.03), (-0.03, 0.06), (0.03, 0.06), (0.07, 0.03), (0.075, -0.05)])
            for z in (0.62, 2.5):
                c.steps("Silver", ngon(0.1, 6, 30, (0, z)), [(0, 0.0), (0, 0.075), (0.03, 0.1)], "Silver")
    for k in sides(c, 0.64):
        for z in (0.5, 2.62):
            c.sweep("Ice", [(-0.29, z), (0.29, z)], roll(0.14, 0.05))
        with c.at(move(0, 1.56, 0.0)):
            c.star("Frost", 0.27, 0.05)
    for k in range(6):
        with c.at(turn(60 * k)):
            c.icicles("Frost", -0.34, 0.34, -0.8 * FLAT, 2.84, 0.3, 0.17, 0.036)
    for angle, count in ((230, 7), (330, 4), (90, 6), (160, 3)):
        x, y = polar(0.8, angle)
        c.cluster("Ice", (x, y, -0.04), count, 0.55, 0.17, 0.5, 0.15)


HALL, HALF = 0.8, 0.4  # the hall pillar's corner radius, and half of a side


def belt(c, z, height, out):
    """A soft ring round the shaft."""
    hexed(c, "Ice", [(z + a, (HALL * FLAT + b) / FLAT) for a, b in swell(height, out)])


def recess(c, outline, depth):
    """A sunk panel: one broad bevel that catches the light, and a dark field."""
    c.steps("Ice", outline, [(0, 0), (0.075, -depth)], "IceDark", rough=0.012, step=0.32)


def runed(c, tall):
    """First ornament: runes on every other side, a broad frond on the rest."""
    for k in sides(c, HALL):
        recess(c, tall, 0.09)
        if k % 2 == 0:
            for n in range(3):
                with c.at(move(0, 3.3 + 1.12 * n, -0.088)):
                    c.rune(k * 7 + n * 5 + 1, 0.66, 0.04, weight=0.28)
                    if n < 2:
                        c.gem("Ice", [(-0.1, 0.56), (0, 0.45), (0.1, 0.56), (0, 0.67)], 0.06)
        else:
            c.frond("Frost", sway(0, 2.75, 5.25, 0.05, 6), 0.22, -0.088, 0.08, 6)
            with c.at(move(0, 5.95, -0.088)):
                c.star("Frost", 0.2, 0.06, 0)


def jewelled(c, tall):
    """Second ornament: long cut stones over one another, with a lit one at the middle of every other side."""
    for k in sides(c, HALL):
        recess(c, tall, 0.09)
        for n in range(4):
            y = 3.1 + 0.88 * n
            lit = k % 2 == 0 and n == 1
            c.gem("Rune" if lit else "Ice", [(0, y - 0.4), (0.17, y - 0.12), (0.17, y + 0.12), (0, y + 0.4), (-0.17, y + 0.12), (-0.17, y - 0.12)], 0.05 if lit else 0.12, -0.088, 0.3 if lit else 0.0)


def wound(c, tall):
    """Third ornament: two broad bands wind up a plain shaft, with a snowflake in every opening."""
    first, last, count = 2.48, 6.82, 10
    rise = (last - first) / count
    for strand in range(2):
        rings = []
        for n in range(count + 1):
            across, along = polar(1, 60 * (n + 3 * strand))
            rings.append([(across * (HALL + b / FLAT), along * (HALL + b / FLAT), first + rise * n + a * 1.14) for a, b in swell(0.26, 0.11)])
        c.loft("Ice", rings)
    # Side k lies between the corners at 60 (k - 2) and 60 (k - 1) degrees; the strands cross its middle half a rise higher.
    for k in sides(c, HALL):
        for n in range(4):
            y = first + rise * ((k - 2) % 3 + 0.5 + 3 * n + 1.5)
            if first + 0.45 < y < last - 0.45:
                with c.at(move(0, y, 0)):
                    c.star("Frost", 0.24, 0.07, 0, core="Rune")


def pillar_hall(ornament):
    def make(c):
        hexed(c, "IceDark", [(0, 1.06), (0.3, 1.06), (0.38, 0.97), (0.56, 0.97), (0.7, 0.86), (0.82, 0.82)])
        w = HALF
        lower = inset(rect(-w, 0.82, w, 2.3), 0.12)
        tall = pointed(w - 0.12, 6.0, 6.6, 4, 2.66)
        upper = pointed(w - 0.12, 8.9, 9.6, 4, 7.08)
        plain = ornament is wound
        for k in sides(c, HALL):
            c.fill("IceDark", rect(-w, 0.8, w, 10.2), [lower, upper] if plain else [lower, tall, upper])
            # The foot is walked past: this panel keeps its fine snowflake.
            recess(c, lower, 0.07)
            with c.at(move(0, 1.56, -0.07)):
                c.flake("Ice", 0.27, 0.07, style=(k + 1) % 2, start=30)
            recess(c, upper, 0.08)
            c.blade("Ice", (0, 7.2), (0, 9.2), 0.2, 0.09, -0.08, 0.2, 0.5)
            # The corner bead belongs to the side on its right, so each corner has one.
            with c.at(move(w, 0, 0), turn(30, "Y")):
                for y0, y1 in ((0.8, 2.46), (6.84, 10.3)) if plain else ((0.8, 10.3),):
                    c.sweep("Ice", [(0, y0), (0, y1)], BEAD, ends=False)
        ornament(c, tall)
        for z, h, out in ((2.46, 0.32, 0.12), (6.84, 0.32, 0.12), (9.95, 0.3, 0.12)):
            belt(c, z, h, out)
        hexed(c, "IceDark", [(10.1, 0.8), (10.4, 0.82), (10.8, 0.92), (11.1, 1.1)], cut=0.06)
        hexed(c, "Ice", [(11.08, 1.04), (11.14, 1.19), (11.3, 1.19), (11.36, 1.12)], ends=(True, False))
        hexed(c, "IceDark", [(11.34, 1.12), (11.42, 1.12), (11.58, 1.28), (12.0, 1.28)], ends=(False, True))
        for k in sides(c, 1.28):
            c.gem("Ice", [(-0.42, 11.79), (0, 11.66), (0.42, 11.79), (0, 11.92)], 0.06)
        for k in range(6):
            with c.at(turn(60 * k)):
                for lean, tall_leaf, r in ((0.0, 1.1, 0.82), (30.0, 0.8, 0.74)):
                    with c.at(turn(lean)):
                        leaf = [(r - 0.02, 0, 10.15), (r + 0.09, 0, 10.15 + tall_leaf * 0.4), (r + 0.2, 0, 10.15 + tall_leaf * 0.75), (r + 0.4, 0, 10.15 + tall_leaf * 0.92), (r + 0.52, 0, 10.15 + tall_leaf * 0.8)]
                        c.tube("Ice", leaf, [0.06, 0.13, 0.14, 0.09, 0.0], 4)
                c.icicles("Frost", -0.5, 0.5, -1.2 * FLAT, 11.14, 0.5, 0.26, 0.05)
        for angle, count in ((270, 6), (30, 6), (150, 4), (205, 3)):
            x, y = polar(0.98, angle)
            c.cluster("Ice", (x, y, -0.04), count, 0.7, 0.18, 0.45, 0.14)
    return make


main({"pillar": pillar, "pillar-short": pillar_short, "pillar-hall": pillar_hall(runed), "pillar-hall-b": pillar_hall(jewelled), "pillar-hall-c": pillar_hall(wound)})
