"""What people built outdoors: piers, bridges, the lighthouse, mast and tank, fences, dry stone walls, gates."""
import math

from kitlib import BARE, DARK, KEPT, TAU, move, piece, scale, turn, vec
from shell import plane, rubble, window_frame, sash

# Piers. A deck bay is `floor/deck_*`. ----------------------------------------------------------------


@piece("pier/pile", long=4.0)
@piece("pier/pile_long", long=9.0)
def pile(b, long):
    """A round pile whose head is at Y = 0.9 over the deck and whose foot is `long` below it."""
    path = [vec(b.r.uniform(-0.01, 0.01), 0.9 - (long + 0.9) * k / 6, b.r.uniform(-0.01, 0.01)) for k in range(7)]
    b.tube("Wood", path[::-1], [0.17, 0.165, 0.16, 0.16, 0.155, 0.15, 0.145], 11, cap_look="Endgrain", wander=0.03)
    b.tube("Rope", [vec(math.sin(TAU * t / 10) * 0.165, 0.45 + 0.028 * t / 10, math.cos(TAU * t / 10) * 0.165) for t in range(41)], 0.014, 5)


@piece("pier/pile_low")
def pile_low(b):
    """The same, cut off below the deck, for the middle rows."""
    b.tube("Wood", [vec(0, -4 + 3.76 * k / 4, 0) for k in range(5)], [0.17, 0.165, 0.16, 0.155, 0.15], 10, cap_look="Endgrain", wander=0.03)


@piece("pier/bent")
def bent(b):
    """The cross timbers between two rows of piles 2 m apart: a cap under the deck and one brace."""
    b.beam("Wood", (-1.25, -0.36, 0.17), (1.25, -0.36, 0.17), 0.13, 0.22, chamfer=0.015, wander=0.02)
    b.beam("Wood", (-1.05, -2.3, -0.18), (1.05, -0.62, -0.18), 0.08, 0.18, chamfer=0.012)
    for x in (-1, 1):
        b.tube("Rust", [(x, -0.36, -0.2), (x, -0.36, 0.26)], 0.02, 6)


@piece("pier/rail", form="a")
@piece("pier/rail_broken", form="broken")
def pier_rail(b, form):
    """A bay of handrail on the +Z edge of a deck."""
    for x in (-1, 0):
        lean = b.r.uniform(-0.02, 0.02)
        b.beam("Wood", (x, -0.3, 0), (x + lean, 1.0, 0), 0.09, 0.09, up=(0, 0, 1), chamfer=0.01, wander=0.03)
    broken = form == "broken"
    b.board("Wood", (-1, 1.02, -0.07), (1, 1.02 - (0.35 if broken else 0), -0.07), (0, 1, 0), 0.14, 0.035, wander=0.02)
    if not broken:
        b.board("Wood", (-1, 0.55, 0.045), (1, 0.55, 0.045), (0, 0, 1), 0.11, 0.028, wander=0.02)
    else:
        b.board("Wood", (-1, 0.55, 0.045), (-0.2, 0.42, 0.045), (0, 0, 1), 0.11, 0.028, wander=0.02, broken=(False, True))


@piece("pier/ladder")
def pier_ladder(b):
    """Iron rungs down the side of a deck, from Y = 0.6 to -3."""
    for x in (-0.22, 0.22):
        b.tube("Rust", [(x, -3.0, 0.1), (x, 0.35, 0.1), (x, 0.6, 0.02), (x, 0.6, -0.25), (x, 0.0, -0.3)], 0.022, 7)
    for k in range(11):
        b.tube("Rust", [(-0.22, -2.9 + 0.29 * k, 0.1), (0.22, -2.9 + 0.29 * k, 0.1)], 0.014, 6)


@piece("pier/bollard")
def bollard(b):
    b.lathe("Rust", [(0.17, 0), (0.17, 0.03), (0.09, 0.06), (0.085, 0.24), (0.14, 0.30), (0.14, 0.35), (0.08, 0.38), (0, 0.385)], 14)


@piece("pier/slip")
def slip(b):
    """A bay of boat slip, 2 m along Z: two rails on sleepers, its top at Y = 0."""
    for z in (-0.7, 0.0, 0.7):
        b.log((-1.1, -0.16, z), (1.1, -0.16, z), 0.11, "Wood", steps=2, bend=0.01)
    for x in (-0.62, 0.62):
        b.beam("Wood", (x, 0, -1), (x, 0, 1), 0.14, 0.13, chamfer=0.014)
        b.board("Rust", (x, 0.065, -1), (x, 0.065, 1), (0, 1, 0), 0.06, 0.01, chamfer=0.002)


