"""The shell of a house: walls with openings, gables, corners, linings, floors, roofs, footings, chimneys, doors, windows.

A wall piece is one bay: X from -1 to 1, Y from 0 to a storey. The outside of its frame is the plane Z = 0, and what
covers it stands proud of that. A roof piece is one bay of one slope: the foot of its rafters is at the top outer corner of
the wall below it, and it climbs towards -Z. `libraries/IsleKit/Shell.luau` puts them together.
"""
import math

from kitlib import BARE, DARK, KEPT, move, piece, scale, turn, unit, vec

BAY, STOREY, RISE = 2.0, 2.6, 0.9
SLOPE = math.degrees(math.atan(RISE))
WINDOW = (-0.45, 0.45, 0.95, 2.05)
LOFT = (-0.35, 0.35, 0.55, 1.25)
DOOR = (-0.5, 0.5, 0.0, 2.05)
HATCH = (-0.8, 0.8, 0.4, 2.1)


def gable_top(wide):
    return lambda x: RISE * (wide / 2 - abs(x))


def spans(low, high, cuts):
    """What is left of an interval after `cuts` are taken out."""
    left = [(low, high)]
    for a, b in cuts:
        left = [part for x0, x1 in left for part in ((x0, min(x1, a)), (max(x0, b), x1)) if part[1] - part[0] > 0.02]
    return left


# What covers a wall. --------------------------------------------------------------------------------


def lapped(b, look, x0, x1, y0, y1, holes, top=None, gone=0.0):
    """Level boards, each over the one below it."""
    step, y = 0.15, y0
    while y < y1 - 0.03:
        high = min(step + 0.028, y1 - y + 0.01)
        middle = y + high / 2
        low, far = x0, x1
        if top:
            reach = x1 - (y + step * 0.6) / RISE
            low, far = -reach, reach
        if far - low > 0.08:
            for a, z in spans(low, far, [(h[0], h[1]) for h in holes if h[2] < middle < h[3]]):
                if z - a > 1.2 and b.r.random() < 0.4:
                    cut = b.r.uniform(a + 0.4, z - 0.4)
                    pieces = [(a, cut - 0.002), (cut + 0.002, z)]
                else:
                    pieces = [(a, z)]
                for p, q in pieces:
                    if b.r.random() < gone:
                        if b.r.random() < 0.5 or q - p < 0.5:
                            continue
                        keep = b.r.uniform(0.3, 0.8)
                        side = b.r.random() < 0.5
                        p, q, torn = (p, p + (q - p) * keep, (False, True)) if side else (q - (q - p) * keep, q, (True, False))
                    else:
                        torn = (False, False)
                    slip = b.r.uniform(-0.004, 0.004) + (b.r.uniform(-0.05, 0.0) if gone and b.r.random() < 0.15 else 0)
                    b.board(look, (p, middle + slip, 0.010), (q, middle + b.r.uniform(-0.003, 0.003), 0.010), (0, 0.12, 1), high, 0.017, wander=0.012, broken=torn, chamfer=0.004)
        y += step


def upright(b, look, x0, x1, y0, y1, holes, top=None, gone=0.0, batten=False, z=0.0, inside=False):
    """Boards that stand, with the gaps that dry years have opened."""
    x = x0
    while x < x1 - 0.02:
        wide = min(b.r.uniform(0.17, 0.26), x1 - x)
        if x1 - x - wide < 0.09:
            wide = x1 - x
        middle, gap = x + wide / 2, b.r.uniform(0.003, 0.012)
        high = min(y1, top(middle) + 0.02) if top else y1
        for a, c in spans(y0, high, [(h[2], h[3]) for h in holes if h[0] < middle < h[1]]):
            foot = a == y0 and not top
            low = a + (b.r.uniform(-0.03, 0.02) if foot else 0)
            torn = [False, False]
            if b.r.random() < gone:
                if b.r.random() < 0.45:
                    continue
                if foot:
                    low, torn[0] = low + b.r.uniform(0.1, 1.0), True
                else:
                    c, torn[1] = c - b.r.uniform(0.1, 0.6), True
            if c - low > 0.05:
                out = (b.r.uniform(-0.03, 0.03), 0, -1 if inside else 1)
                b.board(look, (middle, low, z), (middle + b.r.uniform(-0.004, 0.004), c, z), out, wide - gap, 0.024, wander=0.02, broken=tuple(torn), steps=2 if c - low > 1.5 else 1, bow=b.r.uniform(0, 0.012))
        x += wide
        if batten and x < x1 - 0.05 and b.r.random() > gone:
            for a, c in spans(y0, min(y1, top(x)) if top else y1, [(h[2], h[3]) for h in holes if h[0] - 0.03 < x < h[1] + 0.03]):
                b.board(look, (x, a, z + 0.024), (x, c, z + 0.024), (0, 0, 1), 0.05, 0.02, wander=0.04)


def logs(b, x0, x1, y0, y1, holes, gone=0.0):
    """Peeled round logs with clay between them."""
    count = round((y1 - y0) / 0.236)
    pitch, radius = (y1 - y0) / count, 0.13
    for n in range(count):
        y = y0 + pitch * (n + 0.5)
        cuts = [(h[0], h[1]) for h in holes if h[2] - 0.05 < y < h[3] + 0.05]
        for a, c in spans(x0, x1, cuts):
            steps = 3
            b.tube("Wood", [(a + (c - a) * k / steps, y, -0.13 + (b.r.uniform(-0.01, 0.01) if 0 < k < steps else 0)) for k in range(steps + 1)], [radius * b.near(1, 0.03) if 0 < k < steps else radius for k in range(steps + 1)], 10, wander=0.02, caps=(a != x0, c != x1), cap_look="Endgrain")
        if n:
            low = y - pitch / 2
            for a, c in spans(x0, x1, [(h[0], h[1]) for h in holes if h[2] < low < h[3]]):
                if b.r.random() < gone:
                    continue
                for z, face in ((-0.075, 1), (-0.185, -1)):
                    p = [(a, low - 0.06, z), (c, low - 0.06, z), (c, low + 0.06, z), (a, low + 0.06, z)]
                    b.flat("Mortar", p if face > 0 else p[::-1], along=(1, 0, 0), tone=6)


def rubble(b, x0, x1, y0, y1, holes, z, face=1, top=None, rich=True, sizes=(0.16, 0.30), proud=0.05, core="Rubble", gone=0.0, ragged=None):
    """Stones laid in rough courses on a face that looks to +Z or, with `face` -1, to -Z. The dark between them is a plane."""
    y = y0
    while y < y1 - 0.04:
        high = b.r.uniform(*sizes)
        if y1 - y - high < sizes[0] * 0.6:
            high = y1 - y
        middle = y + high / 2
        low, far = x0, x1
        if top:
            reach = x1 - middle / RISE
            low, far = -reach, reach
        for a, c in spans(low, far, [(h[0], h[1]) for h in holes if h[2] < middle < h[3]]) if far > low else []:
            x = a
            while x < c - 0.02:
                wide = high * b.r.uniform(1.0, 2.6)
                if c - x - wide < high * 0.7:
                    wide = c - x
                    if wide > high * 3:
                        wide /= 2
                lost = b.r.random() < gone or (ragged and y + high * 0.85 > ragged(x + wide / 2))
                if not lost:
                    b.stone("Stone", (x + wide / 2, middle, z), (0, 0, face), (0, 1, 0), wide - 0.012, high - 0.010, b.near(proud, 0.35), rich=rich)
                x += wide
        y += high
    plane(b, core, x0, x1, y0, y1, holes, z, face, top, ragged)


