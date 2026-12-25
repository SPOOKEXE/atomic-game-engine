"""The wall pieces: bays of the throne room (5.5 x 11), bays of the hall (8 x 12), and what runs along them.

A bay's front face is y 0 and it is 0.8 thick behind that, open at the back. Bays stand side by side without a gap; a
pilaster of half its width on either end hides the joint. `wall-bay-b` and `wall-hall-b` are second designs for the long
runs. All of it is seen from 6 m and more, so beads and ornaments over head height are broad and few.
"""
import math
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from arch_lib import (FRONT, base_section, clip, cornice_section, grow, inset, main, move, ngon,
                      pointed, polar, rect, ridge, sway, swell, turn, walk)

THICK = 0.8


def shell(c, half, high, holes, look="IceDark", rough=0.035, step=0.62):
    """The front face round its holes and plain ends and top, on the front sheet."""
    c.fill(look, rect(-half, 0, half, high), holes, rough=rough, step=step)
    for x, side in ((-half, -90), (half, 90)):
        with c.at(move(x, 0, 0), turn(side, "Y")):
            c.fill(look, rect(0 if side == 90 else -THICK, 0, THICK if side == 90 else 0, high))
    with c.at(move(0, high, 0), turn(-90, "X")):
        c.fill(look, rect(-half, 0, half, THICK))


def framed(c, outline, depth, frame="Ice", field="IceDark", width=0.18, out=0.08, **facets):
    """A carved panel: one broad soft bead that falls in a slope to a hewn field."""
    w = width
    c.steps(frame, outline, [(0, 0), (w * 0.2, out * 0.7), (w * 0.43, out), (w * 0.57, out), (w * 0.8, out * 0.7), (w + depth * 0.5, -depth)], field, **facets)


def crocket(c, x, y, angle, long, base):
    """Three stout ice leaves that spring from a hood."""
    for lean, size in ((0, long), (38, long * 0.7), (-38, long * 0.7)):
        a = math.radians(angle + lean)
        c.crystal("Frost", (x, y, base), (x + size * math.cos(a), y + size * math.sin(a) + 0.06, base + 0.1), size * 0.26, 5)


def rosette(c, x, y, radius, style=0, glow=True, base=0.0):
    """A round carved wheel: one stout ring, a broad snowflake and six lit stones between its arms."""
    with c.at(move(x, y, base)):
        c.sweep("Ice", ngon(radius * 0.9, 24), swell(radius * 0.26, radius * 0.17), closed=True)
        c.star("Frost", radius * 0.76, radius * 0.13, style=style)
        for k in range(6 if glow else 0):
            with c.at(turn(60 * k), move(radius * 0.63, 0)):
                c.gem("Rune", ngon(radius * 0.075, 6), radius * 0.05, flat=0.4)


def pilasters(c, half, foot, high, width=0.3, out=0.1):
    """The half pilasters on both ends, set with long lozenges across the joint."""
    for side in (-1, 1):
        with c.at(grow(side, 1, 1)):
            outer, inner = half, half - width
            c.steps("IceDark", rect(inner, foot, outer, high), [(0, 0), (0, out)], None)
            c.fill("IceDark", rect(inner, foot, outer, high), z=out)
            c.sweep("Ice", [(inner, foot), (inner, high)], [(0.08, 0), (0.065, out * 0.8), (0.02, out + 0.05), (-0.03, out + 0.05), (-0.075, out * 0.9), (-0.075, out - 0.01)])
            count = round((high - foot) / 1.9)
            for n in range(count):
                # Half a stone: the next bay brings the other half.
                y = foot + (high - foot) * (n + 0.5) / count
                c.write("Ice", [(outer, y - 0.5, out), (outer, y + 0.5, out), (outer - 0.18, y, out), (outer, y, out + 0.1)], [(0, 3, 2), (2, 3, 1)], False)