@piece("pier/crane")
def crane(b):
    """A small hand crane for the catch."""
    b.beam("Wood", (0, 0, 0), (0, 2.9, 0), 0.2, 0.2, up=(0, 0, 1), chamfer=0.02)
    b.beam("Wood", (0, 1.2, 0), (0, 2.75, 1.7), 0.11, 0.13, chamfer=0.012)
    b.beam("Wood", (0, 2.8, -0.2), (0, 2.8, 1.9), 0.12, 0.14, chamfer=0.012)
    with b.at(move(0, 1.0, 0.18), turn("Z", 90)):
        b.lathe("Rust", [(0.0, -0.16), (0.14, -0.16), (0.14, -0.13), (0.07, -0.12), (0.07, 0.12), (0.14, 0.13), (0.14, 0.16), (0.0, 0.16)], 12)
        b.lathe("Rope", [(0.09, -0.11), (0.11, 0.0), (0.09, 0.11)], 10)
    b.tube("Rope", [(0, 1.1, 0.24), (0, 2.68, 1.78), (0, 1.5, 1.82)], 0.012, 5)
    b.tube("Rust", [(0, 1.5, 1.82), (0, 1.42, 1.82), (0, 1.36, 1.86), (0, 1.33, 1.82), (0, 1.36, 1.78)], 0.012, 5)


# Bridges: three metres wide, bays of three metres along Z. -------------------------------------------


@piece("bridge/deck_a", torn=0.0)
@piece("bridge/deck_broken", torn=0.2)
def bridge_deck(b, torn):
    z = -1.5
    while z < 1.48:
        wide = min(b.r.uniform(0.2, 0.27), 1.5 - z)
        if 1.5 - z - wide < 0.12:
            wide = 1.5 - z
        if b.r.random() >= torn:
            b.board("Wood", (-1.62 - b.r.uniform(0, 0.06), -0.07, z + wide / 2), (1.62 + b.r.uniform(0, 0.06), -0.07, z + wide / 2), (0, 1, 0), wide - 0.018, 0.07, wander=0.012, chamfer=0.009, steps=2)
        z += wide
    # Two runs of planks for the wheels.
    for x in (-0.75, 0.75):
        for part in (-0.13, 0.13):
            b.board("Wood", (x + part, 0.0, -1.5), (x + part, 0.0, 1.5), (0, 1, 0), 0.24, 0.035, wander=0.015, steps=2)
    for x in (-1.2, 0, 1.2):
        b.beam("Wood", (x, -0.23, -1.5), (x, -0.23, 1.5), 0.2, 0.32, chamfer=0.02, tone=2)


@piece("bridge/bent")
def bridge_bent(b):
    """A trestle under the deck, 4 m high, its cap at Y = -0.4."""
    b.beam("Wood", (-1.9, -0.52, 0), (1.9, -0.52, 0), 0.26, 0.26, chamfer=0.02, wander=0.02)
    for foot, head in ((-1.75, -1.2), (-0.45, -0.4), (0.45, 0.4), (1.75, 1.2)):
        b.log((foot, -4.6, 0), (head, -0.64, 0), 0.15, "Wood", taper=0.9, steps=2, bend=0.004)
    b.beam("Wood", (-1.75, -3.6, 0.17), (1.4, -1.1, 0.17), 0.08, 0.2, chamfer=0.012)
    b.beam("Wood", (1.75, -3.6, -0.17), (-1.4, -1.1, -0.17), 0.08, 0.2, chamfer=0.012)


@piece("bridge/rail")
def bridge_rail(b):
    """A bay of railing on the +X edge."""
    for z in (-1.5, 0.0):
        b.beam("Wood", (1.72, -0.4, z), (1.72, 1.1, z), 0.13, 0.13, up=(0, 0, 1), chamfer=0.014, wander=0.02)
        b.beam("Wood", (2.15, -0.3, z), (1.75, 0.65, z), 0.08, 0.1, up=(0, 0, 1))
    b.beam("Wood", (1.72, 1.12, -1.5), (1.72, 1.12, 1.5), 0.17, 0.09, chamfer=0.014, wander=0.02, steps=2)
    b.beam("Wood", (1.64, 0.6, -1.5), (1.64, 0.6, 1.5), 0.05, 0.14, chamfer=0.01, wander=0.02, steps=2)


@piece("bridge/truss")
def bridge_truss(b):
    """One bay of a truss on the +X edge, for a span with nothing below it: a post, a brace and both chords."""
    b.beam("Wood", (1.85, -0.35, -1.5), (1.85, -0.35, 1.5), 0.2, 0.3, chamfer=0.02)
    b.beam("Wood", (1.85, 2.1, -1.5), (1.85, 2.1, 1.5), 0.2, 0.24, chamfer=0.02)
    b.beam("Wood", (1.85, -0.2, -1.5), (1.85, 2.0, -1.5), 0.17, 0.17, up=(0, 0, 1), chamfer=0.02)
    b.beam("Wood", (1.85, -0.2, -1.4), (1.85, 2.0, 1.4), 0.13, 0.17, up=(0, 1, 0), chamfer=0.016)
    b.beam("Wood", (1.80, 2.0, -1.4), (1.80, -0.2, 1.4), 0.07, 0.13, up=(0, 1, 0), chamfer=0.012)
    for y in (-0.35, 2.1):
        b.block("Rust", (1.85, y, -1.5), (0.23, 0.26, 0.34), 0.004)