def plane(b, look, x0, x1, y0, y1, holes, z, face=1, top=None, ragged=None, along=(0, 1, 0)):
    """A flat face with its openings left out."""
    shift = (b.r.uniform(0, 1), b.r.uniform(0, 1))
    if top:
        corners = [(x0, y0, z), (x1, y0, z), (0, top(0), z)]
        if holes:
            h = holes[0]
            corners = None
            for part in (
                [(x0, y0), (h[0], y0), (h[0], top(h[0]))], [(h[1], y0), (x1, y0), (h[1], top(h[1]))],
                [(h[0], y0), (h[1], y0), (h[1], h[2]), (h[0], h[2])], [(h[0], h[3]), (h[1], h[3]), (h[1], top(h[1])), (0, top(0)), (h[0], top(h[0]))],
            ):
                points = [(x, y, z) for x, y in part]
                b.flat(look, points if face > 0 else points[::-1], along=along, tone=5, shift=shift)
        if corners:
            b.flat(look, corners if face > 0 else corners[::-1], along=along, tone=5, shift=shift)
        return
    marks = sorted({x0, x1, *(x for h in holes for x in h[:2])})
    if ragged:
        marks = sorted({*marks, *(x0 + (x1 - x0) * k / 8 for k in range(9))})
    for a, c in zip(marks, marks[1:]):
        for low, high in spans(y0, y1, [(h[2], h[3]) for h in holes if h[0] <= a and c <= h[1]]):
            left, right = (min(high, ragged(a)), min(high, ragged(c))) if ragged else (high, high)
            if min(left, right) <= low:
                continue
            points = [(a, low, z), (c, low, z), (c, right, z), (a, left, z)]
            b.flat(look, points if face > 0 else points[::-1], along=along, tone=5, shift=shift)


def reveals(b, look, holes, deep, sill=True):
    """The sides of an opening through a thick wall."""
    for x0, x1, y0, y1 in holes:
        b.flat(look, [(x0, y0, 0), (x0, y0, -deep), (x0, y1, -deep), (x0, y1, 0)], along=(0, 1, 0), tone=5)
        b.flat(look, [(x1, y0, -deep), (x1, y0, 0), (x1, y1, 0), (x1, y1, -deep)], along=(0, 1, 0), tone=5)
        b.flat(look, [(x0, y1, -deep), (x1, y1, -deep), (x1, y1, 0), (x0, y1, 0)], along=(1, 0, 0), tone=3)
        if sill and y0 > 0:
            b.block("Stone", ((x0 + x1) / 2, y0 - 0.03, -deep / 2 + 0.05), (x1 - x0 + 0.16, 0.09, deep + 0.16), 0.015, wander=0.02)
        b.block("Stone", ((x0 + x1) / 2, y1 + 0.11, 0.0), (x1 - x0 + 0.5, 0.22, 0.16), 0.02, wander=0.03)
        b.block("Wood", ((x0 + x1) / 2, y1 + 0.07, -deep + 0.05), (x1 - x0 + 0.4, 0.15, 0.13), 0.01)


def frame(b, holes, x0=-1.0, x1=1.0, y1=STOREY, brace=False):
    """The posts and rails behind the boards."""
    deep, thick = 0.10, 0.05
    posts = [x0 + (x1 - x0) * (k + 0.5) / 4 for k in range(4)] if not holes else [holes[0][0] - thick / 2, holes[0][1] + thick / 2, x0 + 0.12, x1 - 0.12]
    for x in posts:
        b.beam("Wood", (x, 0.05, -deep / 2), (x, y1 - 0.06, -deep / 2), thick, deep, up=(0, 0, 1), chamfer=0.004)
    for a, c in spans(x0, x1, [(h[0], h[1]) for h in holes if h[2] < 0.05]):
        b.beam("Wood", (a, 0.03, -deep / 2), (c, 0.03, -deep / 2), deep, 0.06, chamfer=0.004)
    b.beam("Wood", (x0, y1 - 0.05, -deep / 2), (x1, y1 - 0.05, -deep / 2), deep, 0.10, chamfer=0.004)
    for h in holes:
        for y in (h[2] - 0.03, h[3] + 0.04):
            if y > 0:
                b.beam("Wood", (h[0], y, -deep / 2), (h[1], y, -deep / 2), deep, 0.06, chamfer=0.004)
    if brace:
        b.beam("Wood", (x0 + 0.05, 0.1, -deep - 0.02), (x1 - 0.05, y1 - 0.15, -deep - 0.02), 0.03, 0.12, up=(0, 1, 0), chamfer=0.004)


OPENINGS = {"a": [], "b": [], "broken": [], "window": [WINDOW], "door": [DOOR]}


def wall(b, family, form, x0=-1.0, x1=1.0):
    holes, gone = OPENINGS[form], 0.3 if form == "broken" else 0.0
    if family == "lap":
        lapped(b, "Paint", x0, x1, -0.12, STOREY, holes, gone=gone)
        frame(b, holes, x0, x1)
    elif family == "plank":
        upright(b, "Paint", x0, x1, -0.12, STOREY, holes, gone=gone or 0.02)
        frame(b, holes, x0, x1, brace=form in ("a", "broken"))
    elif family == "log":
        logs(b, x0, x1, 0.0, STOREY, holes, gone=gone * 1.5)
        for h in holes:
            for x in h[:2]:
                b.beam("Wood", (x, h[2], -0.13), (x, h[3], -0.13), 0.06, 0.28, up=(0, 0, 1), chamfer=0.006)
    else:
        phase = b.r.uniform(0, 6)
        ragged = (lambda x: 1.5 + 0.45 * math.sin(x * 2.1 + phase) + 0.2 * math.sin(x * 6 + phase)) if form == "broken" else None
        rubble(b, x0, x1, 0.0, STOREY, holes, 0.0, ragged=ragged)
        rubble(b, x0, x1, 0.0, STOREY, holes, -0.5, -1, rich=False, sizes=(0.2, 0.34), ragged=ragged)
        reveals(b, "Rubble", holes, 0.5)
        if ragged:
            crown(b, x0, x1, ragged, 0.5)
        else:
            b.flat("Rubble", [(x0, STOREY, 0), (x1, STOREY, 0), (x1, STOREY, -0.5), (x0, STOREY, -0.5)], along=(1, 0, 0), tone=4)