def courses(c, half, foot, string, frieze, high, out=0.34, gap=0.0):
    """What runs along every bay at the same height: plinth, string course, frieze line and cornice. The low ones stop
    at a `gap` left for a door."""
    level = lambda y: [(-half, y), (half, y)]
    for run in ([(-half, 0), (-gap, 0)], [(gap, 0), (half, 0)]) if gap else ([(-half, 0), (half, 0)],):
        low = lambda y: [(x, y) for x, _ in run]
        c.sweep("IceDark", low(0), base_section(foot, 0.2), ends=bool(gap))
        # Sunk panels with lozenges along the foot, where a visitor walks past them.
        (x0, _), (x1, _) = run
        count = max(1, round((x1 - x0) / 1.4))
        for k in range(count):
            x, w = x0 + (x1 - x0) * (k + 0.5) / count, (x1 - x0) / count / 2 - 0.09
            c.steps("Ice", rect(x - w, foot * 0.1, x + w, foot * 0.46), [(0, 0.2), (0.02, 0.23), (0.05, 0.23), (0.075, 0.203)], "IceDark")
            c.gem("Ice", [(x - w * 0.7, foot * 0.28), (x, foot * 0.185), (x + w * 0.7, foot * 0.28), (x, foot * 0.375)], 0.05, 0.203)
        c.sweep("Ice", low(string), [(-0.16, 0), (-0.12, 0.09), (-0.02, 0.15), (0.06, 0.15), (0.13, 0.09), (0.15, 0)], ends=bool(gap))
    c.sweep("Ice", level(frieze), swell(0.24, 0.13), ends=False)
    c.sweep("IceDark", level(high - 0.75), cornice_section(0.75, out), ends=False)
    c.sweep("Ice", level(high - 0.8), swell(0.2, 0.13), ends=False)


def dentils(c, half, y, spacing, out=0.17):
    """Stout hexagon teeth under a cornice."""
    count = round(2 * half / spacing)
    for k in range(count):
        c.gem("Ice", ngon(spacing * 0.3, 6, 30, (-half + (k + 0.5) * 2 * half / count, y)), out, 0.0, 0.5)


def frieze(c, xs, y, wide, high, first):
    """Sunk panels between the frieze line and the cornice, each with one lit rune between two long stones."""
    for x in xs:
        framed(c, rect(x - wide, y - high, x + wide, y + high), 0.08, width=0.12, out=0.05)
        with c.at(move(x, y, -0.08)):
            c.rune(int(x * 3 + first), high * 1.25, 0.03, weight=0.28)
            for side in (-1, 1):
                middle, far = side * (wide * 0.5 + 0.03), wide * 0.26
                c.gem("Ice", [(middle - far, 0), (middle, -high * 0.42), (middle + far, 0), (middle, high * 0.42)], 0.08)


def bay_frost(c):
    """Icicles and snow on the ledges of a throne room bay."""
    c.icicles("Frost", -2.65, 2.65, -0.26, 10.72, 0.8, 0.3, 0.055)
    c.drift("Frost", -2.5, -0.6, -0.2, 1.2, 0.2, 0.06)
    c.drift("Frost", 0.9, 2.6, -0.2, 1.2, 0.2, 0.05)


def bay_body(c, holes):
    """What both bay designs share: the face round their panels, runes over it, and what runs along the room."""
    shell(c, 2.75, 11, [*holes, *[rect(x - 1.12, 9.0, x + 1.12, 9.96) for x in (-1.2, 1.2)]])
    frieze(c, (-1.2, 1.2), 9.48, 1.12, 0.48, 9)
    pilasters(c, 2.75, 1.2, 10.3)
    courses(c, 2.75, 1.2, 1.5, 8.76, 11)
    dentils(c, 2.75, 10.13, 0.61)


