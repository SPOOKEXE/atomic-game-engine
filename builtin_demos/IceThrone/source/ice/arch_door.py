"""The great doorway between the two rooms and its two leaves of runic ice: `doorway`, `door-left`, `door-right`.

The opening is 6 wide and 9 to the point. In the wall (y -1 to 1, the hall to the south at -Y) the throat ends in a rebate
at y -0.5; the leaves hang in it with their hinges at (-3, -0.7) and (3, -0.7) and open to the south. The left leaf is the
west one, on the left of a visitor who walks north.
"""
import math
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from arch_lib import (FRONT, arc, clip, cornice_section, grow, inset, main, move, ngon, pointed, polar,
                      rect, ridge, sway, swell, turn, walk)

HALF, TOP = 3.0, 9.0
SPRING = TOP - math.sqrt(3) * HALF  # each side of the arch is struck from the other's foot
GAP = 0.012
FRAME, FIELD, DISC = 0.14, 0.02, 0.195  # how far each layer stands off the middle of a leaf
WELL = 0.147  # the floor of the rune circle, just over the frame it covers
CENTRE = 4.0  # height of the rune circle


def leaf_outline():
    """The right half of the arch, a little small so the leaves swing free."""
    radius = 2 * HALF - 0.02
    last = math.acos((HALF + GAP) / radius)
    curve = [(-HALF + radius * math.cos(last * k / 12), SPRING + radius * math.sin(last * k / 12)) for k in range(13) if k != 11]
    # The point left out stands so near the tip that the panel's inset would fold there.
    return [(GAP, 0.03), (curve[0][0], 0.03), *curve]


def spiral(x, y, radius, start, turns, way=1, steps=14):
    """A curl that tightens to its middle."""
    return [(x + radius * (1 - 0.82 * k / steps) * math.cos(math.radians(start) + way * math.tau * turns * k / steps),
             y + radius * (1 - 0.82 * k / steps) * math.sin(math.radians(start) + way * math.tau * turns * k / steps)) for k in range(steps + 1)]


def strap(c, y, x0, x1, wide=0.27, curls=True):
    """A silver hinge strap from the hinge side x0 to its point at x1, riveted, with curls and a star at the end."""
    long = x0 - x1
    shape = [(x0, y - wide / 2), (x0, y + wide / 2), (x1 + long * 0.55, y + wide * 0.36), (x1 + long * 0.5, y + wide * 0.52), (x1 + long * 0.45, y + wide * 0.34), (x1, y + wide * 0.2),
             (x1, y - wide * 0.2), (x1 + long * 0.45, y - wide * 0.34), (x1 + long * 0.5, y - wide * 0.52), (x1 + long * 0.55, y - wide * 0.36)]
    c.steps("Silver", shape, [(0, FIELD), (0, FRAME + 0.02), (0.022, FRAME + 0.045)], "Silver")
    c.sweep("Rune", [(x0 - 0.42, y), (x1 + 0.12, y)], ridge(0.055, 0.018), lift=FRAME + 0.043)
    for x in (x0 - 0.1, x0 - 0.3, x1 + long * 0.5, x1 + 0.09):
        c.steps("Silver", ngon(0.05, 6, 30, (x, y)), [(0, FRAME + 0.04), (0, FRAME + 0.062), (0.03, FRAME + 0.085)], "Silver")
    with c.at(move(x1 - 0.13, y, FIELD)):
        c.star("Silver", 0.3, 0.08, style=0, base=0.03, start=0)
    if curls:
        for side in (1, -1):
            r = min(0.24, long * 0.16)
            c.sweep("Silver", [(x1 + long * 0.62, y), *spiral(x1 + long * 0.36, y + side * (r + wide * 0.32), r, 0, 0.95, side, 10)], ridge(0.085, 0.07), lift=FIELD + 0.02)