def crown(b, x0, x1, ragged, deep):
    """The torn top of a stone wall: loose stones, with nothing hollow to look into."""
    steps = 9
    for k in range(steps):
        a, c = x0 + (x1 - x0) * k / steps, x0 + (x1 - x0) * (k + 1) / steps
        ya, yc = ragged(a), ragged(c)
        b.flat("Rubble", [(a, ya, 0), (c, yc, 0), (c, yc, -deep), (a, ya, -deep)], along=(1, 0, 0), tone=4)
        for z in (-0.12, -0.36):
            wide = b.r.uniform(0.2, 0.34)
            b.lump("Stone", ((a + c) / 2 + b.r.uniform(-0.04, 0.04), (ya + yc) / 2 + 0.03, z + b.r.uniform(-0.04, 0.04)), (wide, b.r.uniform(0.12, 0.2), wide * 0.85), rings=4, sides=7)


for _family in ("lap", "plank", "log", "stone"):
    for _form in ("a", "b", "window", "door", "broken"):
        piece(f"wall/{_family}_{_form}", family=_family, form=_form)(wall)
    piece(f"wall/{_family}_half", family=_family, form="a", x0=-0.5, x1=0.5)(wall)


def gable(b, family, wide, hole=None):
    top, half, holes = gable_top(wide), wide / 2, [hole] if hole else []
    if family == "stone":
        rubble(b, -half, half, 0, top(0), holes, 0.0, top=top)
        rubble(b, -half, half, 0, top(0), holes, -0.5, -1, top=top, rich=False, sizes=(0.2, 0.34))
        reveals(b, "Rubble", holes, 0.5)
        for side in (-1, 1):
            b.flat("Rubble", [(side * half, 0, 0), (0, top(0), 0), (0, top(0), -0.5), (side * half, 0, -0.5)][:: -side], along=(side * half, -top(0), 0), tone=4)
        return
    if family == "lap":
        lapped(b, "Paint", -half, half, 0, top(0), holes, top)
    else:
        upright(b, "Paint", -half, half, 0, top(0), holes, top, gone=0.03)
    # A board up each slope hides the cut ends, and a rail marks the storey.
    for side in (-1, 1):
        b.board("Paint", (side * (half + 0.02), -0.10, 0.028), (0, top(0) - 0.10, 0.028), (0, 0, 1), 0.15, 0.022)
        b.beam("Wood", (side * half, -0.06, -0.05), (0, top(0) - 0.06, -0.05), 0.10, 0.12, chamfer=0.004)
    b.board("Paint", (-half - 0.03, 0.0, 0.03), (half + 0.03, 0.0, 0.03), (0, 0.1, 1), 0.14, 0.024)
    for k in range(1, int(wide)):
        x = -half + k
        if not hole or not hole[0] - 0.05 < x < hole[1] + 0.05:
            b.beam("Wood", (x, 0, -0.05), (x, top(x) - 0.08, -0.05), 0.05, 0.10, up=(0, 0, 1), chamfer=0.004)
    b.beam("Wood", (-half, 0.03, -0.05), (half, 0.03, -0.05), 0.10, 0.08, chamfer=0.004)


for _family in ("lap", "plank", "stone"):
    for _wide in (4, 6, 8):
        if _family != "stone" or _wide < 8:
            piece(f"gable/{_family}_{_wide}", family=_family, wide=_wide)(gable)
        if _wide > 4 and _family != "stone":
            piece(f"gable/{_family}_{_wide}_window", family=_family, wide=_wide, hole=LOFT if _family == "lap" or _wide == 6 else HATCH)(gable)


@piece("gable/coping_4")
def coping(b):
    """The stones that lay on a gable of 4 m under the thatch, for one that has lost its roof."""
    top = gable_top(4)
    for side in (-1, 1):
        x = 0.16
        while x < 2.0:
            wide = min(b.r.uniform(0.26, 0.42), 2.12 - x)
            with b.at(move(side * (x + wide / 2), top(x + wide / 2) + 0.03, -0.25), turn("Z", -side * math.degrees(math.atan(RISE)) * b.r.uniform(0.75, 1.0)), turn("Y", b.r.uniform(-5, 5))):
                b.lump("Stone", (0, 0, 0), (wide * 1.45, b.r.uniform(0.13, 0.20), b.r.uniform(0.54, 0.64)), rings=5, sides=9, square=0.75, rough=0.10)
            x += wide


piece("gable/stone_4_window", family="stone", wide=4, hole=(-0.25, 0.25, 0.4, 1.0))(gable)
piece("gable/stone_6_window", family="stone", wide=6, hole=LOFT)(gable)


# Corners. The house lies towards -X and -Z of the corner. --------------------------------------------


@piece("corner/lap", look="Paint")
@piece("corner/plank", look="Paint")
def corner_board(b, look):
    b.board(look, (-0.045, -0.13, 0.034), (-0.045, STOREY, 0.034), (0, 0, 1), 0.15, 0.024)
    b.board(look, (0.034, -0.13, -0.045), (0.034, STOREY, -0.045), (1, 0, 0), 0.15, 0.024)
    b.beam("Wood", (-0.06, 0, -0.06), (-0.06, STOREY, -0.06), 0.12, 0.12, up=(0, 0, 1), chamfer=0.005)


@piece("corner/log")
def corner_log(b):
    count = round(STOREY / 0.236)
    pitch = STOREY / count
    for n in range(count):
        y, past, start = pitch * (n + 0.5), b.r.uniform(0.17, 0.27), -0.3
        way = (1, 0) if n % 2 else (0, 1)
        off = -0.13
        ends = [(start * way[0] + off * way[1], y, start * way[1] + off * way[0]), (past * way[0] + off * way[1], y, past * way[1] + off * way[0])]
        b.tube("Wood", ends, [0.131, 0.127], 10, cap_look="Endgrain", wander=0.02, caps=(False, True))


@piece("corner/stone")
def corner_stone(b):
    y, n = 0.0, 0
    while y < STOREY - 0.05:
        high = min(b.r.uniform(0.24, 0.36), STOREY - y)
        if STOREY - y - high < 0.15:
            high = STOREY - y
        x, z = (0.52, 0.3) if n % 2 else (0.3, 0.52)
        b.block("Stone", (0.07 - x / 2, y + high / 2, 0.07 - z / 2), (x, high - 0.012, z), 0.03, wander=0.03)
        y, n = y + high, n + 1


# Inside faces. ---------------------------------------------------------------------------------------


def lining(b, form, look):
    """Boards or plaster on the inside of a frame, with a skirting and a rail round the opening."""
    holes, z = OPENINGS[form], -0.105
    plane(b, look, -1, 1, 0, STOREY, holes, z, -1)
    for a, c in spans(-1, 1, [(h[0], h[1]) for h in holes if h[2] < 0.05]):
        b.board("Wood", (a, 0.07, z), (c, 0.07, z), (0, 0, -1), 0.14, 0.02, back=False)
    for h in holes:
        for x in (h[0] - 0.045, h[1] + 0.045):
            b.board("Wood", (x, max(h[2] - 0.09, 0), z), (x, h[3] + 0.09, z), (0, 0, -1), 0.09, 0.018, back=False)
        for y in (h[2] - 0.045, h[3] + 0.045):
            if y > 0:
                b.board("Wood", (h[0], y, z), (h[1], y, z), (0, 0, -1), 0.09, 0.018, back=False)
        # The depth of the frame.
        for x, face in ((h[0], 1), (h[1], -1)):
            p = [(x, h[2], 0.0), (x, h[2], z), (x, h[3], z), (x, h[3], 0.0)]
            b.flat("Wood", p if face > 0 else p[::-1], along=(0, 1, 0))
        b.flat("Wood", [(h[0], h[3], z), (h[1], h[3], z), (h[1], h[3], 0), (h[0], h[3], 0)], along=(1, 0, 0))