@piece("bridge/truss_end")
def bridge_truss_end(b):
    """The slope that ends a truss, over the last bay: down towards +Z."""
    b.beam("Wood", (1.85, -0.35, -1.5), (1.85, -0.35, 1.5), 0.2, 0.3, chamfer=0.02)
    b.beam("Wood", (1.85, 2.1, -1.55), (1.85, -0.15, 1.35), 0.2, 0.24, chamfer=0.02)
    b.beam("Wood", (1.85, -0.2, -1.5), (1.85, 2.0, -1.5), 0.17, 0.17, up=(0, 0, 1), chamfer=0.02)
    b.beam("Wood", (1.85, -0.2, 0.0), (1.85, 0.9, 0.0), 0.12, 0.12, up=(0, 0, 1), chamfer=0.014)


@piece("bridge/abutment", cap=True)
@piece("bridge/abutment_low", cap=False)
def abutment(b, cap):
    """The stone the end of a bridge rests on: its face to +Z at Z = 0, its top at Y = -0.4. More without a cap go below."""
    with b.at(move(0, -2.9, 0)):
        rubble(b, -2.1, 2.1, 0, 2.5, [], 0, sizes=(0.26, 0.42), proud=0.07)
        if cap:
            b.block("Stone", (0, 2.58, -0.45), (4.5, 0.2, 1.1), 0.03, wander=0.02)
    for side in (-1, 1):
        with b.at(move(side * 2.1, -2.9, 0), turn("Y", 90 * side)):
            low, high = (-1.6, 0.0) if side < 0 else (0.0, 1.6)
            rubble(b, low, high, 0, 2.5, [], 0, sizes=(0.26, 0.42), proud=0.07)
    # Closed behind and above, for where the land does not reach.
    b.flat("Rubble", [(2.1, -2.9, -1.6), (-2.1, -2.9, -1.6), (-2.1, -0.4, -1.6), (2.1, -0.4, -1.6)], tone=4)
    b.flat("Rubble", [(-2.1, -0.4, -0.9), (2.1, -0.4, -0.9), (2.1, -0.4, -1.6), (-2.1, -0.4, -1.6)], tone=4)


# The lighthouse. A ring is 3 m high, a metre and a bit across at the scale it is modelled for; the next one is the same
# ring at 0.92 of the width, so one mesh makes the whole swept tower. ---------------------------------

RING, SHRINK, WALL = 3.0, 0.92, 0.42
SIDES = 32


def ring_wall(b, hole=None):
    """Whitewashed stone, 3 m high and 3 m in radius at its foot. `hole` is (half angle, low, high) at the front."""
    levels = 6

    def radius(y, inside=False):
        t = y / RING
        r = 3.0 * (1 + (SHRINK - 1) * t - 0.06 * t * (1 - t) * 0.5)
        return r - WALL if inside else r

    heights = sorted({RING * k / levels for k in range(levels + 1)} | ({hole[1], hole[2]} if hole else set()))
    angles = sorted({TAU * k / SIDES - math.pi for k in range(SIDES + 1)} | ({-hole[0], hole[0]} if hole else set()))
    around = 3.0 * TAU
    for inside in (False, True):
        ids = {}
        for n, y in enumerate(heights):
            for k, a in enumerate(angles[:-1]):
                r = radius(y, inside) + (0 if inside or n in (0, len(heights) - 1) else 0.010 * math.sin(a * 5 + n * 1.7) + b.r.uniform(-0.006, 0.006))
                ids[n, k] = b.point((math.sin(a) * r, y, math.cos(a) * r))
        for n in range(len(heights) - 1):
            for k in range(len(angles) - 1):
                a, c = angles[k], angles[k + 1]
                if hole and hole[1] - 1e-6 <= heights[n] and heights[n + 1] <= hole[2] + 1e-6 and a >= -hole[0] - 1e-6 and c <= hole[0] + 1e-6:
                    continue
                j = (k + 1) % (len(angles) - 1)
                corners = [ids[n, k], ids[n, j], ids[n + 1, j], ids[n + 1, k]]
                uvs = [(around * (q + math.pi) / TAU, y) for q, y in ((a, heights[n]), (c, heights[n]), (c, heights[n + 1]), (a, heights[n + 1]))]
                b.face("Mortar", corners[::-1] if inside else corners, uvs[::-1] if inside else uvs, 8 if inside else 7, KEPT, 60)
    if hole:
        half, low, high = hole
        p = lambda a, y, inside: vec(math.sin(a) * radius(y, inside), y, math.cos(a) * radius(y, inside))
        b.flat("Mortar", [p(-half, low, False), p(-half, low, True), p(-half, high, True), p(-half, high, False)], along=(0, 1, 0), tone=7)
        b.flat("Mortar", [p(half, low, True), p(half, low, False), p(half, high, False), p(half, high, True)], along=(0, 1, 0), tone=7)
        for a, c in zip(angles, angles[1:]):
            if a >= -half - 1e-6 and c <= half + 1e-6:
                b.flat("Mortar", [p(a, high, True), p(c, high, True), p(c, high, False), p(a, high, False)], along=(1, 0, 0), tone=7)
                b.flat("Stone", [p(a, low, False), p(c, low, False), p(c, low, True), p(a, low, True)], along=(1, 0, 0), tone=7)
    return radius