def wall_bay(c):
    """One tall arch with a wheel over two lancets, between two slim panels."""
    with c.at(FRONT):
        middle = pointed(1.2, 6.1, 8.1, 7, 1.85)
        sides = [pointed(0.42, 7.0, 7.7, 4, 1.85, x) for x in (-1.85, 1.85)]
        bay_body(c, [middle, *sides])
        framed(c, middle, 0.22, field="Ice", width=0.24, out=0.12, rough=0.035, step=0.55)
        with c.at(move(0, 0, -0.22)):
            rosette(c, 0, 6.3, 0.72)
            for x in (-0.42, 0.42):
                c.sweep("Ice", pointed(0.3, 4.5, 5.15, 4, 2.2, x), swell(0.15, 0.1))
                c.frond("Frost", [(x, 2.3), (x, 3.3), (x, 4.3)], 0.2, 0.0, 0.07, 5)
        for x, s in zip((-1.85, 1.85), sides):
            framed(c, s, 0.14, width=0.14, out=0.08, rough=0.02, step=0.4)
            with c.at(move(x, 0, -0.14)):
                for y in (2.95, 4.35, 5.75):
                    c.gem("Ice", [(0, y - 0.55), (0.16, y), (0, y + 0.55), (-0.16, y)], 0.11)
    bay_frost(c)


def wall_bay_b(c):
    """Two blind lancets with stacked stones under one great snowflake."""
    with c.at(FRONT):
        arch = pointed(2.2, 5.6, 8.5, 9, 1.85)
        bay_body(c, [arch])
        framed(c, arch, 0.2, field="Ice", width=0.26, out=0.13, rough=0.03, step=0.6)
        with c.at(move(0, 0, -0.2)):
            c.sweep("Ice", ngon(0.86, 24, 0, (0, 6.75)), swell(0.2, 0.14), closed=True)
            with c.at(move(0, 6.75, 0)):
                c.star("Frost", 0.74, 0.12, style=1, core="Rune")
            for x in (-0.95, 0.95):
                lancet = pointed(0.74, 4.7, 5.75, 6, 2.05, x)
                framed(c, lancet, -0.05, width=0.17, out=0.14, rough=0.015, step=0.5)
                for n in range(3):
                    y = 2.9 + 0.98 * n
                    c.gem("Ice", ngon(0.43, 6, 30, (x, y)), 0.17, 0.05, 0.42)
    bay_frost(c)


def tracery(c, glass, lead, x_half, spring, foot):
    """Two lancets and a snowflake wheel in ice, over a lattice of lead."""
    bar = ridge(0.17, 0.13)
    for x in (-x_half / 2, x_half / 2):
        light = pointed(x_half / 2 - 0.01, spring - 0.75, spring + 0.32, 6, foot, x)
        c.sweep("Ice", light, bar)
    centre = (0, spring + 0.95)
    c.sweep("Ice", ngon(0.62, 24, 0, centre), bar, closed=True)
    with c.at(move(*centre)):
        c.star("Ice", 0.58, 0.11)
    # Lead: lines at 60 degrees both ways, clipped to the glass.
    low, high = foot, max(p[1] for p in glass)
    gap = 0.76
    slope = math.sqrt(3)
    reach = high - low
    for direction in (1, -1):
        n = -int(reach / slope / gap) - 6
        while n * gap < 3 * x_half + reach / slope:
            x0 = n * gap - x_half
            p, q = (x0, low), (x0 + direction * reach / slope, high)
            for a, b in clip(p, q, glass, [ngon(0.6, 24, 0, centre)]):
                c.sweep("Silver", [a, b], [(-0.027, 0), (-0.014, 0.03), (0.014, 0.03), (0.027, 0)], ends=False, lift=lead)
            n += 1