for _form in ("a", "window", "door"):
    piece(f"lining/plank_{_form}", form=_form, look="Plank")(lining)
    piece(f"lining/plaster_{_form}", form=_form, look="Mortar")(lining)


@piece("wall/partition", form="a")
@piece("wall/partition_door", form="door")
def partition(b, form):
    """A thin wall between rooms, boards on both sides."""
    holes = [(-0.45, 0.45, 0.0, 2.02)] if form == "door" else []
    for z, face in ((0.05, 1), (-0.05, -1)):
        plane(b, "Plank", -1, 1, 0, STOREY, holes, z, face)
    for h in holes:
        for x in h[:2]:
            b.beam("Wood", (x, 0, 0), (x, h[3], 0), 0.05, 0.15, up=(0, 0, 1))
        b.beam("Wood", (h[0] - 0.08, h[3] + 0.04, 0), (h[1] + 0.08, h[3] + 0.04, 0), 0.15, 0.10)


# Floors and feet. ------------------------------------------------------------------------------------


@piece("floor/room_a", torn=False)
@piece("floor/room_broken", torn=True)
def room_floor(b, torn):
    """A bay of floor: its top is Y = 0, boards along X."""
    z = -1.0
    while z < 0.98:
        wide = min(b.r.uniform(0.15, 0.21), 1.0 - z)
        if 1.0 - z - wide < 0.08:
            wide = 1.0 - z
        middle = z + wide / 2
        ends = [(-1.0, 1.0)]
        if torn and abs(middle - 0.1) < 0.42:
            ends = [(-1.0, b.r.uniform(-0.6, -0.25)), (b.r.uniform(0.2, 0.55), 1.0)]
        for a, c in ends:
            b.board("Wood", (a, -0.026, middle), (c, -0.026, middle), (0, 1, 0), wide - b.r.uniform(0.003, 0.007), 0.026, chamfer=0.003, broken=(a > -1, c < 1))
        z += wide
    for x in (-0.75, -0.25, 0.25, 0.75):
        b.beam("Wood", (x, -0.10, -1), (x, -0.10, 1), 0.06, 0.14, chamfer=0.004, tone=2)


@piece("floor/deck_a", torn=0.0)
@piece("floor/deck_b", torn=0.05)
@piece("floor/deck_broken", torn=0.3)
def deck(b, torn):
    """A bay of pier or porch: thick boards along X with gaps, on two long timbers along Z."""
    z = -1.0
    while z < 0.98:
        wide = min(b.r.uniform(0.17, 0.24), 1.0 - z)
        if 1.0 - z - wide < 0.1:
            wide = 1.0 - z
        middle = z + wide / 2
        a, c, ends = -1.0 - b.r.uniform(0, 0.03), 1.0 + b.r.uniform(0, 0.03), (False, False)
        if b.r.random() < torn:
            if b.r.random() < 0.45:
                z += wide
                continue
            c, ends = b.r.uniform(-0.2, 0.6), (False, True)
        b.board("Wood", (a, -0.05, middle), (c, -0.05 + b.r.uniform(-0.004, 0.006), middle), (b.r.uniform(-0.01, 0.01), 1, 0), wide - b.r.uniform(0.012, 0.024), 0.05, wander=0.015, chamfer=0.007, broken=ends)
        z += wide
    for x in (-0.72, 0.72):
        b.beam("Wood", (x, -0.15, -1), (x, -0.15, 1), 0.14, 0.20, chamfer=0.012, tone=3)


@piece("floor/loft")
def loft(b):
    """A bay of upper floor: like a room's, with a face of boards below its joists."""
    room_floor(b, False)


@piece("foot/stone", x0=-1.0, x1=1.0)
@piece("foot/stone_half", x0=-0.5, x1=0.5)
def foot_stone(b, x0, x1):
    """The plinth under a wall: from the floor at Y = 0 down into the ground."""
    rubble(b, x0, x1, -1.1, -0.05, [], 0.02, sizes=(0.2, 0.36), proud=0.06)
    b.flat("Rubble", [(x0, -0.05, 0.05), (x1, -0.05, 0.05), (x1, -0.05, -0.4), (x0, -0.05, -0.4)], along=(1, 0, 0), tone=4)


@piece("foot/corner")
def foot_corner(b):
    y = -1.1
    while y < -0.06:
        high = b.r.uniform(0.26, 0.38)
        if -0.05 - y - high < 0.16:
            high = -0.05 - y
        b.block("Stone", (-0.13, y + high / 2, -0.13), (b.r.uniform(0.44, 0.54), high - 0.01, b.r.uniform(0.44, 0.54)), 0.035, wander=0.04)
        y += high


@piece("foot/pile")
def foot_pile(b):
    b.log((0, -1.5, 0), (0, -0.16, 0), 0.12, "Wood", taper=0.95, sides=9, steps=2)
    b.lump("Stone", (0, -0.62, 0), (0.62, 0.34, 0.56), rings=4)


@piece("foot/steps", count=3)
@piece("foot/steps_five", count=5)
def steps(b, count):
    """Wooden steps down from a floor's edge at the origin, towards +Z. The first tread lies one rise below the floor."""
    rise, run = 0.16, 0.28
    for x in (-0.55, 0.55):
        b.board("Wood", (x + 0.02, -0.12, 0.0), (x + 0.02, -rise * count - 0.24, run * count + 0.06), (-1, 0, 0), 0.26, 0.045)
    for k in range(count):
        y, z = -rise * (k + 1), run * (k + 0.5)
        for part in (-0.07, 0.075):
            b.board("Wood", (-0.62, y - 0.04, z + part), (0.62, y - 0.04, z + part + b.r.uniform(-0.01, 0.01)), (0, 1, 0), 0.135, 0.04, wander=0.02, chamfer=0.008)


@piece("foot/step_stone")
def step_stone(b):
    for y, z, wide in ((-0.12, 0.2, 1.3), (-0.28, 0.5, 1.5), (-0.44, 0.8, 1.6)):
        b.block("Stone", (b.r.uniform(-0.05, 0.05), y, z), (wide, 0.2, 0.42), 0.03, wander=0.03)


@piece("foot/stair")
def stair(b):
    """A steep stair up one storey: its foot at the origin, its head at Y = 2.6, Z = -2.4."""
    count, rise, run = 12, STOREY / 12, 0.2
    for x in (-0.42, 0.42):
        b.board("Wood", (x + 0.02, 0.0, 0.05), (x + 0.02, STOREY, -run * count + 0.05), (-1, 0, 0), 0.24, 0.045)
    for k in range(count):
        b.board("Wood", (-0.40, rise * (k + 1) - 0.035, -run * (k + 0.5)), (0.40, rise * (k + 1) - 0.035, -run * (k + 0.5)), (0, 1, 0), 0.24, 0.035, chamfer=0.006)
    for x in (-0.46,):
        b.beam("Wood", (x, 0.0, -0.05), (x, 1.0, -0.05), 0.07, 0.07, up=(0, 0, 1))
        b.beam("Wood", (x, STOREY, -run * count + 0.1), (x, STOREY + 0.9, -run * count + 0.1), 0.07, 0.07, up=(0, 0, 1))
        b.beam("Wood", (x, 0.95, -0.02), (x, STOREY + 0.85, -run * count + 0.12), 0.06, 0.05)