@piece("tower/ring")
def tower_ring(b):
    ring_wall(b)


@piece("tower/ring_window")
def tower_ring_window(b):
    radius = ring_wall(b, (0.13, 1.15, 2.05))
    with b.at(move(0, 0, radius(1.6) - 0.2)):
        h = (-0.38, 0.38, 1.15, 2.05)
        sash(b, h, 2, 3, z=0)
    b.block("Stone", (0, 1.11, radius(1.1) - 0.05), (0.98, 0.1, 0.3), 0.02)


@piece("tower/ring_door")
def tower_ring_door(b):
    radius = ring_wall(b, (0.18, 0.0, 2.1))
    for x in (-0.58, 0.58):
        b.block("Stone", (x * 1.02, 1.05, radius(1.0) - 0.02), (0.22, 2.1, 0.22), 0.02)
    b.block("Stone", (0, 2.2, radius(2.2) - 0.02), (1.5, 0.24, 0.26), 0.02)
    b.block("Stone", (0, -0.05, 3.1), (1.6, 0.16, 0.9), 0.02)


@piece("tower/foot")
def tower_foot(b):
    """The plinth: rough stone from the ground to the first ring."""
    b.lathe("Rubble", [(3.45, -1.2), (3.42, 0.0), (3.1, 0.02), (2.5, 0.02)], SIDES, tone=6, crease=30)
    y = -1.2
    while y < -0.05:
        high = min(b.r.uniform(0.28, 0.42), -y)
        if -y - high < 0.18:
            high = -y
        a = 0.0
        while a < TAU - 0.02:
            wide = min(b.r.uniform(0.35, 0.75) / 3.4, TAU - a)
            if TAU - a - wide < 0.08:
                wide = TAU - a
            middle = a + wide / 2
            b.stone("Stone", (math.sin(middle) * 3.40, y + high / 2, math.cos(middle) * 3.40), (math.sin(middle), 0, math.cos(middle)), (0, 1, 0), wide * 3.45, high - 0.01, 0.07)
            a += wide
        y += high


@piece("tower/stair")
def tower_stair(b):
    """Stone treads up the inside of a ring, sixteen in a turn of three quarters, and the iron rail beside them."""
    count, turned = 16, TAU * 0.75
    rail = []
    for k in range(count):
        a, y = turned * (k + 0.5) / count, RING * (k + 1) / count
        # Inside the wall at the ring's head, whatever the ring's own width.
        inner, outer = 0.95, 2.42
        with b.at(turn("Y", math.degrees(a)), move(0, y - 0.05, 0)):
            wide = turned / count
            section = lambda h: [(-math.sin(wide * 0.55) * inner, h, inner), (-math.sin(wide * 0.55) * outer, h, outer), (math.sin(wide * 0.55) * outer, h, outer), (math.sin(wide * 0.55) * inner, h, inner)]
            b.loft("Stone", [section(-0.12), section(0.05)], crease=30)
        rail.append(vec(math.sin(a) * 1.0, y + 0.95, math.cos(a) * 1.0))
        b.tube("Rust", [vec(math.sin(a) * 1.0, y, math.cos(a) * 1.0), rail[-1]], 0.011, 5)
    b.tube("Rust", rail, 0.02, 6)


@piece("tower/floor")
def tower_floor(b):
    """A floor of boards in a ring, 2.5 m in radius, with a gap for the stair over the last quarter turn and a bit."""
    count = 24
    for side, h in ((1, 0.0), (-1, -0.09)):
        for k in range(count):
            a, c = TAU * k / count, TAU * (k + 1) / count
            open_ = TAU * 0.42 <= a < TAU * 0.76
            p = lambda q, r: vec(math.sin(q) * r, h, math.cos(q) * r)
            if not open_:
                ring = [p(a, 0.95), p(a, 2.56), p(c, 2.56), p(c, 0.95)]
                b.flat("Plank", ring if side > 0 else ring[::-1], along=(0, 0, 1), tone=4, shift=(0, 0))
            middle = [p(a, 0.0), p(a, 0.95), p(c, 0.95)]
            b.flat("Plank", middle if side > 0 else middle[::-1], along=(0, 0, 1), tone=4, shift=(0, 0))