def wall_window(c):
    half, foot = 2.75, 1.6
    with c.at(FRONT):
        hole = pointed(1.5 + 0.34, 5.5, 8.62, 9, foot - 0.18)
        opening = pointed(1.5, 5.5, 8.1, 9, foot)
        shell(c, half, 11, [hole, *[rect(1.55 * x - 0.8, 9.0, 1.55 * x + 0.8, 9.96) for x in (-1, 1)]])
        # The reveal falls back in three orders, each with its own bead.
        c.steps("Ice", hole, [(0, 0), (0.02, 0.1), (0.05, 0.14), (0.08, 0.14), (0.11, 0.08), (0.12, -0.1)])
        first = inset(hole, 0.12)
        c.steps("IceDark", first, [(0, -0.1), (0.09, -0.12), (0.11, -0.3)])
        second = inset(hole, 0.23)
        c.steps("Ice", second, [(0, -0.3), (0.03, -0.27), (0.07, -0.27), (0.11, -0.33), (0.11, -0.55)])
        glass = inset(hole, 0.3)
        c.fill("Glass", glass, z=-0.5, rough=0.012, step=0.55)
        with c.at(move(0, 0, -0.49)):
            tracery(c, opening, 0.0, 1.5, 5.75, foot)
            # Frost has grown up the panes from the corners.
            for x, y, lean, tall, reach in ((-1.4, 1.65, 0.3, 1.9, 0.34), (1.4, 1.65, -0.35, 1.5, 0.32), (0.12, 1.65, 0.3, 1.0, 0.24), (1.42, 4.1, -0.3, 1.1, 0.24), (-1.42, 4.4, 0.25, 0.9, 0.24)):
                c.frond("Frost", [(x, y), (x + lean * 0.35, y + tall * 0.4), (x + lean, y + tall)], reach, 0.0, 0.03, 6)
        # Slim shafts stand in the reveal under the spring of the arch.
        for x in (-1.63, 1.63):
            with c.at(move(x, 0, -0.17), turn(-90, "X")):
                c.turned("Ice", [(1.5, 0.12), (1.62, 0.12), (1.68, 0.07), (1.74, 0.09), (1.8, 0.055), (5.3, 0.05), (5.34, 0.075), (5.4, 0.08), (5.46, 0.055), (5.55, 0.07), (5.75, 0.13), (5.82, 0.13)], 8, 22.5, (True, True))
        hood = pointed(2.0, 5.5, 8.85, 10, 5.4)
        c.sweep("Ice", hood, [(-0.05, 0), (-0.05, 0.14), (0.0, 0.2), (0.07, 0.17), (0.09, 0.06), (0.09, 0)])
        # Ice crockets climb the hood to a finial.
        for (x, y), angle in walk(hood, 0.72, 0.25):
            if y > 5.6:
                crocket(c, x, y, angle - 90, 0.32, 0.09)
        with c.at(move(0, 9.02, 0.1)):
            c.star("Frost", 0.44, 0.1, core="Rune")
        for x in (-2.0, 2.0):
            with c.at(move(x, 5.36, 0)):
                c.steps("Ice", ngon(0.17, 6, 30), [(0, 0), (0.0, 0.18), (0.08, 0.27)], "Ice")
            for y in (2.35, 3.45, 4.55):
                c.gem("Ice", [(x * 1.075, y - 0.42), (x * 1.075 + 0.1, y), (x * 1.075, y + 0.42), (x * 1.075 - 0.1, y)], 0.09)
        frieze(c, (-1.55, 1.55), 9.48, 0.8, 0.48, 7)
        pilasters(c, half, 1.2, 10.3)
        courses(c, half, 1.2, 1.32, 10.2, 11)
        # A sill that throws snow off, with a run of runes under it.
        c.sweep("Ice", [(-1.98, foot - 0.12), (1.98, foot - 0.12)], [(-0.1, 0), (-0.08, 0.16), (-0.03, 0.26), (0.05, 0.27), (0.12, 0.05), (0.12, -0.3)])
    c.icicles("Frost", -2.65, 2.65, -0.26, 10.72, 0.8, 0.3, 0.055)
    c.icicles("Frost", -1.9, 1.9, -0.25, foot - 0.2, 0.36, 0.24, 0.036)
    c.drift("Frost", -1.5, 1.45, -0.2, foot - 0.02, 0.6, 0.1)
    for x in (-1.38, 1.36):
        c.cluster("Frost", (x, 0.12, foot), 4, 0.4, 0.1, 0.4, 0.15)