@piece("foot/ladder")
def ladder(b):
    """A ladder of one storey that leans on what is behind it: foot at the origin, head at Z = -0.6."""
    for x in (-0.2, 0.2):
        b.log((x, -0.05, 0), (x, 2.9, -0.68), 0.032, "Wood", sides=7, steps=2, bend=0.006)
    for k in range(10):
        t = (k + 0.7) / 10.4
        b.tube("Wood", [(-0.25, 2.95 * t, -0.68 * t), (0.25, 2.95 * t, -0.68 * t)], 0.017, 6)


# Roofs. ----------------------------------------------------------------------------------------------

OVER = 0.42


def slope():
    """Its X runs along the eaves, its Y up the roof, its Z out of it."""
    return turn("X", SLOPE - 90)


def length(run):
    return run * math.hypot(1, RISE)


def shakes(b, x0, x1, s0, s1, lost):
    """Split shingles from the eaves to the ridge, each row over two others."""
    show, long, row = 0.165, 0.42, 0
    s = s0
    while s < s1 - 0.02:
        x = x0 - (b.r.uniform(0, 0.1) if x0 > -1 or x1 < 1 else 0)
        while x < x1 - 0.005:
            wide = b.r.uniform(0.09, 0.21)
            if x1 - x - wide < 0.07:
                wide = x1 - x
            middle = x + wide / 2
            if not lost(middle, s + 0.1) and b.r.random() > 0.012:
                low = s + b.r.uniform(-0.022, 0.018)
                top = min(s + long, s1 + 0.02)
                lift, thick = 0.040 + b.r.uniform(0, 0.012), b.r.uniform(0.011, 0.019)
                a, c, skew = x + 0.003, x + wide - 0.003, b.r.uniform(-0.012, 0.012)
                p = [b.point(q) for q in (
                    (a, low, lift), (c, low + skew, lift), (c, low + skew, lift + thick), (a, low, lift + thick), (c, top, 0.016), (a, top, 0.016),
                )]
                tone, u, v = b.tone(), b.r.uniform(0, 1), b.r.uniform(0, 1)
                b.face("Shake", [p[3], p[2], p[4], p[5]], [(u, v), (u + wide, v), (u + wide, v + long), (u, v + long)], tone)
                b.face("Shake", [p[0], p[1], p[2], p[3]], [(u, v), (u + wide, v), (u + wide, v + thick), (u, v + thick)], tone, DARK)
                b.face("Shake", [p[1], p[4], p[2]], [(u, v), (u, v + long), (u + thick, v)], tone, DARK)
                b.face("Shake", [p[0], p[3], p[5]], [(u, v), (u + thick, v), (u, v + long)], tone, DARK)
            x += wide
        s += show
        row += 1


def sheets(b, x0, x1, s0, s1, lost):
    """Wavy iron sheets, two lengths one over the other, each with its own small tilt."""
    wave, wide = 0.0762, 0.70
    lengths = [(s0, s1)] if s1 - s0 < 2.6 else [(s0 + (s1 - s0) * 0.46, s1), (s0, s0 + (s1 - s0) * 0.46 + 0.12)]
    count = max(1, round((x1 - x0) / 0.667))
    for order, (low, high) in enumerate(lengths):
        for n in range(count):
            a = x0 + (x1 - x0) * n / count - (0.02 if n else 0)
            c = x0 + (x1 - x0) * (n + 1) / count + (0.02 if n < count - 1 else 0)
            if lost((a + c) / 2, (low + high) / 2):
                continue
            slip, tilt = b.r.uniform(-0.05, 0.02) if order == len(lengths) - 1 else 0, b.r.uniform(-0.006, 0.006)
            curl = b.r.uniform(0.03, 0.12) if b.r.random() < 0.18 else 0.0
            segments = max(4, round((c - a) / wave * 4))
            rows = 3 if curl else 1
            rings, tone = [], b.tone()
            for row in range(rows + 1):
                t = row / rows
                s = low + slip + (high - low - slip) * t
                lift = 0.030 + 0.012 * (order + 0) + curl * (1 - t) ** 3
                rings.append([
                    (a + (c - a) * k / segments + tilt * t, s, lift + 0.009 * math.cos(math.tau * (a + (c - a) * k / segments) / wave) + (curl * 0.6 * (k / segments) ** 2 * (1 - t) ** 2))
                    for k in range(segments + 1)
                ])
            b.loft("Rust", rings, closed=False, tone=tone, crease=80)
            b.loft("Rust", [[(x, y, z - 0.002) for x, y, z in ring[::-1]] for ring in rings], closed=False, tone=tone, crease=80, kind=BARE)


def roof(b, cover, run, form):
    """One bay of one slope. Its broken form has a hole through which the rafters show."""
    long = length(run)
    hole = (b.r.uniform(-0.3, 0.3), long * b.r.uniform(0.35, 0.6), 0.62, 0.8) if form == "broken" else None
    phase = b.r.uniform(0, 6)

    def lost(x, s, grow=1.0):
        if not hole:
            return False
        x, s = (x - hole[0]) / hole[2] / grow, (s - hole[1]) / hole[3] / grow
        angle = math.atan2(s, x)
        return math.hypot(x, s) < 1 + 0.2 * math.sin(angle * 3 + phase) + 0.12 * math.sin(angle * 7)

    with b.at(slope()):
        for x in (-0.5, 0.5):
            torn = hole and x > 0
            for a, c in ((-OVER + 0.04, hole[1] - 0.2), (hole[1] + 0.45, long)) if torn else ((-OVER + 0.04, long),):
                if c - a > 0.1:
                    b.beam("Wood", (x, a, -0.085), (x, c, -0.085), 0.06, 0.13, up=(0, 0, 1), chamfer=0.004, sag=0.0)
        # Laths under the cover: seen from inside and through the hole.
        s = -OVER + 0.08
        while s < long:
            for a, c in spans(-1, 1, [(hole[0] - 0.35 + b.r.uniform(-0.2, 0.2), hole[0] + 0.45 + b.r.uniform(-0.2, 0.2))] if hole and abs(s - hole[1]) < 0.55 and b.r.random() < 0.7 else []):
                b.board("Wood", (a, s, -0.02), (c, s, -0.02), (0, 0, 1), 0.11, 0.022, chamfer=0.003, broken=(a > -1, c < 1))
            s += 0.3
        if cover == "shake":
            shakes(b, -1, 1, -OVER, long, lost)
            cells, tall = 8, max(4, round((long + OVER) / 0.3))
            for n in range(tall):
                for k in range(cells) if hole else (0,):
                    a, c = (-1 + 2 * k / cells, -1 + 2 * (k + 1) / cells) if hole else (-1, 1)
                    low, high = -OVER + (long + OVER) * n / tall, -OVER + (long + OVER) * (n + 1) / tall
                    if hole and lost((a + c) / 2, (low + high) / 2, 1.05):
                        continue
                    if not hole and n:
                        continue
                    high = high if hole else long
                    b.flat("Shake", [(a, low, 0.012), (a, high, 0.012), (c, high, 0.012), (c, low, 0.012)], along=(0, 1, 0), tone=3, kind=DARK, shift=(0, 0))
        else:
            sheets(b, -1, 1, -OVER, long, lambda x, s: hole is not None and b.r.random() < 0.5)