@piece("tower/gallery")
def tower_gallery(b):
    """The balcony round the lantern: radius 2.4, its floor at Y = 0, open to the stair within 1.4."""
    b.lathe("Mortar", [(1.4, 0.0), (1.4, -0.75), (1.75, -0.75), (1.8, -0.45), (2.25, -0.2), (2.42, -0.16), (2.42, 0.0), (1.4, 0.0)], SIDES, tone=7, crease=35)
    for y, r in ((1.05, 0.024), (0.7, 0.014), (0.36, 0.014)):
        b.tube("Rust", [vec(math.sin(TAU * k / 32) * 2.32, y, math.cos(TAU * k / 32) * 2.32) for k in range(33)], r, 6, closed=True)
    for k in range(16):
        a = TAU * k / 16
        b.tube("Rust", [vec(math.sin(a) * 2.32, 0, math.cos(a) * 2.32), vec(math.sin(a) * 2.32, 1.06, math.cos(a) * 2.32)], 0.018, 6)


@piece("tower/hatch")
def tower_hatch(b):
    """The floor of the lantern room: a sector of 130 degrees from +Z on towards +X. The stair comes up through the rest."""
    b.lathe("Plank", [(0.5, -0.07), (0.5, 0.0), (0.0, 0.0)], 16, tone=4)
    b.lathe("Plank", [(0.0, -0.07), (0.5, -0.07)], 16, tone=4, kind=DARK)
    count = 14
    a = math.radians(130)
    edge = [vec(0, 0, 0)] + [vec(math.sin(a * k / count) * 1.41, 0, math.cos(a * k / count) * 1.41) for k in range(count + 1)]
    b.flat("Plank", edge, along=(0, 0, 1), tone=4)
    b.flat("Plank", [p - vec(0, 0.07, 0) for p in edge[::-1]], along=(0, 0, 1), tone=6)
    for turned in (0, a):
        b.beam("Wood", (0.0, -0.06, 0.0), (math.sin(turned) * 1.4, -0.06, math.cos(turned) * 1.4), 0.1, 0.12)


@piece("tower/lantern")
def tower_lantern(b):
    """The lantern room on the gallery: iron and glass, radius 1.35, with its dome, ball and vane. The way out is at +Z."""
    faces, r = 10, 1.35
    corner = lambda k, y, reach=r: vec(math.sin(TAU * (k - 0.5) / faces) * reach, y, math.cos(TAU * (k - 0.5) / faces) * reach)
    for k in range(faces):
        b.beam("Paint", corner(k, 0.0), corner(k, 2.35), 0.06, 0.07, up=vec(*(corner(k, 0))), tone=3)
        if k == 0:
            continue
        for reach, y0, y1, thick in ((1.36, 0.0, 0.64, 0.09), (1.38, 0.62, 0.72, 0.2)):
            p, q = corner(k, y0, reach), corner(k + 1, y0, reach)
            b.beam("Paint", p + vec(0, (y1 - y0) / 2, 0), q + vec(0, (y1 - y0) / 2, 0), thick, y1 - y0, tone=3)
        b.beam("Paint", corner(k, 1.52), corner(k + 1, 1.52), 0.035, 0.035, tone=3)
        b.flat("Glass", [corner(k, 0.7), corner(k + 1, 0.7), corner(k + 1, 2.35), corner(k, 2.35)], along=(0, 1, 0))
    b.lathe("Paint", [(1.55, 2.33), (1.6, 2.42), (1.35, 2.62), (0.95, 2.95), (0.5, 3.2), (0.18, 3.32), (0.16, 3.5)], faces * 2, crease=45, tone=5)
    b.lathe("Paint", [(1.3, 2.36), (1.55, 2.33)], faces * 2, tone=5)
    b.flat("Paint", [vec(math.sin(TAU * k / faces) * 1.4, 2.37, math.cos(TAU * k / faces) * 1.4) for k in range(faces)][::-1], tone=5, kind=DARK)
    b.lump("Paint", (0, 3.6, 0), (0.34, 0.34, 0.34), seed=1, rough=0, square=0, rings=8, sides=12, tone=5)
    b.tube("Rust", [(0, 3.7, 0), (0, 4.5, 0)], 0.018, 6)
    b.board("Rust", (-0.35, 4.2, 0), (0.3, 4.2, 0), (0, 0, 1), 0.06, 0.008)


@piece("tower/lamp")
def tower_lamp(b):
    """The great lens in the lantern room: rings of glass round a small flame."""
    b.lathe("Rust", [(0.35, 0.0), (0.3, 0.1), (0.12, 0.2), (0.12, 0.85), (0.4, 0.95), (0.4, 1.0), (0, 1.0)], 14)
    profile = []
    for k in range(9):
        y, r = 1.0 + 0.11 * k, 0.40 - 0.10 * abs(k - 4) / 4 * abs(k - 4) / 4
        profile += [(r, y), (r + 0.045, y + 0.055)]
    b.lathe("Glass", [*profile, (0.28, 2.0), (0.0, 2.02)], 20, crease=20)
    b.lathe("Glow", [(0.0, 1.32), (0.07, 1.38), (0.06, 1.5), (0.0, 1.62)], 8)