def hall_frame(c, half, middle, gap=0.0, second=False):
    """What the hall bays share round their arch. The `second` design has other stones in its side panels."""
    sides = [pointed(0.55, 7.9, 8.8, 5, 1.95, x) for x in (-3.0, 3.0)]
    roundels = [ngon(0.52, 6, 30, (x, 9.5)) for x in (-2.35, 2.35)]
    spots = (-1.85, 1.85)
    shell(c, half, 12, [middle, *sides, *roundels, *[rect(x - 1.6, 10.42, x + 1.6, 11.02) for x in spots]])
    for x, s in zip((-3.0, 3.0), sides):
        framed(c, s, 0.16, width=0.18, out=0.1, rough=0.022, step=0.45)
        with c.at(move(x, 0, -0.16)):
            for n in range(4):
                y = 2.95 + 1.3 * n
                if second:
                    c.gem("Ice", ngon(0.27, 6, 30, (0, y)), 0.13, 0.0, 0.4)
                    if n < 3:
                        c.gem("Ice", [(0, y + 0.39), (0.12, y + 0.65), (0, y + 0.91), (-0.12, y + 0.65)], 0.09)
                else:
                    c.gem("Ice", [(0, y - 0.55), (0.22, y), (0, y + 0.55), (-0.22, y)], 0.14)
            with c.at(move(0, 8.0, 0)):
                c.star("Frost", 0.27, 0.08)
    for x, r in zip((-2.35, 2.35), roundels):
        framed(c, r, 0.12, width=0.14, out=0.08, rough=0.01, step=0.3)
        with c.at(move(x, 9.5, -0.12)):
            c.star("Ice", 0.36, 0.1, style=1)
    frieze(c, spots, 10.72, 1.6, 0.3, 20)
    pilasters(c, half, 1.3, 11.3, 0.36, 0.13)
    courses(c, half, 1.3, 1.62, 10.22, 12, 0.4, gap)
    hood = pointed(2.24, 5.2, 9.05, 9, 5.0)
    c.sweep("Ice", hood, [(-0.1, 0), (-0.08, 0.15), (-0.02, 0.22), (0.05, 0.22), (0.11, 0.14), (0.13, 0)])
    for x in (-2.24, 2.24):
        c.gem("Ice", ngon(0.22, 6, 30, (x, 4.94)), 0.32, 0.0, 0.5)
    for (x, y), angle in walk(hood, 0.9, 0.3):
        if y > 5.4:
            crocket(c, x, y, angle - 90, 0.4, 0.1)
    with c.at(move(0, 9.2, 0.12)):
        c.star("Frost", 0.52, 0.12, core="Rune")


def hall_ice(c, half):
    """Icicles and snow on the ledges of a hall bay."""
    c.icicles("Frost", -half + 0.1, half - 0.1, -0.32, 11.72, 0.9, 0.34, 0.062)
    c.drift("Frost", -3.7, -2.0, -0.2, 1.3, 0.2, 0.07)
    c.drift("Frost", 2.2, 3.8, -0.2, 1.3, 0.2, 0.06)


def hall_arch(c, middle):
    """The three orders of the blind arch, each a broad step. Returns the outline of the field 0.4 behind the face."""
    c.steps("Ice", middle, [(0, 0), (0.03, 0.1), (0.08, 0.14), (0.12, 0.14), (0.17, 0.08), (0.2, -0.12)])
    c.steps("IceDark", inset(middle, 0.2), [(0, -0.12), (0.1, -0.14), (0.12, -0.3)])
    c.steps("Ice", inset(middle, 0.32), [(0, -0.3), (0.05, -0.25), (0.1, -0.25), (0.16, -0.4)])
    return inset(middle, 0.48)


def wall_hall(c):
    """A deep niche with a crystal that has grown in it, runes beside it and a wheel over it."""
    half = 4.0
    middle = pointed(2.0, 5.2, 8.66, 9, 1.75)
    with c.at(FRONT):
        hall_frame(c, half, middle)
        field = hall_arch(c, middle)
        niche = pointed(0.74, 4.3, 5.4, 6, 2.3)
        c.fill("Ice", field, [niche], z=-0.4, rough=0.03, step=0.55)
        with c.at(move(0, 0, -0.4)):
            c.steps("Ice", niche, [(0, 0), (0.03, 0.09), (0.07, 0.13), (0.11, 0.13), (0.16, -0.05)])
            c.steps("IceDark", inset(niche, 0.16), [(0, -0.05), (0.05, -0.24), (0.15, -0.34)], "IceDark", rough=0.02, step=0.3)
            c.sweep("Ice", [(-0.9, 2.2), (0.9, 2.2)], [(-0.18, 0), (-0.12, 0.12), (-0.04, 0.22), (0.05, 0.22), (0.09, 0.18), (0.09, -0.3)])
            for x in (-1.17, 1.17):
                for n in range(3):
                    with c.at(move(x, 2.85 + 1.05 * n)):
                        c.rune(n * 5 + (2 if x > 0 else 0), 0.62, 0.04, weight=0.28)
            rosette(c, 0, 6.45, 0.88)
    with c.at(move(0, 0.42, 2.28)):
        c.cluster("Rune", (0, 0.02, 0), 5, 1.15, 0.2, 0.3, 0.09)
        c.cluster("Frost", (-0.2, -0.05, 0), 4, 0.5, 0.2, 0.5, 0.12)
        c.cluster("Frost", (0.24, -0.04, 0), 4, 0.42, 0.18, 0.5, 0.12)
    hall_ice(c, half)