def verge(b, cover, run, side):
    """The strip of roof that hangs over a gable, with the board that closes it. `side` 1 for the +X end of a slope to +Z."""
    long, wide = length(run), 0.28
    with b.at(scale(side, 1, 1), slope()):
        b.beam("Wood", (wide - 0.06, -OVER + 0.04, -0.07), (wide - 0.06, long, -0.07), 0.05, 0.10, up=(0, 0, 1), chamfer=0.004)
        for s in range(int(long / 0.6) + 1):
            b.board("Wood", (-0.1, s * 0.6 - 0.3, -0.02), (wide - 0.02, s * 0.6 - 0.3, -0.02), (0, 0, 1), 0.10, 0.022, chamfer=0.003)
        if cover == "shake":
            shakes(b, 0.0, wide, -OVER, long, lambda *_: False)
            b.flat("Shake", [(0, -OVER, 0.012), (0, long, 0.012), (wide, long, 0.012), (wide, -OVER, 0.012)], along=(0, 1, 0), tone=3, kind=DARK)
        else:
            sheets(b, 0.0, wide, -OVER, long, lambda *_: False)
        b.board("Paint", (wide - 0.012, -OVER - 0.02, -0.045), (wide - 0.012, long + 0.03, -0.045), (1, 0, 0), 0.20, 0.028, chamfer=0.006, wander=0.01)


for _cover in ("shake", "sheet"):
    for _run in (2, 3, 4):
        for _form in ("a", "b", "broken"):
            piece(f"roof/{_cover}_{_run}_{_form}", cover=_cover, run=_run, form=_form)(roof)
        piece(f"roof/{_cover}_{_run}_left", cover=_cover, run=_run, side=-1)(verge)
        piece(f"roof/{_cover}_{_run}_right", cover=_cover, run=_run, side=1)(verge)


@piece("roof/shake_ridge")
def ridge_boards(b):
    """The cap on the ridge line, one bay long."""
    for side in (-1, 1):
        with b.at(scale(1, 1, side), slope()):
            b.board("Wood", (-1, -0.075, 0.055), (1, -0.075, 0.055), (0, 0, 1), 0.19, 0.024, wander=0.02, chamfer=0.006)
    b.beam("Wood", (-1, -0.13, 0), (1, -0.13, 0), 0.05, 0.16, chamfer=0.004)


@piece("roof/sheet_ridge")
def ridge_iron(b):
    points = [(0.21, -0.125), (0.055, 0.02), (0.03, 0.062), (0, 0.075), (-0.03, 0.062), (-0.055, 0.02), (-0.21, -0.125)]
    ring = lambda x, d: [(x, y + d, z) for z, y in points]
    b.loft("Rust", [ring(-1, 0), ring(0, 0.004), ring(1, 0)], closed=False, crease=70)
    b.loft("Rust", [ring(-1, -0.003)[::-1], ring(1, -0.003)[::-1]], closed=False, crease=70)
    b.beam("Wood", (-1, -0.13, 0), (1, -0.13, 0), 0.05, 0.16, chamfer=0.004)


@piece("beam/tie_4", long=4)
@piece("beam/tie_6", long=6)
@piece("beam/tie_8", long=8)
def tie(b, long):
    """A roof truss: the tie across the house at the top of its walls, along X, with its king post."""
    b.beam("Wood", (-long / 2, 0.02, 0), (long / 2, 0.02, 0), 0.14, 0.18, chamfer=0.014, wander=0.03, steps=3)
    high = RISE * long / 2
    b.beam("Wood", (0, 0.1, 0), (0, high - 0.12, 0), 0.12, 0.12, up=(0, 0, 1))
    for side in (-1, 1):
        b.beam("Wood", (side * 0.08, 0.25, 0), (side * long * 0.24, high * 0.5, 0), 0.08, 0.10)


@piece("beam/post", look="Wood", braces=(1, -1))
@piece("beam/post_painted", look="Paint", braces=(1, -1))
@piece("beam/post_end", look="Paint", braces=(1,))
def post(b, look, braces):
    """A porch post with a brace to each side it has a beam on. The one for an end has a brace to +X only."""
    b.beam(look, (0, 0, 0), (0, 2.2, 0), 0.12, 0.12, up=(0, 0, 1), chamfer=0.012, wander=0.02, steps=2)
    for way in braces:
        b.beam(look, (0, 1.75, 0), (way * 0.42, 2.16, 0), 0.07, 0.09, up=(0, 0, 1))


@piece("beam/plate")
def plate(b):
    b.beam("Wood", (-1, 0, 0), (1, 0, 0), 0.12, 0.16, chamfer=0.01, wander=0.02)


@piece("beam/pole")
def pole(b):
    """A peeled pole one metre long up from the origin, for legs and braces of any length."""
    b.log((0, 0, 0), (0, 1, 0), 0.5, "Wood", taper=1.0, sides=9, steps=1, bend=0)


@piece("beam/timber")
def timber(b):
    """A squared timber: a metre along Y, a metre thick, to be stretched."""
    b.beam("Wood", (0, 0, 0), (0, 1, 0), 1, 1, up=(0, 0, 1), chamfer=0.09)


# Chimneys. -------------------------------------------------------------------------------------------


def stack(b, wide, deep, y0, y1, sizes=(0.17, 0.30)):
    """A square shaft of stones round the Y axis."""
    for degrees, across, out in ((0, wide, deep), (90, deep, wide), (180, wide, deep), (270, deep, wide)):
        with b.at(turn("Y", degrees), move(0, 0, out / 2)):
            rubble(b, -across / 2, across / 2, y0, y1, [], 0, rich=False, sizes=sizes, proud=0.045, core="Mortar")


@piece("chimney/foot")
def chimney_foot(b):
    """The broad base outside a gable, two shoulders in: Y from -0.9 to a storey."""
    stack(b, 1.4, 0.8, -1.1, 1.5)
    with b.at(move(0, 1.5, 0)):
        for side in (-1, 1):
            b.flat("Mortar", [(side * 0.7, 0, 0.4), (side * 0.7, 0, -0.4), (side * 0.38, 0.4, -0.4), (side * 0.38, 0.4, 0.4)][:: side], tone=6)
    stack(b, 0.76, 0.76, 1.5, STOREY)


@piece("chimney/shaft")
def chimney_shaft(b):
    stack(b, 0.76, 0.76, 0, STOREY)


@piece("chimney/head")
def chimney_head(b):
    stack(b, 0.70, 0.70, 0, 0.7)
    for y, wide in ((0.72, 0.86), (0.80, 0.94)):
        b.block("Stone", (0, y, 0), (wide, 0.09, wide), 0.02, wander=0.02)
    b.lathe("Rust", [(0.13, 0.82), (0.125, 1.12), (0.15, 1.14), (0.15, 1.18), (0.11, 1.18), (0.10, 0.84)], 12)