# Masts and tanks. ------------------------------------------------------------------------------------


@piece("mast/section")
def mast_section(b):
    """Three metres of lattice mast, three legs 0.55 apart."""
    legs = [vec(math.sin(TAU * k / 3) * 0.32, 0, math.cos(TAU * k / 3) * 0.32) for k in range(3)]
    up = vec(0, 3, 0)
    for k in range(3):
        p, q = legs[k], legs[(k + 1) % 3]
        b.tube("Rust", [p, p + up], 0.026, 6)
        for n in range(6):
            y = vec(0, 0.5 * n, 0)
            b.tube("Rust", [p + y, q + y], 0.010, 4, caps=(False, False))
            a, c = (p, q) if n % 2 else (q, p)
            b.tube("Rust", [a + y, c + y + vec(0, 0.5, 0)], 0.010, 4, caps=(False, False))


@piece("mast/top")
def mast_top(b):
    """The aerials on the head of the mast."""
    b.tube("Rust", [(0, 0, 0), (0, 3.6, 0)], [0.03, 0.012], 7)
    for y, wide in ((0.6, 1.5), (0.95, 1.3), (1.3, 1.1)):
        b.tube("Rust", [(-wide / 2, y, 0.05), (wide / 2, y, 0.05)], 0.010, 5)
    b.tube("Rust", [(0, 0.95, -0.4), (0, 0.95, 1.1)], 0.014, 5)
    for z in (0.35, 0.65, 0.95):
        b.tube("Rust", [(-0.45, 0.95, z), (0.45, 0.95, z)], 0.008, 5)
    b.lathe("Rust", [(0.11, 2.0), (0.11, 2.12), (0.0, 2.14)], 10)


@piece("mast/dish")
def mast_dish(b):
    with b.at(turn("X", 78)):
        rings = [(0.05, 0.0), (0.35, 0.05), (0.62, 0.16), (0.8, 0.29)]
        b.lathe("Rust", rings, 20, crease=80, tone=2)
        b.lathe("Rust", [(r, y + 0.012) for r, y in rings[::-1]], 20, crease=80, tone=2)
        for k in range(3):
            a = TAU * k / 3
            b.tube("Rust", [(math.sin(a) * 0.7, 0.24, math.cos(a) * 0.7), (0, 0.72, 0)], 0.010, 5)
        b.lathe("Rust", [(0.05, 0.68), (0.06, 0.8), (0, 0.82)], 8)
    b.tube("Rust", [(0, 0, 0), (0, 0, -0.35)], 0.04, 7)


@piece("mast/wire")
def wire(b):
    """A guy wire one metre long up from the origin, to be stretched."""
    b.tube("Rust", [(0, 0, 0), (0, 1, 0)], 0.5, 5, caps=(False, False), kind=DARK)


@piece("mast/anchor")
def anchor(b):
    b.block("Mortar", (0, -0.1, 0), (0.7, 0.6, 0.7), 0.03, tone=6)
    b.tube("Rust", [(0, 0.15, 0), (0, 0.42, 0.0)], 0.02, 6)


@piece("mast/tank")
def tank(b):
    """A wooden water tank, its floor at Y = 0: 2.2 m high, 1.35 m in radius, hooped with iron, under a low cone."""
    staves = 30
    for k in range(staves):
        a = TAU * k / staves
        out = vec(math.sin(a), 0, math.cos(a))
        b.board("Wood", out * 1.31, out * 1.29 + vec(0, 2.2, 0), out, TAU * 1.33 / staves - 0.004, 0.045, chamfer=0.006)
    for y in (0.18, 0.5, 0.9, 1.4, 1.95):
        b.tube("Rust", [vec(math.sin(TAU * k / 30) * 1.365, y, math.cos(TAU * k / 30) * 1.365) for k in range(31)], 0.012, 5, closed=True)
    b.lathe("Shake", [(1.62, 2.16), (0.8, 2.62), (0.0, 3.05)], 18, crease=20, tone=4)
    b.lathe("Shake", [(0.0, 2.2), (1.62, 2.15)], 18, tone=4, kind=DARK)
    b.lathe("Wood", [(0.0, -0.02), (1.3, 0.0)], 18, tone=4)
    for x in (-0.9, -0.3, 0.3, 0.9):
        reach = math.sqrt(1.5**2 - x * x)
        b.beam("Wood", (x, -0.1, -reach), (x, -0.1, reach), 0.12, 0.18)
    b.tube("Rust", [(0, 0.2, 1.36), (0, 0.2, 1.75), (0, 0.1, 1.85), (0, -1.6, 1.85)], 0.05, 8)


# Fences. ---------------------------------------------------------------------------------------------