def wall_hall_b(c):
    """A frozen fountain in relief: long crystals that spread from one foot under a great snowflake."""
    half = 4.0
    middle = pointed(2.0, 5.2, 8.66, 9, 1.75)
    with c.at(FRONT):
        hall_frame(c, half, middle, second=True)
        field = hall_arch(c, middle)
        c.fill("IceDark", field, z=-0.4, rough=0.03, step=0.55)
        with c.at(move(0, 0, -0.4)):
            # The longest stand in front, so every shorter one goes under its neighbour.
            for lean, long, wide in ((0, 3.4, 0.66), (13, 2.95, 0.6), (27, 2.45, 0.54), (43, 1.95, 0.48), (62, 1.5, 0.42)):
                for side in (1, -1) if lean else (1,):
                    x, y = polar(1, 90 - side * lean)
                    c.blade("Ice", (x * 0.1, 2.35 + y * 0.1), (x * long, 2.35 + y * long), wide, 0.3 - lean * 0.0025, 0.0, 0.62, 0.3)
            c.sweep("Ice", [(-1.45, 2.32), (1.45, 2.32)], [(-0.14, 0), (-0.1, 0.2), (-0.02, 0.32), (0.06, 0.32), (0.13, 0.22), (0.16, 0)])
            for x in (-1.12, 1.12):
                with c.at(move(x, 5.15)):
                    c.rune(4 if x > 0 else 7, 0.62, 0.04, weight=0.28)
            with c.at(move(0, 6.75)):
                c.sweep("Ice", ngon(0.86, 24), swell(0.2, 0.14), closed=True)
                c.star("Frost", 0.74, 0.13, style=2, core="Rune")
    hall_ice(c, half)