@piece("chimney/pipe")
def stovepipe(b):
    b.lathe("Rust", [(0.075, 0), (0.075, 1.15)], 12)
    b.lathe("Rust", [(0.085, 0.62), (0.085, 0.67)], 12)
    b.lathe("Rust", [(0.17, 1.24), (0.0, 1.34)], 12, crease=30)
    b.lathe("Rust", [(0.0, 1.235), (0.17, 1.238)][::-1], 12)
    for k in range(3):
        a = math.tau * k / 3
        b.tube("Rust", [(math.sin(a) * 0.075, 1.05, math.cos(a) * 0.075), (math.sin(a) * 0.1, 1.25, math.cos(a) * 0.1)], 0.006, 4)


@piece("chimney/hearth")
def hearth(b):
    """An open fireplace that stands before a wall: its back at Z = 0, its mouth to +Z."""
    for x in (-0.6, 0.6):
        b.block("Stone", (x, 0.5, 0.3), (0.3, 1.0, 0.6), 0.03, wander=0.03)
    b.block("Stone", (0, 1.1, 0.3), (1.6, 0.22, 0.68), 0.03, wander=0.02)
    b.block("Wood", (0, 1.26, 0.32), (1.8, 0.09, 0.78), 0.012)
    b.flat("Rust", [(-0.46, 0, 0.05), (0.46, 0, 0.05), (0.46, 1, 0.05), (-0.46, 1, 0.05)], kind=DARK)
    b.block("Stone", (0, 0.02, 0.5), (1.5, 0.08, 1.0), 0.02, wander=0.02)
    for k in range(4):
        b.log((b.r.uniform(-0.3, -0.15), 0.12 + 0.05 * (k % 2), 0.2 + 0.07 * k), (b.r.uniform(0.15, 0.3), 0.12 + 0.05 * (k % 2), 0.22 + 0.06 * k), 0.045, sides=7, steps=1)


# Windows and doors. The outside of the wall is Z = 0 as before. --------------------------------------


def window_frame(b, h=WINDOW, casing=True):
    x0, x1, y0, y1 = h
    if casing:
        for x in (x0 - 0.045, x1 + 0.045):
            b.board("Paint", (x, y0 - 0.05, 0.03), (x, y1 + 0.02, 0.03), (0, 0, 1), 0.10, 0.026, wander=0.01)
        b.board("Paint", (x0 - 0.13, y1 + 0.065, 0.03), (x1 + 0.13, y1 + 0.065, 0.03), (0, 0, 1), 0.12, 0.032)
        b.block("Paint", (0, y1 + 0.135, 0.05), (x1 - x0 + 0.3, 0.025, 0.09), 0.006)
    b.block("Paint", (0, y0 - 0.025, 0.04), (x1 - x0 + 0.22, 0.045, 0.17), 0.008)
    for x in (x0 + 0.02, x1 - 0.02):
        b.block("Paint", (x, (y0 + y1) / 2, -0.05), (0.04, y1 - y0, 0.11), 0.004)
    for y in (y0 + 0.02, y1 - 0.02):
        b.block("Paint", ((x0 + x1) / 2, y, -0.05), (x1 - x0 - 0.08, 0.04, 0.11), 0.004)


def sash(b, h=WINDOW, across=2, down=3, z=-0.05, lost=0.0, bars=1.0):
    """Two sashes of small panes. `lost` is the share of panes gone, most of them with shards left in the frame."""
    x0, x1, y0, y1 = h[0] + 0.04, h[1] - 0.04, h[2] + 0.04, h[3] - 0.04
    for x in (x0 + 0.02, x1 - 0.02):
        b.block("Paint", (x, (y0 + y1) / 2, z), (0.045, y1 - y0, 0.036), 0.004)
    for y in (y0 + 0.028, y1 - 0.02):
        b.block("Paint", ((x0 + x1) / 2, y, z), (x1 - x0 - 0.08, 0.05, 0.036), 0.004)
    pane_x = [x0 + 0.04 + (x1 - x0 - 0.08) * k / across for k in range(across + 1)]
    pane_y = [y0 + 0.05 + (y1 - y0 - 0.09) * k / down for k in range(down + 1)]
    for x in pane_x[1:-1]:
        if b.r.random() < bars:
            b.block("Paint", (x, (y0 + y1) / 2, z), (0.022, y1 - y0 - 0.09, 0.028), 0.004)
    for y in pane_y[1:-1]:
        if b.r.random() < bars:
            b.block("Paint", ((x0 + x1) / 2, y, z), (x1 - x0 - 0.08, 0.022, 0.028), 0.004)
    for a, c in zip(pane_x, pane_x[1:]):
        for low, high in zip(pane_y, pane_y[1:]):
            lean = b.r.uniform(-0.003, 0.003)
            corners = [vec(a, low, z + lean), vec(c, low, z), vec(c, high, z - lean), vec(a, high, z)]
            if b.r.random() < lost:
                if b.r.random() < 0.3:
                    continue
                # Shards that still hold in the corners.
                middle = vec((a + c) / 2 + b.r.uniform(-0.04, 0.04), (low + high) / 2 + b.r.uniform(-0.04, 0.04), z)
                for k in range(4):
                    if b.r.random() < 0.7:
                        p, q = corners[k], corners[(k + 1) % 4]
                        tip = p + (middle - p) * b.r.uniform(0.35, 0.95)
                        edge = p + (q - p) * b.r.uniform(0.4, 1.0)
                        b.flat("Glass", [p, edge, tip])
            else:
                b.flat("Glass", corners, along=(0, 1, 0))


@piece("window/whole", lost=0.0)
@piece("window/broken", lost=0.6)
@piece("window/empty", lost=None)
def window(b, lost):
    window_frame(b)
    if lost is not None:
        sash(b, lost=lost, bars=0.75 if lost else 1)


@piece("window/deep", lost=0.0)
@piece("window/deep_broken", lost=0.7)
def window_deep(b, lost):
    """The same without boards round it, for the depth of a stone wall."""
    with b.at(move(0, 0, -0.17)):
        window_frame(b, casing=False)
        sash(b, lost=lost, bars=0.8 if lost else 1)


@piece("window/boarded")
def window_boarded(b):
    window_frame(b)
    sash(b, lost=0.8, bars=0.7)
    y = WINDOW[2] + 0.02
    while y < WINDOW[3] - 0.05:
        wide = b.r.uniform(0.13, 0.2)
        if b.r.random() < 0.86:
            tilt = b.r.uniform(-0.035, 0.035)
            b.board("Wood", (-0.58 - b.r.uniform(0, 0.12), y + wide / 2 - tilt, 0.056), (0.58 + b.r.uniform(0, 0.12), y + wide / 2 + tilt, 0.056), (0, 0, 1), wide, 0.022, wander=0.02, bow=b.r.uniform(0, 0.01))
        y += wide + b.r.uniform(0.01, 0.07)


@piece("window/loft")
def window_loft(b):
    window_frame(b, LOFT)
    sash(b, LOFT, 2, 2, lost=0.15)