@piece("fence/rail_a", lost=())
@piece("fence/rail_b", lost=(1,))
@piece("fence/rail_broken", lost=(0, 2))
def fence_rail(b, lost):
    """Two metres of split rails from a post at X = -1. The next bay brings the next post."""
    b.beam("Wood", (-1, -0.7, 0), (-1 + b.r.uniform(-0.03, 0.03), 1.2, b.r.uniform(-0.03, 0.03)), 0.14, 0.13, up=(0, 0, 1), chamfer=0.025, wander=0.06, steps=3)
    for k, y in enumerate((0.36, 0.7, 1.04)):
        a, c = vec(-1.1, y + b.r.uniform(-0.03, 0.03), 0.02), vec(1.1, y + b.r.uniform(-0.03, 0.03), 0.02)
        if k in lost:
            if k == 0:
                continue
            c = vec(b.r.uniform(-0.1, 0.4), 0.05 if k == 1 else 0.3, 0.12)
        b.beam("Wood", a, c, 0.055, 0.12, chamfer=0.018, wander=0.09, steps=3)


@piece("fence/post")
def fence_post(b):
    b.beam("Wood", (0, -0.7, 0), (0.02, 1.2, 0), 0.14, 0.13, up=(0, 0, 1), chamfer=0.025, wander=0.06, steps=3)


@piece("fence/wire")
def fence_wire(b):
    """Two metres of posts and wire, for pastures."""
    b.log((-1, -0.6, 0), (-1.02, 1.15, 0.02), 0.055, "Wood", steps=2, sides=7)
    for y in (0.35, 0.65, 0.95):
        sag = b.r.uniform(0.01, 0.05)
        b.tube("Rust", [(-1, y, 0.05), (0, y - sag, 0.05), (1, y, 0.05)], 0.0045, 4, caps=(False, False))


@piece("fence/picket")
def picket(b):
    """Two metres of low pickets, once white."""
    b.beam("Paint", (-1, -0.6, 0), (-1, 1.05, 0), 0.10, 0.10, up=(0, 0, 1), chamfer=0.012)
    for y in (0.25, 0.75):
        b.board("Paint", (-1, y, 0), (1, y, 0), (0, 0, 1), 0.08, 0.035)
    for k in range(13):
        x = -0.87 + 0.146 * k
        if b.r.random() < 0.07:
            continue
        high = 0.95 + b.r.uniform(-0.015, 0.015)
        b.board("Paint", (x, 0.06, 0.035), (x + b.r.uniform(-0.012, 0.012), high, 0.035), (0, 0, 1), 0.075, 0.018)
        for side in (-1, 1):
            b.flat("Paint", [(x - 0.037, high, 0.053), (x + 0.037, high, 0.053), (x, high + 0.045, 0.053)][:: side], tone=3)


@piece("fence/gate")
def gate(b):
    """A field gate, hinged at the origin: X to 1.9."""
    for x in (0.05, 1.85):
        b.beam("Wood", (x, 0.12, 0), (x, 1.12, 0), 0.08, 0.06, up=(0, 0, 1))
    for y in (0.2, 0.42, 0.66, 0.92, 1.1):
        b.board("Wood", (0.02, y, 0.03), (1.88, y, 0.03), (0, 0, 1), 0.09, 0.022, wander=0.02)
    b.board("Wood", (0.08, 0.2, -0.03), (1.82, 1.08, -0.03), (0, 0, -1), 0.09, 0.022)
    for y in (0.3, 1.0):
        b.board("Rust", (-0.03, y, 0.053), (0.5, y, 0.053), (0, 0, 1), 0.04, 0.006, chamfer=0.001)


def dyke(b, x0, x1, top, ends=(False, False)):
    """A dry stone wall that leans in as it rises. `top` gives its height at X."""
    foot, lean, high = 0.33, 0.10, 1.15
    for face in (1, -1):
        with b.at(move(0, 0, face * foot), turn("X", -math.degrees(math.atan(lean)) * face)):
            rubble(b, x0, x1, -0.3, high, [], 0.0, face, rich=False, sizes=(0.13, 0.27), proud=0.06, ragged=top)
    steps = 8
    for k in range(steps):
        a, c = x0 + (x1 - x0) * k / steps, x0 + (x1 - x0) * (k + 1) / steps
        ya, yc = min(top(a), high), min(top(c), high)
        b.flat("Rubble", [(a, ya, foot - ya * lean), (c, yc, foot - yc * lean), (c, yc, yc * lean - foot), (a, ya, ya * lean - foot)], along=(1, 0, 0), tone=4)
    x = x0
    while x < x1 - 0.03:
        wide = min(b.r.uniform(0.14, 0.34), x1 - x)
        if x1 - x - wide < 0.1:
            wide = x1 - x
        y = min(top(x + wide / 2), high)
        # Cope stones that stand on edge across the wall.
        with b.at(move(x + wide / 2, y + 0.09, 0), turn("Z", b.r.uniform(-14, 14)), turn("Y", b.r.uniform(-10, 10))):
            b.lump("Stone", (0, 0, 0), (wide * 1.05, b.r.uniform(0.2, 0.32), b.r.uniform(0.42, 0.54)), rings=4, sides=8, square=0.7, rough=0.12)
        x += wide
    for wanted, x, way in ((ends[0], x0, -1), (ends[1], x1, 1)):
        if wanted:
            y = -0.3
            while y < top(x) - 0.05:
                tall = b.r.uniform(0.18, 0.28)
                b.block("Stone", (x - way * 0.12, y + tall / 2, 0), (0.34, tall - 0.01, 2 * (foot - max(y, 0) * lean) + 0.06), 0.03, wander=0.05)
                y += tall