def wall_door_side(c):
    half = 4.0
    middle = pointed(2.0, 5.2, 8.66, 10, 0.0)
    with c.at(FRONT):
        hall_frame(c, half, middle, 2.0)
        c.steps("Ice", middle, [(0, 0), (0.0, 0.18), (0.05, 0.26), (0.12, 0.26), (0.17, 0.18), (0.18, -0.12)])
        c.steps("IceDark", inset(middle, 0.18), [(0, -0.12), (0.12, -0.14), (0.14, -0.32)])
        c.steps("Ice", inset(middle, 0.32), [(0, -0.32), (0.03, -0.27), (0.09, -0.27), (0.14, -0.5)])
        whole = pointed(1.54, 5.2, 7.9, 8, 0.03)
        with c.at(move(0, 0, -0.5)):
            for side in (-1, 1):
                with c.at(grow(side, 1, 1)):
                    leaf = [(0.02, 0.05), *whole[: len(whole) // 2], (0.02, 7.86)]
                    c.steps("Ice", leaf, [(0, 0), (0, 0.12), (0.03, 0.15), (0.17, 0.15), (0.25, 0.05)], "Ice", rough=0.02, step=0.4)
                    for y in (1.1, 2.6, 5.1):
                        c.stroke("Silver", (1.5, y), (0.5, y), 0.16, 0.05, 0.13, 0.12)
                        with c.at(move(0.42, y, 0.13)):
                            c.star("Silver", 0.27, 0.06, start=0)
                        for x in (1.35, 1.05, 0.75):
                            c.steps("Silver", ngon(0.045, 6, 0, (x, y)), [(0, 0.17), (0.02, 0.21)], "Silver")
                    c.sweep("Ice", [(0.24, 3.85), (1.3, 3.85)], swell(0.2, 0.12), lift=0.04)
                    for n in range(3):
                        with c.at(move(0.78, 1.85, 0.05) if n == 0 else move(0.78, (3.25, 4.45)[n - 1], 0.05)):
                            c.rune(n * 5 + (3 if side > 0 else 1), 0.56, 0.04, weight=0.26)
                    with c.at(move(0.17, 2.1, 0.15)):
                        c.block("Silver", (-0.035, -0.45, 0.05), (0.035, 0.45, 0.11), 0.015)
                        for y in (-0.36, 0.36):
                            c.block("Silver", (-0.05, y - 0.05, 0), (0.05, y + 0.05, 0.08), 0.015)
            with c.at(move(0, 6.45, 0.06)):
                c.sweep("Silver", ngon(0.62, 24), swell(0.15, 0.1), closed=True)
                c.star("Rune", 0.5, 0.08, start=0, core="Silver")
        # A threshold of worn ice.
        c.sweep("Ice", [(-1.75, 0), (1.75, 0)], [(0, 0.02), (0.06, 0.0), (0.09, -0.06), (0.09, -0.5), (0, -0.5)])
    hall_ice(c, half)


def buttress(c):
    # Three stages, each narrower and shallower, with sloping weatherings and a pinnacle.
    stages = ((0.0, 3.6, 0.72, 1.5), (3.6, 7.0, 0.58, 1.05), (7.0, 9.6, 0.44, 0.65))
    for k, (z0, z1, half, deep) in enumerate(stages):
        after = stages[k + 1] if k < 2 else (0, 0, 0.3, 0.42)
        ring = lambda w, d, z, cut=0.05: [(-w, 0, z), (-w, -d + cut, z), (-w + cut, -d, z), (w - cut, -d, z), (w, -d + cut, z), (w, 0, z)]
        c.loft("IceDark", [ring(half, deep, z0), ring(half, deep, z1 - 0.02), ring(half + 0.09, deep + 0.09, z1 + 0.06), ring(half + 0.09, deep + 0.09, z1 + 0.14), ring(after[2], after[3], z1 + 0.62)], (False, k == 2))
        c.loft("Ice", [ring(half + 0.05, deep + 0.05, z1 - 0.2), ring(half + 0.08, deep + 0.08, z1 - 0.13), ring(half + 0.05, deep + 0.05, z1 - 0.06)], (True, True))
        with c.at(move(0, -deep, 0), FRONT):
            low = z0 + (1.0 if k == 0 else 0.75)
            panel = pointed(half - 0.16, z1 - 0.95, z1 - 0.4, 5, low)
            c.steps("Ice", panel, [(0, 0), (0.03, 0.06), (0.07, 0.06), (0.12, 0.005)], "IceDark")
            with c.at(move(0, z1 - 1.0, 0.005)):
                c.star("Frost", half * 0.42, 0.07)
            if k == 1:
                for n in range(2):
                    with c.at(move(0, low + 0.42 + 0.6 * n, 0.005)):
                        c.rune(k * 4 + n * 5, 0.46, 0.03, weight=0.28)
            else:
                c.frond("Frost", sway(0, low + 0.1, z1 - 1.45, half * 0.1), half * 0.36, 0.005, 0.07, 5)
        for s in (-1, 1):
            with c.at(grow(s, 1, 1), move(half, -deep * 0.5, 0), turn(90), FRONT):
                w = deep * 0.5 - 0.17
                if w > 0.2:
                    c.steps("Ice", pointed(w, z1 - 1.1, z1 - 0.45, 5, z0 + 1.0), [(0, 0), (0, 0.03), (0.03, 0.05), (0.06, 0.03), (0.08, 0.005)], "IceDark")
        c.icicles("Frost", -half, half, -deep - 0.06, z1 + 0.02, 0.45, 0.24, 0.045)
        c.drift("Frost", -half * 0.9, half * 0.8, -deep - 0.02, z1 + 0.16, 0.3, 0.14)
    ring = lambda w, d, z, cut=0.06: [(-w, 0, z), (-w, -d + cut, z), (-w + cut, -d, z), (w - cut, -d, z), (w, -d + cut, z), (w, 0, z)]
    c.loft("IceDark", [ring(0.82, 1.62, 0), ring(0.82, 1.62, 0.5), ring(0.79, 1.58, 0.58), ring(0.76, 1.54, 0.72), ring(0.72, 1.5, 0.8)], (False, False))
    with c.at(move(0, -0.24, 0)):
        c.turned("Ice", [(10.15, 0.26), (10.3, 0.28), (10.36, 0.2), (10.5, 0.18), (11.2, 0.0)], 6)


def cornice(c):
    half = 2.75
    with c.at(FRONT):
        c.sweep("IceDark", [(-half, 0), (half, 0)], cornice_section(0.7, 0.45), ends=True)
        c.sweep("Ice", [(-half, -0.02), (half, -0.02)], swell(0.2, 0.15), ends=False)
        with c.at(move(0, 0.16, 0)):
            dentils(c, half, 0.0, 0.55, 0.26)
        for k in range(5):
            x = -half + (k + 0.5) * 1.1
            c.gem("Ice", [(x - 0.42, 0.505), (x, 0.435), (x + 0.42, 0.505), (x, 0.575)], 0.05, 0.45)
    c.icicles("Frost", -half + 0.1, half - 0.1, -0.34, 0.42, 0.8, 0.3, 0.055)
    c.drift("Frost", -half + 0.1, -0.3, -0.3, 0.68, 0.3, 0.12)
    c.drift("Frost", 0.2, half - 0.1, -0.3, 0.68, 0.3, 0.1)


def plinth(c):
    half = 2.75
    with c.at(FRONT):
        c.sweep("IceDark", [(-half, 0), (half, 0)], base_section(1.0, 0.4), ends=True)
        c.sweep("Ice", [(-half, 1.0), (half, 1.0)], swell(0.2, 0.15), ends=False)
        for k in range(5):
            x = -half + (k + 0.5) * 1.1
            c.steps("Ice", rect(x - 0.46, 0.1, x + 0.46, 0.44), [(0, 0.4), (0, 0.425), (0.03, 0.43), (0.06, 0.402)], "IceDark")
            with c.at(move(x, 0.27, 0.402)):
                c.steps("Ice", [(-0.3, 0), (0, -0.09), (0.3, 0), (0, 0.09)], [(0, 0), (0.05, 0.04)], "Ice")
    c.drift("Frost", -half + 0.1, 0.8, -0.38, 0.5, 0.18, 0.05)
    c.cluster("Ice", (-1.9, -0.42, 0), 6, 0.55, 0.22, 0.5, 0.14)
    c.cluster("Ice", (2.2, -0.42, 0), 4, 0.4, 0.16, 0.5, 0.14)


def icicle_row(longest, groups):
    def make(c):
        c.drift("Frost", -1.0, 1.0, -0.1, -0.05, 0.2, 0.05)
        c.icicles("Ice", -0.95, 0.95, 0.0, -0.02, longest, 0.12, 0.04)
        for x, long in groups:
            c.icicle("Ice", x, 0.0, -0.01, long, 0.075, 6)
            for side in (-1, 1):
                c.icicle("Ice", x + side * 0.085, 0.02, -0.01, long * 0.55, 0.05, 5)
    return make


main({
    "wall-bay": wall_bay, "wall-bay-b": wall_bay_b, "wall-window": wall_window, "wall-hall": wall_hall, "wall-hall-b": wall_hall_b,
    "wall-door-side": wall_door_side, "buttress": buttress,
    "cornice": cornice, "plinth": plinth, "icicle-row-a": icicle_row(0.5, ((-0.55, 1.0), (0.35, 0.8))),
    "icicle-row-b": icicle_row(0.75, ((-0.2, 1.5), (0.6, 1.1), (-0.75, 0.6))),
})