@piece("window/shutter")
def shutter(b):
    """One leaf, hinged at the origin: X to 0.46, Y from 0 to 1.1."""
    for k in range(3):
        b.board("Paint", (0.08 + 0.15 * k, 0, 0), (0.08 + 0.15 * k, 1.1, 0), (0, 0, 1), 0.147, 0.02, wander=0.01)
    for y in (0.18, 0.92):
        b.board("Paint", (0.01, y, 0.02), (0.45, y, 0.02), (0, 0, 1), 0.09, 0.02)
        b.board("Rust", (0.0, y + 0.06, 0.02), (0.3, y + 0.06, 0.02), (0, 0, 1), 0.03, 0.005, chamfer=0.001)


@piece("door/frame", casing=True)
@piece("door/frame_deep", casing=False)
def door_frame(b, casing):
    x0, x1, _, y1 = DOOR
    z = 0.0 if casing else -0.2
    with b.at(move(0, 0, z)):
        if casing:
            for x in (x0 - 0.05, x1 + 0.05):
                b.board("Paint", (x, -0.02, 0.03), (x, y1 + 0.02, 0.03), (0, 0, 1), 0.12, 0.028)
            b.board("Paint", (x0 - 0.14, y1 + 0.075, 0.03), (x1 + 0.14, y1 + 0.075, 0.03), (0, 0, 1), 0.14, 0.034)
            b.block("Paint", (0, y1 + 0.155, 0.055), (x1 - x0 + 0.34, 0.03, 0.11), 0.008)
        for x in (x0 + 0.02, x1 - 0.02):
            b.block("Paint", (x, y1 / 2, -0.055), (0.045, y1, 0.13), 0.005)
        b.block("Paint", (0, y1 - 0.02, -0.055), (x1 - x0 - 0.08, 0.045, 0.13), 0.005)
        b.block("Wood", (0, 0.012, -0.03), (x1 - x0 + 0.1, 0.035, 0.22), 0.01)


def strap(b, y, long, z):
    b.board("Rust", (0.0, y, z), (long, y, z), (0, 0, 1), 0.045, 0.006, chamfer=0.001, taper=0.55)
    b.tube("Rust", [(-0.005, y - 0.04, z), (-0.005, y + 0.04, z)], 0.011, 6)


@piece("door/plank", torn=False)
@piece("door/plank_broken", torn=True)
def door_plank(b, torn):
    """A leaf hinged at the origin: X to 0.9, its outside to +Z."""
    for k in range(5):
        x = 0.095 + 0.178 * k
        low, ends = 0.02, (False, False)
        if torn and k in (1, 3):
            if k == 3:
                continue
            low, ends = 0.7, (True, False)
        b.board("Paint", (x, low, -0.012), (x, 1.98, -0.012), (0, 0, 1), 0.175, 0.026, wander=0.006, broken=ends, steps=2)
    for y in (0.3, 1.02, 1.74):
        b.board("Paint", (0.03, y, -0.012), (0.87, y, -0.012), (0, 0, -1), 0.14, 0.026)
    b.board("Paint", (0.08, 0.38, -0.012), (0.80, 0.95, -0.012), (0, 0, -1), 0.11, 0.024)
    b.board("Paint", (0.08, 1.10, -0.012), (0.80, 1.67, -0.012), (0, 0, -1), 0.11, 0.024)
    for y in (0.3, 1.74):
        strap(b, y, 0.55, 0.014)
    b.tube("Rust", [(0.82, 0.93, 0.014), (0.82, 0.95, 0.05), (0.82, 1.09, 0.05), (0.82, 1.11, 0.014)], 0.008, 6)


@piece("door/panel")
def door_panel(b):
    for x, wide in ((0.06, 0.11), (0.84, 0.11)):
        b.block("Paint", (x, 1.0, 0), (wide, 1.96, 0.045), 0.005)
    for y, high in ((0.13, 0.22), (0.92, 0.16), (1.90, 0.16)):
        b.block("Paint", (0.45, y, 0), (0.67, high, 0.044), 0.005)
    b.block("Paint", (0.45, 1.0, 0), (0.10, 1.74, 0.042), 0.005)
    for x in (0.255, 0.645):
        for y0, y1 in ((0.24, 0.84), (1.0, 1.82)):
            b.block("Paint", (x, (y0 + y1) / 2, 0), (0.30, y1 - y0, 0.02), 0.004)
            b.block("Paint", (x, (y0 + y1) / 2, 0), (0.20, y1 - y0 - 0.12, 0.032), 0.008)
    for z in (0.045, -0.045):
        b.lump("Rust", (0.83, 0.98, z), (0.055, 0.055, 0.05), seed=3, rough=0, square=0, rings=6, sides=8)
        b.tube("Rust", [(0.83, 0.98, 0), (0.83, 0.98, z)], 0.012, 6)


@piece("door/barn")
def door_barn(b):
    """One of two leaves, hinged at the origin: X to 0.98, 2.4 high. Stretch it for a wider gate."""
    for k in range(5):
        x = 0.098 + 0.196 * k
        b.board("Paint", (x, 0.03, 0), (x, 2.40, 0), (0, 0, 1), 0.19, 0.026, wander=0.01, steps=2, bow=0.004)
    for y in (0.16, 1.22, 2.27):
        b.board("Paint", (0.01, y, 0.026), (0.97, y, 0.026), (0, 0, 1), 0.17, 0.026)
    for x in (0.075, 0.905):
        b.board("Paint", (x, 0.25, 0.026), (x, 1.13, 0.026), (0, 0, 1), 0.13, 0.025)
        b.board("Paint", (x, 1.31, 0.026), (x, 2.18, 0.026), (0, 0, 1), 0.13, 0.025)
    b.board("Paint", (0.14, 0.27, 0.026), (0.84, 1.11, 0.026), (0, 0, 1), 0.13, 0.024)
    b.board("Paint", (0.84, 1.33, 0.026), (0.14, 2.16, 0.026), (0, 0, 1), 0.13, 0.024)
    for y in (0.16, 2.27):
        strap(b, y, 0.7, 0.053)


@piece("wall/gate_4", wide=4)
def gate_wall(b, wide):
    """The two bays round a barn's gate: an opening 2.8 wide and 2.4 high, with boards beside and over it."""
    holes = [(-1.4, 1.4, -0.2, 2.42)]
    upright(b, "Paint", -wide / 2, wide / 2, -0.12, STOREY, holes, gone=0.02)
    for x in (-1.45, 1.45):
        b.beam("Wood", (x, 0, -0.06), (x, STOREY, -0.06), 0.12, 0.12, up=(0, 0, 1))
    b.beam("Wood", (-wide / 2, STOREY - 0.08, -0.07), (wide / 2, STOREY - 0.08, -0.07), 0.14, 0.16)
    for x in (-1.43, 1.43):
        b.board("Paint", (x, -0.02, 0.026), (x, 2.45, 0.026), (0, 0, 1), 0.13, 0.026)
    b.board("Paint", (-1.55, 2.48, 0.026), (1.55, 2.48, 0.026), (0, 0, 1), 0.14, 0.028)