def face(c, side, first):
    """One face of a leaf. The sheet is the whole door's; `side` is 1 when the leaf is its right half."""
    def glyph(x, y, angle, number, size, base, out=0.022, weight=0.25):
        # Runes are never mirrored.
        with c.at(move(x, y), grow(side, 1, 1), turn(angle * side)):
            c.rune(first + number, size, out, base=base, weight=weight)

    outline = leaf_outline()
    with c.at(grow(side, 1, 1)):
        c.steps("Ice", outline, [(0, FRAME - 0.03), (0.03, FRAME), (0.34, FRAME)])
        # What falls back is dark, so each panel has a drawn edge from afar.
        c.steps("IceDark", outline, [(0.34, FRAME), (0.42, FIELD)], "Ice", rough=0.015, step=0.46)
        # A silver bead fences the runes that climb the frame.
        c.sweep("Silver", inset(outline, 0.31)[1:], ridge(0.055, 0.026), lift=FRAME - 0.004, ends=False)

        # The great circle: a raised rim that carries runes and a sunk middle.
        with c.at(move(0, CENTRE)):
            outer, inner = arc(2.26, -90, 90, 30), arc(1.68, -90, 90, 30)
            outer[0], outer[-1], inner[0], inner[-1] = (GAP, -2.26), (GAP, 2.26), (GAP, -1.68), (GAP, 1.68)
            c.fill("Ice", [*outer, *inner[::-1]], z=DISC)
            c.steps("IceDark", outer, [(0, FIELD), (0, WELL)])
            c.steps("Ice", [*outer, *inner[::-1]], [(0, WELL), (0, DISC)])
            c.fill("IceDark", inner, z=WELL, rough=0.012, step=0.4)
            c.sweep("Silver", outer, [(-0.05, -0.02), (-0.05, 0.02), (-0.01, 0.05), (0.05, 0.055), (0.09, 0.03), (0.12, 0.03), (0.14, 0.012), (0.14, -0.02)], lift=DISC)
            c.sweep("Silver", inner, [(-0.05, -0.02), (-0.05, 0.02), (0.0, 0.05), (0.05, 0.02), (0.05, -0.06)], lift=DISC)
            # Light runs in a six-petalled flower, struck with one radius like the medallion in the throne room. The
            # petals and the arms of the snowflake in them stand clear of the seam.
            half = rect(GAP + 0.004, -3, 3, 3)
            for angle in (-60, 0, 60):
                for way in (60, -60):
                    hub = polar(1.5, angle + way)
                    petal = arc(1.5, angle + 4 * way, angle + 5 * way, 10, hub)
                    for p, q in zip(petal, petal[1:]):
                        for a, b in clip(p, q, half):
                            c.sweep("Rune", [a, b], ridge(0.07, 0.03), lift=WELL + 0.01, ends=False)
            # The petals that lie along the seam are only silver, half on each leaf.
            for angle in (90, -90):
                way = math.copysign(60, angle)
                petal = [p for p in arc(1.5, angle + 4 * way, angle + 5 * way, 10, polar(1.5, angle + way)) if p[0] > GAP]
                if len(petal) > 1:
                    c.sweep("Silver", petal, ridge(0.08, 0.034), lift=WELL + 0.005)
            for p, q in zip(ngon(1.5, 6, 0), [*ngon(1.5, 6, 0)[1:], ngon(1.5, 6, 0)[0]]):
                for a, b in clip(p, q, half):
                    c.sweep("Silver", [a, b], ridge(0.085, 0.036), lift=WELL + 0.005, ends=False)
            for angle in (0, 60, -60):
                with c.at(turn(angle)):
                    c.blade("Frost", (0.42, 0), (1.46, 0), 0.24, 0.09, WELL, 0.08, 0.2)
                    for along, long in ((0.66, 0.42), (1.0, 0.36)):
                        for up in (1, -1):
                            tip = polar(long, 60 * up)
                            c.blade("Frost", (along, 0), (along + tip[0], tip[1]), 0.16, 0.075, WELL, 0.1, 0.35)
            for angle in (30, -30):
                x, y = polar(0.98, angle)
                with c.at(move(x, y, WELL)):
                    c.steps("Silver", ngon(0.15, 6, angle), [(0, 0), (0, 0.035), (0.035, 0.055), (0.06, 0.03)], "Rune")
            hexagon = [(max(x, GAP), y) for x, y in ngon(0.44, 6, 30) if x > -1e-6]
            hexagon = sorted(hexagon, key=lambda p: math.atan2(p[1], p[0]))
            c.steps("Silver", hexagon, [(0, WELL), (0, DISC + 0.03), (0.03, DISC + 0.055), (0.1, DISC + 0.055), (0.13, DISC + 0.02)], "Rune")
            for k in range(9):
                angle = -80 + 20 * k
                x, y = polar(1.96, angle)
                glyph(x, y, angle - 90, k * 5 + k // 4, 0.4, DISC, 0.03)

        # Silver: straps above and below, and a clasp that ties the circle to the hinge side.
        strap(c, 1.06, 2.975, 1.0)
        strap(c, 6.42, 2.42, 1.35, 0.23, curls=False)
        c.steps("Silver", [(2.975, 3.72), (2.975, 4.28), (2.5, 4.16), (2.16, 4.3), (2.16, 3.7), (2.5, 3.84)], [(0, FIELD), (0, DISC + 0.035), (0.025, DISC + 0.06)], "Silver")
        with c.at(move(2.5, 4.0, DISC + 0.055)):
            c.steps("Silver", ngon(0.12, 6, 30), [(0, 0), (0.0, 0.03), (0.04, 0.045), (0.055, 0.02)], "Rune")

        # Broad fronds of frost fill the corners the circle leaves.
        for path, reach, pairs in (([(2.44, 1.5), (2.38, 2.0), (2.42, 2.6), (2.46, 3.1)], 0.26, 5), ([(2.2, 1.45), (1.95, 1.62), (1.62, 1.72), (1.3, 1.62)], 0.22, 4),
                                   ([(2.36, 5.85), (2.34, 5.5), (2.38, 5.05), (2.44, 4.7)], 0.24, 4), ([(0.62, 0.62), (1.1, 0.7), (1.6, 0.68), (2.2, 0.62)], 0.2, 5)):
            c.frond("Frost", path, reach, FIELD, 0.1, pairs)

        # The head: a smaller star in a ring, split by the seam like the great one.
        with c.at(move(0, 7.16)):
            ring = arc(0.62, -90, 90, 14)
            ring[0], ring[-1] = (GAP, -0.62), (GAP, 0.62)
            c.steps("Ice", ring, [(0, FIELD), (0, DISC)], "Ice")
            c.sweep("Silver", ring, [(-0.04, -0.02), (-0.04, 0.02), (0.0, 0.045), (0.05, 0.025), (0.06, -0.02)], lift=DISC)
            for angle in (0, 60, -60):
                with c.at(turn(angle)):
                    c.gem("Frost", [(0.09, 0), (0.3, -0.1), (0.53, 0), (0.3, 0.1)], 0.07, DISC)
            c.frond("Frost", [(0.76, -0.12), (1.0, -0.13), (1.22, -0.22)], 0.17, FIELD, 0.06, 3)

        # The meeting stile: studs above and below the circles, and a pull of silver at a hand's height.
        for y in (0.3, 0.55, 6.44, 7.98, 8.2):
            c.steps("Silver", [(0.17, y - 0.09), (0.23, y), (0.17, y + 0.09), (0.11, y)], [(0, FRAME), (0.03, FRAME + 0.03)], "Silver")
        for y in (0.86, 1.52):
            c.steps("Silver", ngon(0.075, 6, 30, (0.18, y)), [(0, FRAME), (0, FRAME + 0.05), (0.03, FRAME + 0.075)], "Silver")
        c.tube("Silver", [(0.18, 0.86, FRAME + 0.06), (0.18, 0.94, FRAME + 0.1), (0.18, 1.19, FRAME + 0.115), (0.18, 1.44, FRAME + 0.1), (0.18, 1.52, FRAME + 0.06)], [0.026, 0.028, 0.036, 0.028, 0.026], 8)

        path = inset(outline, 0.175)[1:-1]
        count = 0
        for (x, y), angle in walk(path, 0.5, 0.25):
            hidden = any(abs(y - at) < tall for at, tall in ((1.06, 0.24), (4.0, 0.4))) or (abs(y - 6.42) < 0.24)
            if not hidden:
                glyph(x, y, angle - 90, count * 5 + count // 12, 0.24, FRAME, 0.02)
            count += 1


def leaf(side):
    def make(c):
        with c.at(move(-HALF * side, 0, 0)):
            # The rim, then the two faces. Seen from the back the leaf is the other half of the sheet.
            with c.at(FRONT, grow(side, 1, 1)):
                outline = leaf_outline()
                c.loft("Ice", [[(*p, z) for p in outline] for z in (-FRAME + 0.03, FRAME - 0.03)], (False, False))
            with c.at(FRONT):
                face(c, side, 0 if side > 0 else 6)
            with c.at(turn(180), FRONT):
                face(c, -side, 3 if side > 0 else 9)
            for y, tall in ((1.06, 0.34), (4.0, 0.56), (6.1, 0.3)):
                edge = HALF - 0.012 if y < SPRING + 0.3 else -HALF + math.sqrt((2 * HALF - 0.012) ** 2 - (y - SPRING) ** 2)
                if y < 5:
                    c.block("Silver", (min(side * (edge - 0.09), side * edge), -FRAME - 0.012, y - tall / 2), (max(side * (edge - 0.09), side * edge), FRAME + 0.012, y + tall / 2), 0.01)
    return make


def arch_path(by, base=0.0, steps=14):
    """The opening's edge moved out by `by`, from the right foot over the point to the left one."""
    radius = 2 * HALF + by
    last = math.acos(HALF / radius)
    right = [(-HALF + radius * math.cos(last * k / steps), SPRING + radius * math.sin(last * k / steps)) for k in range(steps + 1)]
    right[-1] = (0.0, right[-1][1])
    return [(HALF + by, base), *right, *[(-x, y) for x, y in right[-2::-1]], (-HALF - by, base)]


def wall_face(c, reveal):
    """One face of the door wall; the sheet lies in the middle of the wall and the face is at z 1."""
    path = arch_path(0.0)
    # The reveal in orders. Sections run outwards (to the right of the path) as they come forward.
    for look, section in reveal:
        c.sweep(look, path, section, ends=False)
    edge = arch_path(0.55)
    c.fill("IceDark", [(6, 0), (6, 13), (-6, 13), (-6, 0), *edge[::-1]], z=1.0, rough=0.06, step=0.62)

    # The frieze: a raised band round the arch with a rune on every stone.
    c.sweep("IceDark", path, [(-0.55, 0.9), (-0.55, 1.03), (-0.6, 1.08), (-1.38, 1.08), (-1.43, 1.03), (-1.43, 0.9)], ends=False)
    for by, wide in ((0.67, 0.15), (1.32, 0.15)):
        c.sweep("Ice", arch_path(by), swell(wide, 0.08), ends=False, lift=1.075)
    middle = arch_path(0.995)
    spots = walk(middle, 0.8, 0.95)
    for k, ((x, y), angle) in enumerate(spots):
        if abs(x) < 0.75 and y > 6 or abs(y - SPRING) < 0.42:
            continue
        with c.at(move(x, y, 1.08), turn(angle - 90)):
            c.rune(k * 5 + k // 12, 0.46, 0.035, weight=0.26)
    for (x, y), angle in walk(middle, 0.8, 0.95 + 0.4):
        if not (abs(x) < 0.75 and y > 6 or abs(y - SPRING) < 0.42):
            with c.at(move(x, y, 1.08), turn(angle)):
                c.gem("Ice", [(0, -0.24), (0.07, 0), (0, 0.24), (-0.07, 0)], 0.05)

    # The hood over it, with crockets, stands on two carved stops.
    hood = [p for p in arch_path(1.56, SPRING)]
    c.sweep("Ice", hood, [(0.05, 0.98), (0.05, 1.16), (0.0, 1.26), (-0.08, 1.24), (-0.13, 1.12), (-0.13, 0.98)])
    for (x, y), angle in walk(hood, 0.85, 0.5):
        if abs(x) > 0.9:
            a = math.radians(angle - 90)
            for lean, long in ((0, 0.46), (36, 0.32), (-36, 0.32)):
                b = a + math.radians(lean)
                c.crystal("Frost", (x, y, 1.12), (x + long * math.cos(b), y + long * math.sin(b) + 0.08, 1.24), long * 0.24, 5)
    for x in (-1, 1):
        # Imposts at the spring and blocks at the foot tie the orders together.
        with c.at(grow(x, 1, 1)):
            for low, high, out in ((SPRING - 0.2, SPRING - 0.08, 0.1), (SPRING - 0.1, SPRING + 0.12, 0.17), (SPRING + 0.1, SPRING + 0.2, 0.1)):
                c.block("Ice", (3.3, low, 0.6), (4.56, high, 1.08 + out), 0.03)
            c.steps("Rune", [(3.75, SPRING), (3.995, SPRING - 0.07), (4.24, SPRING), (3.995, SPRING + 0.07)], [(0, 1.25), (0.03, 1.28)], "Rune")
            c.block("IceDark", (3.3, 0, 0.6), (4.6, 0.62, 1.3), 0.05)
            c.block("Ice", (3.3, 0.6, 0.6), (4.56, 0.8, 1.22), 0.04)
            c.steps("Ice", rect(3.42, 0.12, 4.48, 0.5), [(0, 1.3), (0, 1.33), (0.03, 1.34), (0.06, 1.302)], "IceDark")
            pier(c, 2 if x > 0 else 7)
            # The spandrel: a wheel, a small star, and frost climbing between them.
            with c.at(move(3.25, 10.86, 1.0)):
                c.steps("Ice", ngon(0.86, 24), [(0, 0), (0.04, 0.1), (0.09, 0.14), (0.13, 0.14), (0.18, 0.1), (0.23, -0.06)], "IceDark", rough=0.02, step=0.3)
                c.star("Frost", 0.6, 0.14, base=-0.06, core="Rune")
            with c.at(move(4.34, 9.1, 1.0)):
                c.steps("Ice", ngon(0.36, 6, 30), [(0, 0), (0.03, 0.08), (0.06, 0.08), (0.1, 0.02)], "IceDark")
                c.star("Frost", 0.24, 0.07, base=0.02)

    # Keystone: a great snowflake on a hexagon that breaks the frieze and the hood.
    with c.at(move(0, 10.5, 1.05)):
        with c.at(move(0, 0, -0.04), turn(180, "Y")):
            c.fill("Ice", ngon(1.02, 6, 0))
        c.steps("Ice", ngon(1.02, 6, 0), [(0, -0.05), (0, 0.2), (0.07, 0.3), (0.17, 0.3), (0.24, 0.16)], "IceDark")
        c.sweep("Silver", ngon(0.74, 6, 0), ridge(0.09, 0.05), closed=True, lift=0.158)
        for k in range(6):
            with c.at(turn(60 * k + 30), move(0.63, 0)):
                c.steps("Rune", [(-0.1, 0), (0, -0.06), (0.1, 0), (0, 0.06)], [(0, 0.16), (0.03, 0.21)], "Rune")
        c.flake("Frost", 1.16, 0.22, style=0, start=0, base=0.2, core="Rune", back=True)

    # Cornice, dentils and a crest of crystals.
    c.sweep("Ice", [(-6, 12.05), (6, 12.05)], swell(0.24, 0.15), lift=1.0, ends=False)
    c.sweep("IceDark", [(-6, 12.2), (6, 12.2)], [(a, b + 0.98) for a, b in cornice_section(0.8, 0.42)], ends=False)
    for k in range(18):
        c.gem("Ice", ngon(0.19, 6, 30, (-6 + (k + 0.5) * 2 / 3, 12.38)), 0.25, 1.05, 0.5)


def pier(c, first):
    """The flat buttress on the outer end of the wall, in three tiers: ferns of frost under and over a panel of runes."""
    x0, x1, out = 4.86, 6.0, 1.22
    c.steps("IceDark", [(x0, 0.0), (x1, 0.0), (x1, 12.2), (x0, 12.2)], [(0, 0.95), (0, out)])
    tiers = [(0.95, 4.3), (4.75, 8.0), (8.45, 11.6)]
    holes = [pointed(0.4, high - 0.75, high - 0.08, 6, low, (x0 + x1) / 2) for low, high in tiers]
    c.fill("IceDark", rect(x0, 0, x1, 12.2), holes, z=out)
    for (low, high), hole in zip(tiers, holes):
        c.steps("Ice", hole, [(0, out), (0.03, out + 0.07), (0.07, out + 0.07), (0.14, out - 0.09)], "IceDark", rough=0.012, step=0.3)
        with c.at(move((x0 + x1) / 2, high - 0.85, out - 0.09)):
            c.star("Frost", 0.24, 0.08)
        x = (x0 + x1) / 2
        if low == tiers[1][0]:
            for n in range(3):
                # The wall's left half is a mirror of its right one; its runes are not.
                with c.at(move(x, low + 0.45 + 0.68 * n, out - 0.09), grow(1 if first == 2 else -1, 1, 1)):
                    c.rune(first + n * 5, 0.52, 0.035, weight=0.27)
        else:
            c.frond("Frost", sway(x, low + 0.2, high - 1.45, 0.05, 6), 0.21, out - 0.09, 0.08, 6)
    for y in (0.7, 4.52, 8.22, 11.8):
        c.sweep("Ice", [(x0 - 0.08, y), (x1, y)], swell(0.28, 0.13), lift=out - 0.01)


def doorway(c):
    hall = [("Ice", [(0, 0), (0, 0.44), (-0.04, 0.5), (-0.25, 0.5)]),
            ("IceDark", [(-0.25, 0.48), (-0.25, 0.68), (-0.33, 0.73)]),
            ("Ice", [(-0.31, 0.7), (-0.3, 0.8), (-0.35, 0.87), (-0.43, 0.86), (-0.47, 0.76)]),
            ("IceDark", [(-0.45, 0.74), (-0.47, 0.92), (-0.57, 0.97)])]
    throne = [("Ice", [(0, 0), (0, 0.16), (-0.03, 0.22), (-0.08, 0.22), (-0.1, 0.18), (-0.16, 0.18)]),
              ("IceDark", [(-0.14, 0.18), (-0.16, 0.44), (-0.22, 0.48)]),
              ("Ice", [(-0.2, 0.46), (-0.18, 0.55), (-0.24, 0.63), (-0.32, 0.61), (-0.36, 0.5)]),
              ("IceDark", [(-0.34, 0.5), (-0.36, 0.76), (-0.42, 0.8)]),
              ("Ice", [(-0.4, 0.78), (-0.38, 0.86), (-0.44, 0.93), (-0.52, 0.91), (-0.57, 0.8)])]
    with c.at(FRONT):
        wall_face(c, hall)
    with c.at(turn(180), FRONT):
        wall_face(c, throne)
    # Ends and top of the wall, and a threshold with a line of runes.
    for side in (-1, 1):
        with c.at(move(6 * side, 0, 0), turn(90 * side), FRONT):
            c.fill("IceDark", rect(-1.22, 0, 1.22, 13))
    with c.at(move(0, 0, 13)):
        c.fill("IceDark", rect(-6, -1.2, 6, 1.2))
    c.block("Ice", (-3.0, -0.98, -0.05), (3.0, 0.98, 0.015), 0.01)
    with c.at(move(0, 0.25, 0.015)):
        c.runes([(-2.8, 0), (2.8, 0)], 0.34, 0.4, 0.006)
    for side in (-1, 1):
        with c.at(turn(0 if side < 0 else 180)):
            c.icicles("Frost", -5.9, 5.9, -1.36, 12.72, 0.95, 0.36, 0.062)
            c.drift("Frost", -5.6, -1.5, -1.3, 13.0, 0.5, 0.16)
            c.drift("Frost", 1.2, 5.4, -1.3, 13.0, 0.5, 0.14)
            for x in (-5.43, 5.43):
                c.cluster("Ice", (x, -0.95, 13.0), 7, 1.5, 0.35, 0.3, 0.12)
                c.cluster("Ice", (x * 0.93, -1.4, -0.04), 8, 0.75, 0.24, 0.5, 0.14)


main({"door-left": leaf(-1), "door-right": leaf(1), "doorway": doorway})