@piece("fence/dyke_a")
@piece("fence/dyke_b")
def dyke_whole(b):
    dyke(b, -1, 1, lambda x: 1.12)


@piece("fence/dyke_end")
def dyke_end(b):
    dyke(b, -1, 0.9, lambda x: 1.12, (False, True))


@piece("fence/dyke_corner")
def dyke_corner(b):
    """The pillar where two dry stone walls meet, or where one ends at a way through."""
    y = -0.3
    while y < 1.12:
        tall, turned = b.r.uniform(0.17, 0.30), b.r.randrange(2) * 90
        half = 0.37 - 0.045 * max(y, 0)
        with b.at(move(0, y + tall / 2, 0), turn("Y", turned + b.r.uniform(-3, 3))):
            cut = b.r.uniform(-0.12, 0.12)
            for a, c in ((-half, cut), (cut, half)):
                b.block("Stone", ((a + c) / 2, 0, 0), (c - a - 0.008, tall - 0.008, 2 * half * b.r.uniform(0.95, 1.03)), 0.035, wander=0.05)
        y += tall
    b.lump("Stone", (0, y + 0.05, 0), (0.80, 0.26, 0.76), rings=6, sides=11, square=0.8, rough=0.10)


@piece("fence/dyke_broken")
def dyke_broken(b):
    dyke(b, -1, 1, lambda x: 1.12 - 0.75 * math.exp(-(((x - 0.1) / 0.45) ** 2)))
    for k in range(9):
        side = b.r.choice((-1, 1))
        wide = b.r.uniform(0.16, 0.38)
        b.lump("Stone", (b.r.uniform(-0.6, 0.8), wide * 0.2, side * b.r.uniform(0.45, 1.0)), (wide, wide * 0.65, wide * 0.8), rings=4, sides=8, square=0.6)


# The sawmill and the lookout. ------------------------------------------------------------------------


@piece("mill/saw")
def saw(b):
    """The saw bench: a blade through a long table with rollers."""
    for z in (-1.6, -0.3, 1.0):
        for x in (-0.38, 0.38):
            b.beam("Wood", (x, 0, z), (x, 0.76, z), 0.12, 0.12, up=(0, 0, 1))
        b.beam("Wood", (-0.44, 0.7, z), (0.44, 0.7, z), 0.1, 0.14)
    for x in (-0.38, 0.38):
        b.beam("Wood", (x, 0.82, -1.8), (x, 0.82, 1.2), 0.16, 0.14)
    for k in range(6):
        b.tube("Rust", [(-0.3, 0.86, -1.6 + 0.5 * k), (0.3, 0.86, -1.6 + 0.5 * k)], 0.045, 8)
    with b.at(move(0.02, 0.86, -0.3), turn("Z", 90)):
        teeth = 36
        ring = [vec(math.sin(TAU * k / (teeth * 2)) * (0.52 if k % 2 else 0.475), 0, math.cos(TAU * k / (teeth * 2)) * (0.52 if k % 2 else 0.475)) for k in range(teeth * 2)]
        b.flat("Rust", [p + vec(0, 0.004, 0) for p in ring], tone=1)
        b.flat("Rust", [p - vec(0, 0.004, 0) for p in ring[::-1]], tone=1)
        b.lathe("Rust", [(0, -0.4), (0.06, -0.4), (0.06, -0.05), (0.12, -0.05), (0.12, 0.05), (0.0, 0.05)], 10)


@piece("mill/engine")
def engine(b):
    """The motor that drove it, under a tin hood."""
    b.block("Wood", (0, 0.1, 0), (1.3, 0.2, 0.8), 0.02)
    b.block("Rust", (0, 0.55, 0), (0.9, 0.62, 0.5), 0.04)
    for x in (-0.3, -0.1, 0.1, 0.3):
        with b.at(move(x, 0.86, 0)):
            b.lathe("Rust", [(0.075, 0), (0.075, 0.14), (0.05, 0.17), (0, 0.17)], 10)
    with b.at(move(0.55, 0.5, 0), turn("Z", -90)):
        b.lathe("Rust", [(0, 0), (0.36, 0), (0.38, 0.02), (0.38, 0.09), (0.36, 0.11), (0.3, 0.11), (0.28, 0.06), (0.08, 0.06), (0.06, 0.14), (0, 0.14)], 20)
    b.tube("Rust", [(-0.35, 0.85, 0.2), (-0.35, 1.7, 0.2), (-0.42, 1.8, 0.2)], 0.035, 8)
