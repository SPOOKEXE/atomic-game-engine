"""What people left behind: furniture, tools, boats, gear for the sea and the farm, a camp, graves."""
import math

from kitlib import BARE, DARK, KEPT, TAU, move, piece, scale, turn, unit, vec
from tools import lantern

# Boxes and barrels. ----------------------------------------------------------------------------------


@piece("prop/crate", size=(0.8, 0.55, 0.55), lid=True)
@piece("prop/crate_open", size=(0.9, 0.45, 0.6), lid=False)
@piece("prop/crate_small", size=(0.5, 0.32, 0.36), lid=True)
def crate(b, size, lid):
    x, y, z = size[0] / 2, size[1], size[2] / 2
    count = max(2, round(y / 0.16))
    for k in range(count):
        middle, wide = y * (k + 0.5) / count, y / count - 0.008
        for side in (-1, 1):
            b.board("Wood", (-x, middle, side * (z - 0.018)), (x, middle, side * (z - 0.018)), (0, 0, side), wide, 0.018, wander=0.015)
            b.board("Wood", (side * (x - 0.03), middle, -z + 0.02), (side * (x - 0.03), middle, z - 0.02), (side, 0, 0), wide, 0.018)
    for sx in (-1, 1):
        for sz in (-1, 1):
            b.board("Wood", (sx * (x - 0.045), 0, sz * z), (sx * (x - 0.045), y, sz * z), (0, 0, sz), 0.085, 0.02)
            b.board("Wood", (sx * (x - 0.012), 0, sz * (z - 0.03)), (sx * (x - 0.012), y, sz * (z - 0.03)), (sx, 0, 0), 0.07, 0.02)
    rows = max(2, round(size[2] / 0.15))
    for k in range(rows):
        at = -z + size[2] * (k + 0.5) / rows
        b.board("Wood", (-x + 0.02, 0.02, at), (x - 0.02, 0.02, at), (0, 1, 0), size[2] / rows - 0.004, 0.02)
        if lid:
            b.board("Wood", (-x - 0.01, y, at), (x + 0.01, y, at), (0, 1, 0), size[2] / rows - 0.008, 0.02, wander=0.015)


@piece("prop/chest")
def chest(b):
    """A sea chest with iron bands."""
    for side in (-1, 1):
        for k in range(3):
            b.board("Paint", (-0.45, 0.08 + 0.15 * k, side * 0.24), (0.45, 0.08 + 0.15 * k, side * 0.24), (0, 0, side), 0.146, 0.022)
        b.board("Paint", (side * 0.43, 0.0, 0), (side * 0.43, 0.46, 0), (side, 0, 0), 0.5, 0.022)
    for k in range(5):
        a = math.radians(-60 + 30 * k)
        b.board("Paint", (-0.47, 0.36 + math.cos(a) * 0.26, math.sin(a) * 0.26), (0.47, 0.36 + math.cos(a) * 0.26, math.sin(a) * 0.26), (0, math.cos(a), math.sin(a)), 0.14, 0.022)
    for x in (-0.28, 0.28):
        path = [vec(x, 0.0, 0.27), vec(x, 0.48, 0.27)] + [vec(x, 0.36 + math.cos(math.radians(a)) * 0.29, math.sin(math.radians(a)) * 0.29) for a in range(60, -61, -20)] + [vec(x, 0.0, -0.27)]
        for p, q in zip(path, path[1:]):
            b.board("Rust", p, q, (0, (p[1] + q[1]) / 2 - 0.36 if p[1] > 0.45 else 0, (p[2] + q[2]) / 2), 0.05, 0.006, chamfer=0.001)
    b.block("Rust", (0, 0.42, 0.275), (0.11, 0.14, 0.02), 0.004)


@piece("prop/barrel")
def barrel(b):
    staves = 16
    for k in range(staves):
        a = TAU * k / staves
        out = vec(math.sin(a), 0, math.cos(a))
        side = vec(math.cos(a), 0, -math.sin(a))
        rings, tone = [], b.tone()
        for y, r in ((0, 0.265), (0.22, 0.315), (0.45, 0.33), (0.68, 0.315), (0.9, 0.265)):
            half = math.pi * r / staves - 0.0015
            rings.append([p for p in (out * r - side * half + vec(0, y, 0), out * r + side * half + vec(0, y, 0))])
        b.loft("Wood", [[ring[0], ring[0] + (ring[1] - ring[0]) / 2 + out * 0.004, ring[1]] for ring in rings], closed=False, tone=tone, crease=20)
    for y, r in ((0.05, 0.281), (0.2, 0.314), (0.7, 0.314), (0.85, 0.281)):
        b.lathe("Rust", [(r, y - 0.022), (r + 0.005, y - 0.02), (r + 0.005, y + 0.02), (r, y + 0.022)], 20)
    b.lathe("Wood", [(0.262, 0.9), (0.24, 0.9), (0.24, 0.86), (0, 0.86)], 16, crease=20)


@piece("prop/drum")
def drum(b):
    profile = [(0, 0), (0.285, 0.0), (0.295, 0.012), (0.285, 0.03)]
    for y in (0.29, 0.59):
        profile += [(0.285, y - 0.02), (0.298, y), (0.285, y + 0.02)]
    profile += [(0.285, 0.85), (0.295, 0.868), (0.285, 0.88), (0.27, 0.865), (0.0, 0.865)]
    b.lathe("Rust", profile, 22, crease=40)
    b.lathe("Rust", [(0.035, 0.865), (0.035, 0.88), (0, 0.88)], 8)


@piece("prop/bucket")
def bucket(b):
    b.lathe("Rust", [(0, 0), (0.11, 0), (0.15, 0.27), (0.158, 0.275), (0.145, 0.27), (0.105, 0.02), (0, 0.02)], 14)
    b.tube("Rust", [(0.155 * math.cos(a), 0.26 + 0.17 * math.sin(a), 0.03) for a in (math.pi * k / 8 for k in range(9))], 0.005, 4)


@piece("prop/sacks")
def sacks(b):
    for x, y, z, turned in ((-0.28, 0.12, 0, 4), (0.3, 0.12, 0.05, -8), (0.02, 0.33, 0.0, 12)):
        with b.at(move(x, y, z), turn("Y", turned)):
            b.lump("Cloth", (0, 0, 0), (0.58, 0.25, 0.4), square=0.6, rough=0.10, rings=6, sides=12)


# Wood and its tools. ---------------------------------------------------------------------------------


@piece("prop/woodpile")
def woodpile(b):
    """Split logs between two stakes: 2.2 m long, 1.2 m high, their ends to the front."""
    y, row = 0.08, 0
    while y < 1.2:
        x = -1.0 + (0.07 if row % 2 else 0)
        while x < 0.98:
            r = b.r.uniform(0.055, 0.092)
            deep = b.r.uniform(0.19, 0.23)
            at = vec(x + r, y + b.r.uniform(-0.012, 0.012), b.r.uniform(-0.02, 0.02))
            split = b.r.random() < 0.55
            turned = b.r.uniform(0, TAU)
            sides = 7
            ring = [vec(math.cos(turned + (math.pi * k / (sides - 2) if split and k < sides - 1 else TAU * k / sides)) * r, math.sin(turned + (math.pi * k / (sides - 2) if split and k < sides - 1 else TAU * k / sides)) * r, 0) for k in range(sides - 1 if split else sides)]
            b.loft("Bark" if b.r.random() < 0.6 else "Wood", [[at + p - vec(0, 0, deep) for p in ring], [at + p + vec(0, 0, deep) for p in ring]], cap_look="Endgrain", crease=50)
            x += r * 2 + 0.004
        y, row = y + 0.135, row + 1
    for x in (-1.08, 1.08):
        b.log((x, -0.3, 0), (x, 1.35, 0), 0.05, "Wood", steps=1, sides=7)


@piece("prop/logs")
def log_stack(b):
    """Felled trunks waiting for the saw: 4 m long."""
    for x, y in ((-0.62, 0.22), (-0.18, 0.21), (0.27, 0.22), (0.7, 0.2), (-0.4, 0.58), (0.05, 0.57), (0.49, 0.57), (-0.16, 0.93), (0.28, 0.92)):
        flip = b.r.choice((-1, 1))
        off = b.r.uniform(-0.25, 0.25)
        b.log((x, y, -2 * flip + off), (x + b.r.uniform(-0.03, 0.03), y, 2 * flip + off), b.r.uniform(0.19, 0.22), taper=0.88, sides=12, steps=4, bend=0.004)


@piece("prop/planks")
def plank_stack(b):
    y = 0.09
    for z in (-1.1, 0, 1.1):
        b.beam("Wood", (-0.55, 0.045, z), (0.55, 0.045, z), 0.09, 0.09)
    for row in range(6):
        for k in range(4):
            if row == 5 and k > 1:
                continue
            x = -0.41 + 0.27 * k + b.r.uniform(-0.015, 0.015)
            off = b.r.uniform(-0.15, 0.15)
            b.board("Wood", (x, y, -1.6 + off), (x + b.r.uniform(-0.02, 0.02), y, 1.6 + off), (0, 1, 0), 0.25, 0.045, chamfer=0.006)
        y += 0.047
        if row % 2:
            for z in (-1.1, 1.1):
                b.beam("Wood", (-0.55, y + 0.012, z), (0.55, y + 0.012, z), 0.03, 0.025, chamfer=0.003)
            y += 0.026


def axe(b):
    """An axe along Y: its head at the origin, its edge down, its shaft up to 0.75."""
    b.tube("Wood", [(0, 0.06, 0), (0.005, 0.3, 0), (0, 0.55, 0), (0.02, 0.75, 0)], [0.016, 0.015, 0.016, 0.021], 7, squash=1.5)
    section = lambda y, w, t: [(-w, y, t), (w, y, t), (w, y, -t), (-w, y, -t)][::1]
    with b.at(turn("Z", 90)):
        b.loft("Rust", [section(-0.03, 0.03, 0.016), section(0.03, 0.03, 0.016), section(0.10, 0.045, 0.009), section(0.15, 0.06, 0.001)], crease=30, tone=2)


@piece("prop/choppingblock")
def chopping_block(b):
    b.tube("Bark", [(0, -0.05, 0), (0, 0.2, 0), (0, 0.46, 0)], [0.31, 0.28, 0.27], 14, cap_look="Endgrain", wander=0.05)
    with b.at(move(-0.05, 0.53, 0.02), turn("Y", 35), turn("Z", -38)):
        axe(b)
    for k in range(5):
        a = b.r.uniform(0, TAU)
        r = b.r.uniform(0.45, 0.9)
        with b.at(move(math.sin(a) * r, 0.05, math.cos(a) * r), turn("Y", b.r.uniform(0, 360))):
            b.tube("Bark", [(-0.2, 0, 0), (0.2, 0, 0)], 0.06, 5, cap_look="Endgrain")


# Rooms. ----------------------------------------------------------------------------------------------


def leg(b, x, z, high, wide=0.07, look="Wood"):
    b.beam(look, (x, 0, z), (x, high, z), wide, wide, up=(0, 0, 1), chamfer=0.007)


def top(b, x, z, y, look="Wood", count=4, thick=0.035):
    for k in range(count):
        at = -z + 2 * z * (k + 0.5) / count
        b.board(look, (-x, y - thick, at), (x, y - thick, at), (0, 1, 0), 2 * z / count - 0.004, thick, wander=0.006)


@piece("prop/table")
def table(b):
    top(b, 0.75, 0.4, 0.76)
    for x in (-0.65, 0.65):
        for z in (-0.3, 0.3):
            leg(b, x, z, 0.73)
        b.block("Wood", (x, 0.66, 0), (0.03, 0.12, 0.56), 0.005)
    for z in (-0.3, 0.3):
        b.block("Wood", (0, 0.66, z), (1.26, 0.12, 0.03), 0.005)


@piece("prop/workbench")
def workbench(b):
    top(b, 0.95, 0.33, 0.88, count=3, thick=0.06)
    for x in (-0.82, 0.82):
        for z in (-0.26, 0.26):
            leg(b, x, z, 0.82, 0.1)
        b.block("Wood", (x, 0.25, 0), (0.05, 0.1, 0.5), 0.008)
    for k in range(3):
        b.board("Wood", (-0.8, 0.3, -0.2 + 0.2 * k), (0.8, 0.3, -0.2 + 0.2 * k), (0, 1, 0), 0.19, 0.025)
    b.board("Wood", (-0.95, 1.05, -0.33), (0.95, 1.05, -0.33), (0, 0, 1), 0.3, 0.025)
    # The vice, a saw, a hammer and tins.
    b.block("Rust", (0.62, 0.86, 0.38), (0.2, 0.16, 0.05), 0.01)
    b.tube("Rust", [(0.62, 0.85, 0.36), (0.62, 0.85, 0.52)], 0.014, 6)
    b.tube("Rust", [(0.53, 0.85, 0.51), (0.71, 0.85, 0.51)], 0.008, 5)
    b.flat("Rust", [(-0.75, 0.884, 0.0), (-0.75, 0.884, 0.13), (-0.25, 0.884, 0.05), (-0.25, 0.884, 0.0)], tone=2)
    b.block("Wood", (-0.82, 0.892, 0.07), (0.15, 0.024, 0.11), 0.01)
    b.tube("Wood", [(0.05, 0.895, 0.1), (0.3, 0.895, 0.16)], 0.012, 6)
    b.block("Rust", (0.05, 0.9, 0.1), (0.03, 0.035, 0.11), 0.006)
    for x, r, high in ((-0.05, 0.05, 0.12), (0.1, 0.04, 0.09), (0.22, 0.055, 0.14)):
        with b.at(move(x, 0.88, -0.2)):
            b.lathe("Rust", [(0, 0), (r, 0), (r, high), (r - 0.004, high), (r - 0.004, 0.02), (0, 0.02)], 12)


@piece("prop/bench")
def bench(b):
    b.board("Wood", (-0.8, 0.42, 0), (0.8, 0.42, 0), (0, 1, 0), 0.3, 0.05, wander=0.02, chamfer=0.01)
    for x in (-0.6, 0.6):
        b.board("Wood", (x, 0, 0), (x, 0.42, 0), (1, 0, 0), 0.27, 0.045)
    b.board("Wood", (-0.6, 0.3, -0.02), (0.62, 0.3, -0.02), (0, 0, 1), 0.1, 0.03)


@piece("prop/chair", fallen=False)
def chair(b, fallen):
    top(b, 0.2, 0.2, 0.45, count=3, thick=0.025)
    for x in (-0.17, 0.17):
        leg(b, x, 0.17, 0.43, 0.04)
        b.beam("Wood", (x, 0, -0.17), (x, 0.95, -0.24), 0.04, 0.04, up=(0, 0, 1), chamfer=0.005)
        b.tube("Wood", [(x, 0.2, -0.18), (x, 0.2, 0.17)], 0.012, 5)
    for y in (0.62, 0.76, 0.89):
        b.board("Wood", (-0.17, y, -0.225), (0.17, y, -0.235), (0, 0, 1), 0.07, 0.016)


@piece("prop/bed")
def bed(b):
    for x in (-0.42, 0.42):
        for z, high in ((-0.95, 0.95), (0.95, 0.6)):
            leg(b, x, z, high)
        b.block("Wood", (x, 0.33, 0), (0.035, 0.16, 1.85), 0.006)
    for z, high in ((-0.95, 0.85), (0.95, 0.5)):
        for k in range(2):
            b.board("Wood", (-0.42, high - 0.07 - 0.2 * k, z), (0.42, high - 0.07 - 0.2 * k, z), (0, 0, 1), 0.18, 0.022)
    b.lump("Cloth", (0, 0.42, 0.0), (0.82, 0.2, 1.84), square=0.92, rough=0.05, rings=6, sides=16, tone=3)
    b.lump("Cloth", (0.02, 0.54, -0.68), (0.62, 0.16, 0.36), square=0.6, rough=0.12, rings=6, sides=12, tone=9)
    b.lump("Cloth", (0.05, 0.50, 0.42), (0.9, 0.16, 0.95), square=0.8, rough=0.2, rings=6, sides=16, tone=13)


@piece("prop/shelf")
def shelf(b):
    for x in (-0.48, 0.48):
        b.board("Wood", (x, 0, 0), (x, 1.8, 0), (1 if x < 0 else -1, 0, 0), 0.3, 0.028)
    for k, y in enumerate((0.12, 0.55, 0.98, 1.41, 1.77)):
        b.board("Wood", (-0.47, y, 0), (0.47, y, 0), (0, 1, 0), 0.29, 0.025)
        if k in (0, 4):
            continue
        x = -0.4
        while x < 0.38:
            kind = b.r.random()
            r, high = b.r.uniform(0.035, 0.06), b.r.uniform(0.09, 0.2)
            if kind < 0.45:
                with b.at(move(x + r, y + 0.025, b.r.uniform(-0.05, 0.05))):
                    b.lathe("Rust", [(r, 0), (r, high), (r * 0.94, high), (0, high)], 10)
            elif kind < 0.6:
                with b.at(move(x + r, y + 0.025, b.r.uniform(-0.05, 0.05))):
                    b.lathe("Glass", [(0, 0.002), (r * 0.8, 0.002), (r * 0.8, high * 0.8), (r * 0.3, high), (r * 0.3, high + 0.05), (0, high + 0.05)], 10)
            x += r * 2 + b.r.uniform(0.01, 0.14)


@piece("prop/cupboard")
def cupboard(b):
    b.block("Paint", (0, 0.95, 0), (0.9, 1.8, 0.4), 0.008)
    b.block("Paint", (0, 1.88, 0), (1.0, 0.05, 0.48), 0.01)
    b.block("Paint", (0, 0.04, 0), (0.94, 0.08, 0.44), 0.008)
    for x in (-0.22, 0.22):
        b.block("Paint", (x, 1.35, 0.2), (0.4, 0.85, 0.03), 0.006)
        b.block("Paint", (x, 1.35, 0.215), (0.24, 0.66, 0.02), 0.008)
        b.block("Paint", (x, 0.48, 0.2), (0.4, 0.75, 0.03), 0.006)
        b.block("Paint", (x, 0.48, 0.215), (0.24, 0.56, 0.02), 0.008)
        b.lump("Rust", (x * 0.35, 1.2, 0.235), (0.03, 0.03, 0.03), seed=2, rough=0, square=0, rings=4, sides=6)


@piece("prop/stove")
def stove(b):
    b.block("Rust", (0, 0.5, 0), (0.55, 0.55, 0.45), 0.02, tone=1)
    b.block("Rust", (0, 0.79, 0), (0.64, 0.035, 0.52), 0.01, tone=1)
    for x in (-0.22, 0.22):
        for z in (-0.17, 0.17):
            b.tube("Rust", [(x, 0.24, z), (x * 1.25, 0, z * 1.25)], [0.03, 0.02], 6)
    b.block("Rust", (-0.08, 0.5, 0.235), (0.28, 0.24, 0.03), 0.01, tone=3)
    b.tube("Rust", [(0.03, 0.5, 0.26), (0.03, 0.5, 0.3), (-0.02, 0.5, 0.3)], 0.008, 5)
    for x in (-0.14, 0.14):
        with b.at(move(x, 0.807, 0.03)):
            b.lathe("Rust", [(0.1, 0), (0.1, 0.008), (0, 0.008)], 14, tone=2)
    b.tube("Rust", [(0, 0.8, -0.15), (0, 2.62, -0.15)], 0.065, 12)
    with b.at(move(0.16, 0.815, 0.05)):
        b.lathe("Rust", [(0, 0), (0.09, 0), (0.1, 0.05), (0.07, 0.13), (0.03, 0.15), (0.0, 0.17)], 12, tone=6)
        b.tube("Rust", [(0.08, 0.05, 0), (0.14, 0.09, 0), (0.17, 0.13, 0)], [0.018, 0.012, 0.009], 6)
        b.tube("Rust", [(-0.08, 0.1, 0), (-0.06, 0.22, 0), (0.06, 0.22, 0), (0.08, 0.1, 0)], 0.006, 5)


@piece("prop/lantern")
def lantern_standing(b):
    lantern(b)


@piece("prop/lantern_post")
def lantern_post(b):
    """A post with a lantern on its arm."""
    b.beam("Wood", (0, -0.6, 0), (0, 2.3, 0), 0.11, 0.11, up=(0, 0, 1), chamfer=0.014, wander=0.03, steps=2)
    b.beam("Wood", (0, 2.18, -0.1), (0, 2.18, 0.6), 0.06, 0.07)
    b.beam("Wood", (0, 1.8, 0.04), (0, 2.14, 0.4), 0.05, 0.05)
    b.tube("Rust", [(0, 2.15, 0.52), (0, 2.07, 0.52)], 0.004, 4)
    with b.at(move(0, 1.75, 0.52)):
        lantern(b)


@piece("prop/pew")
def pew(b):
    b.board("Wood", (-1.1, 0.42, 0.03), (1.1, 0.42, 0.03), (0, 1, -0.05), 0.34, 0.035)
    b.board("Wood", (-1.1, 0.72, -0.17), (1.1, 0.72, -0.17), (0, 0.15, 1), 0.44, 0.03)
    for x in (-1.1, 0, 1.1):
        b.board("Wood", (x - 0.02, 0, -0.02), (x - 0.02, 0.44, -0.02), (1, 0, 0), 0.4, 0.045)
        b.board("Wood", (x - 0.02, 0.4, -0.19), (x - 0.02, 0.98, -0.24), (1, 0, 0), 0.09, 0.045)


@piece("prop/altar")
def altar(b):
    b.block("Stone", (0, 0.45, 0), (1.3, 0.9, 0.6), 0.02)
    b.block("Stone", (0, 0.95, 0), (1.6, 0.11, 0.8), 0.02)
    b.block("Wood", (0, 1.62, -0.1), (0.07, 1.25, 0.05), 0.006)
    b.block("Wood", (0, 1.88, -0.1), (0.6, 0.07, 0.05), 0.006)
    for x in (-0.5, 0.5):
        with b.at(move(x, 1.005, 0.05)):
            b.lathe("Rust", [(0.07, 0), (0.06, 0.02), (0.015, 0.05), (0.015, 0.2), (0.04, 0.22), (0.02, 0.23), (0.02, 0.23)], 10)
            b.lathe("Cloth", [(0.016, 0.22), (0.016, 0.34), (0, 0.35)], 8, tone=1)


@piece("prop/bell")
def bell(b):
    """A bell that hangs from the origin."""
    b.lathe("Rust", [(0.27, -0.5), (0.26, -0.46), (0.19, -0.3), (0.16, -0.14), (0.12, -0.06), (0, -0.03)], 18, tone=5)
    b.lathe("Rust", [(0.0, -0.1), (0.14, -0.16), (0.17, -0.3), (0.25, -0.5), (0.27, -0.5)], 18, tone=1)
    b.tube("Rust", [(0, -0.1, 0), (0, -0.5, 0)], [0.012, 0.03], 6)
    b.tube("Rust", [(0, -0.04, 0), (0, 0.03, 0)], 0.03, 6)


@piece("prop/radio")
def radio(b):
    """The operator's desk: sets, a key, a microphone, papers."""
    top(b, 0.9, 0.38, 0.76)
    for x in (-0.8, 0.8):
        b.board("Wood", (x, 0, 0), (x, 0.73, 0), (1 if x < 0 else -1, 0, 0), 0.7, 0.03)
    for x, y, wide, high in ((-0.45, 0.76, 0.62, 0.36), (0.2, 0.76, 0.52, 0.28), (-0.45, 1.13, 0.5, 0.2)):
        b.block("Rust", (x, y + high / 2, -0.12), (wide, high, 0.34), 0.012, tone=3)
        for k in range(4):
            with b.at(move(x - wide * 0.36 + wide * 0.24 * k, y + high * 0.28, 0.05), turn("X", 90)):
                b.lathe("Rust", [(0.022, 0), (0.02, 0.025), (0, 0.025)], 8, tone=1)
        with b.at(move(x, y + high * 0.68, 0.05), turn("X", 90)):
            b.lathe("Rust", [(0.055, 0), (0.05, 0.01), (0, 0.01)], 14, tone=14)
    b.block("Rust", (0.62, 0.775, 0.12), (0.12, 0.03, 0.08), 0.005)
    b.tube("Rust", [(0.62, 0.8, 0.06), (0.62, 0.81, 0.17)], 0.006, 5)
    b.tube("Rust", [(-0.05, 0.76, 0.2), (-0.05, 0.95, 0.2)], 0.008, 5)
    b.lump("Rust", (-0.05, 0.98, 0.2), (0.05, 0.08, 0.05), seed=4, rough=0, square=0, rings=5, sides=8)
    for k in range(3):
        a = 20 * k - 15
        with b.at(move(0.35 + 0.08 * k, 0.763 + 0.002 * k, 0.2), turn("Y", a)):
            b.flat("Cloth", [(-0.1, 0, 0.14), (0.1, 0, 0.14), (0.1, 0, -0.14), (-0.1, 0, -0.14)], tone=1)


# The shore. ------------------------------------------------------------------------------------------


def lines(long, wide, deep):
    """The shape of a boat's side: where a place lies that is `t` from the stern to the bow and `k` from the keel to the rail."""
    def section(t, k):
        full = (1 - max(0, (t - 0.42) / 0.58) ** 2.3) * (0.80 + 0.2 * min(1, t / 0.4))
        x = wide / 2 * full * min(1.0, 1.18 * math.sin(k * 1.35 + 0.08 * (1 - k)))
        rise = 0.30 * max(0, t - 0.5) ** 2 * 4 * deep + 0.10 * deep * (1 - min(1, t / 0.5)) ** 2
        y = rise * (0.35 + 0.65 * k) + deep * (k**1.35)
        return x, y, long * (0.5 - t) - (0.10 * long * k * max(0, (t - 0.8) / 0.2))
    return section


def hull(b, long, wide, deep, planks=5, look="Paint", inside="Wood"):
    """A clinker boat, its bow to -Z, its keel on Y = 0: strakes that overlap, frames, thwarts, a gunwale."""
    stations = 9
    section = lines(long, wide, deep)
    for side in (-1, 1):
        for n in range(planks):
            low, high = n / planks, (n + 1) / planks + 0.035
            for offset, kind, look_ in ((0.012, KEPT, look), (-0.004, BARE, inside)):
                rings = []
                for s in range(stations + 1):
                    t = s / stations
                    a, c = section(t, low), section(t, min(high, 1.02))
                    out = unit(vec(c[1] - a[1], -(c[0] - a[0]), 0))
                    p = vec(a[0], a[1], a[2]) + out * (offset + 0.008 if offset > 0 else offset + 0.006)
                    q = vec(c[0], c[1], c[2]) + out * offset
                    p, q = vec(p[0] * side, p[1], p[2]), vec(q[0] * side, q[1], q[2])
                    rings.append([p, q])
                flip = (side > 0) == (offset > 0)
                b.loft(look_, [r if flip else r[::-1] for r in rings], closed=False, tone=None, kind=kind, crease=50)
    # Transom, stem and keel.
    edge = [vec(section(0, k / 6)[0], section(0, k / 6)[1], long / 2) for k in range(7)]
    ring = edge + [vec(-p[0], p[1], p[2]) for p in edge[::-1]]
    b.flat(look, ring, along=(1, 0, 0))
    b.flat(inside, [p - vec(0, 0, 0.03) for p in ring[::-1]], along=(1, 0, 0), kind=BARE)
    keel = [vec(0, section(s / 10, 0)[1] - 0.025, section(s / 10, 0)[2]) for s in range(11)]
    b.loft(look, [[p + vec(-0.03, -0.035, 0), p + vec(-0.03, 0.035, 0), p + vec(0.03, 0.035, 0), p + vec(0.03, -0.035, 0)] for p in keel], crease=30)
    stem = [vec(0, section(1, k / 6)[1], section(1, k / 6)[2] - 0.02) for k in range(8)]
    b.loft(look, [[p + vec(0.028, 0, 0.05), p + vec(0.028, 0, -0.03), p + vec(-0.028, 0, -0.03), p + vec(-0.028, 0, 0.05)] for p in stem], crease=30)
    for side in (-1, 1):
        rail = [vec(side * (section(s / 9, 1)[0] + 0.005), section(s / 9, 1)[1] + 0.01, section(s / 9, 1)[2]) for s in range(10)]
        b.tube(look, rail, 0.026, 6)
    for t in (0.14, 0.26, 0.38, 0.5, 0.62, 0.74, 0.86):
        ribs = [vec(section(t, k / 6)[0] - 0.012, section(t, k / 6)[1] + 0.008, section(t, 0)[2]) for k in range(7)]
        path = [vec(-p[0], p[1], p[2]) for p in ribs[::-1]] + ribs[1:]
        b.tube(inside, path, 0.013, 4, kind=BARE)
    return section


@piece("shore/rowboat")
def rowboat(b):
    section = hull(b, 3.9, 1.42, 0.52)
    for t in (0.1, 0.42, 0.68):
        x, y, z = section(t, 0.66)
        b.board("Wood", (-x, y, z), (x, y, z), (0, 1, 0), 0.24, 0.028)
    for k in range(3):
        b.board("Wood", (-0.2 + 0.2 * k, 0.09, 1.2), (-0.2 + 0.2 * k, 0.09, -0.8), (0, 1, 0), 0.18, 0.018)
    for side in (-1, 1):
        x, y, z = section(0.36, 1)
        b.tube("Rust", [(side * x, y, z), (side * x, y + 0.08, z)], 0.012, 5)
        b.tube("Wood", [(side * 0.32, 0.42, 1.55), (side * 0.38, 0.40, -0.2)], [0.02, 0.024], 7)
        b.board("Wood", (side * 0.38, 0.40, -0.2), (side * 0.40, 0.42, -0.95), (0, 1, 0), 0.13, 0.015, chamfer=0.006)


@piece("shore/boat_cover")
def boat_cover(b):
    """Canvas over a rowboat that lies at its mooring: tied down along the rail, up over the thwarts, a puddle between them."""
    section = lines(3.9, 1.42, 0.52)
    rings, across = [], 9
    for n in range(19):
        t = 0.0 + 0.985 * n / 18
        x, y, z = section(t, 1)
        ridge = 0.13 + 0.05 * math.cos(t * 6 * math.pi) - 0.10 * t**4
        row = []
        for k in range(across):
            u = 2 * k / (across - 1) - 1
            fold = 0.012 * math.sin(n * 1.9 + k * 2.3)
            row.append(vec(u * (x + 0.035), y + 0.035 + ridge * (1 - u * u) ** 0.8 + fold * (1 - abs(u)), z))
        # It hangs over the rail, further where a rope pulls it down.
        hang = 0.13 + 0.03 * math.sin(n * 2.1)
        row = [row[0] + vec(-0.015, -hang, 0)] + row + [row[-1] + vec(0.015, -hang, 0)]
        rings.append(row)
    b.loft("Cloth", rings, closed=False, tone=5, crease=60)
    b.loft("Cloth", [r[::-1] for r in rings], closed=False, tone=5, kind=DARK, crease=60)
    for n in (2, 6, 10, 14):
        x, y, z = section(0.985 * n / 18, 1)
        for side in (-1, 1):
            b.tube("Rope", [(side * (x + 0.05), y - 0.08, z), (side * (x * 0.86 + 0.03), y - 0.30, z)], 0.007, 4)


@piece("shore/smack")
def smack(b):
    """A small fishing boat at her mooring, her bow to -Z: decked, a wheelhouse aft, a mast with its sail furled."""
    long, wide, deep = 7.8, 2.6, 1.35
    section = hull(b, long, wide, deep, planks=8)
    level = 0.74
    for n in range(44):
        t = 0.012 + 0.955 * n / 43
        x, y, z = section(t, level)
        b.board("Wood", (-x + 0.01, y, z), (x - 0.01, y, z), (0, 1, 0), 0.172, 0.03, wander=0.01)
    deck = section(0.45, level)[1] + 0.03
    # The wheelhouse: boards upright, windows on all sides, a roof that hangs over.
    zf, zb, w, high = 1.05, 2.45, 0.68, 1.72
    foot = section(0.25, level)[1]
    for side in (-1, 1):
        for k in range(8):
            z = zf + (zb - zf) * (k + 0.5) / 8
            top = high if k in (0, 7) else 0.98
            b.board("Paint", (side * w, foot, z), (side * w, foot + top, z), (side, 0, 0), 0.172, 0.028, tone=2 + k)
        b.board("Paint", (side * w, foot + high - 0.09, zf), (side * w, foot + high - 0.09, zb), (side, 0, 0), 0.2, 0.03)
        b.flat("Glass", [(side * (w - 0.01), foot + 0.96, zf + 0.1), (side * (w - 0.01), foot + 0.96, zb - 0.1), (side * (w - 0.01), foot + high - 0.16, zb - 0.1), (side * (w - 0.01), foot + high - 0.16, zf + 0.1)][:: -side], tone=1)
    for face, z in ((-1, zf), (1, zb)):
        for k in range(8):
            x = -w + 2 * w * (k + 0.5) / 8
            top = high if k in (0, 7) or (face < 0 and k in (3, 4)) else 0.98
            if face > 0 and k in (3, 4, 5):
                continue
            b.board("Paint", (x, foot, z), (x, foot + top, z), (0, 0, face), 0.172, 0.028, tone=4 + k)
        b.board("Paint", (-w, foot + high - 0.09, z), (w, foot + high - 0.09, z), (0, 0, face), 0.2, 0.03)
    b.flat("Glass", [(w - 0.1, foot + 0.96, zf + 0.01), (-w + 0.1, foot + 0.96, zf + 0.01), (-w + 0.1, foot + high - 0.16, zf + 0.01), (w - 0.1, foot + high - 0.16, zf + 0.01)], tone=1)
    for k in range(6):
        x = -0.75 + 0.3 * k
        b.board("Wood", (x, foot + high + 0.06 - 0.05 * abs(x), zf - 0.16), (x, foot + high + 0.02 - 0.05 * abs(x), zb + 0.12), (0, 1, 0), 0.31, 0.03)
    b.tube("Rust", [(0.36, foot + high, 2.0), (0.36, foot + high + 0.55, 2.0)], 0.05, 8)
    # Hatch, coil, and boxes for the catch.
    b.block("Wood", (0, deck + 0.10, -0.35), (0.95, 0.22, 0.85), 0.02)
    for k in range(4):
        b.board("Wood", (-0.4 + 0.27 * k, deck + 0.21, -0.80), (-0.4 + 0.27 * k, deck + 0.21, 0.10), (0, 1, 0), 0.25, 0.025)
    for k in range(3):
        b.tube("Rope", [vec(0.62 + (0.20 - 0.02 * k) * math.cos(a / 12 * TAU), deck + 0.03 + 0.035 * k, -1.35 + (0.20 - 0.02 * k) * math.sin(a / 12 * TAU)) for a in range(13)], 0.018, 5, closed=True)
    # Mast, boom and the sail rolled on it, shrouds to the rail and a stay to the bow.
    mast, head = -1.25, 5.6
    b.tube("Wood", [(0, 0.5, mast), (0, 3.4, mast + 0.04), (0, head, mast + 0.14)], [0.085, 0.07, 0.045], 9)
    boom = [vec(0.05, deck + 1.55 + 0.05 * n, mast + 0.12 + 0.80 * n) for n in range(4)]
    b.tube("Wood", boom, 0.04, 7)
    b.tube("Cloth", [p + vec(0.01 * math.sin(n * 2), 0.10, 0) for n, p in enumerate(boom)], [0.07, 0.115, 0.10, 0.05], 8, wander=0.14)
    for n in range(7):
        p = boom[0] + (boom[-1] - boom[0]) * (n + 0.5) / 7
        b.tube("Rope", [p + vec(0.13 * math.cos(a / 8 * TAU), 0.06 + 0.15 * math.sin(a / 8 * TAU), 0) for a in range(9)], 0.007, 4, closed=True)
    top = vec(0, head - 0.25, mast + 0.13)
    # Tarred rope, and thick: a wire is thinner than a pixel from the next pier, and shows as a row of dots.
    for side in (-1, 1):
        for t in (0.60, 0.72):
            x, y, z = section(t, 1)
            b.tube("RopeTarred", [(side * x, y, z), top], 0.015, 5)
    b.tube("RopeTarred", [(0, section(1, 1)[1], section(1, 1)[2] + 0.05), top], 0.015, 5)
    b.tube("RopeTarred", [boom[-1], top], 0.013, 5)
    # Old tyres would be too young for her: rope fenders.
    for side in (-1, 1):
        for t in (0.3, 0.55):
            x, y, z = section(t, 1)
            b.tube("Rope", [(side * (x + 0.02), y, z), (side * (x + 0.08), y - 0.2, z), (side * (x + 0.08), y - 0.55, z)], [0.012, 0.06, 0.05], 7)


@piece("shore/hull")
def upturned(b):
    """A boat that lies keel up on the shingle, some of its boards gone."""
    with b.at(move(0, 0.62, 0), turn("Z", 180), turn("X", 3)):
        hull(b, 4.6, 1.6, 0.6, planks=6)


@piece("shore/wreck")
def wreck(b):
    """The bones of a fishing boat: keel, stem and ribs, with a few planks that hold."""
    long = 9.0
    keel = [vec(0, 0.25 * max(0, (k - 7)) ** 1.5 * 0.35, 4.5 - 0.95 * k) for k in range(11)]
    for p, q in zip(keel, keel[1:]):
        b.beam("Wood", p, q, 0.22, 0.28, chamfer=0.02, tone=3)
    for k in range(11):
        z, full = 4.0 - 0.8 * k, math.sin(math.pi * (0.32 + 0.62 * k / 10)) ** 0.8
        for side in (-1, 1):
            if b.r.random() < 0.12:
                continue
            tall = b.r.uniform(0.35, 1.0)
            path = [vec(side * 1.6 * full * math.sin(min(1.0, t * 1.1) * 1.5), 0.1 + 0.07 * max(0, k - 7) ** 1.5 + 1.75 * (t**1.7), z) for t in (tall * n / 6 for n in range(7))]
            b.tube("Wood", path, [0.09, 0.09, 0.085, 0.08, 0.075, 0.07, 0.055], 6, wander=0.06)
    for side in (-1, 1):
        for level in (0.30, 0.42, 0.55, 0.68):
            start = b.r.uniform(0, 3)
            rows = []
            for n in range(6):
                k = start + n * 1.1
                full = math.sin(math.pi * (0.32 + 0.62 * k / 10)) ** 0.8
                rows.append(vec(side * (1.6 * full * math.sin(level * 1.1 * 1.5) + 0.07), 0.12 + 0.07 * max(0, k - 7) ** 1.5 + 1.75 * level**1.7, 4.0 - 0.8 * k))
            for n, (p, q) in enumerate(zip(rows, rows[1:])):
                if b.r.random() < 0.85:
                    b.board("Paint", p, q, (side, -0.5, 0), 0.19, 0.035, broken=(n == 0, n == 4), wander=0.02)


@piece("shore/oars")
def oars(b):
    """A pair that leans on a wall behind it."""
    for x in (-0.12, 0.1):
        with b.at(move(x, 0, 0.45), turn("X", -13), turn("Z", x * 30)):
            b.tube("Wood", [(0, 0.55, 0), (0, 2.3, 0)], [0.024, 0.02], 7)
            b.board("Paint", (0, 0.02, -0.008), (0, 0.6, -0.008), (0, 0, 1), 0.14, 0.016, chamfer=0.006, taper=0.6)


@piece("shore/pot")
def crab_pot(b):
    """A creel: hoops on a slatted floor under a net."""
    for z in (-0.24, -0.08, 0.08, 0.24):
        b.board("Wood", (-0.4, 0, z), (0.4, 0, z), (0, 1, 0), 0.05, 0.022)
    for x in (-0.38, 0, 0.38):
        b.board("Wood", (x, 0.02, -0.28), (x, 0.02, 0.28), (0, 1, 0), 0.05, 0.02)
        b.tube("Wood", [(x, 0.03 + 0.36 * math.sin(a), 0.26 * math.cos(a)) for a in (math.pi * k / 10 for k in range(11))], 0.011, 5)
    for a in (0.0, math.pi / 3, math.pi / 2, 2 * math.pi / 3, math.pi):
        b.tube("Wood", [(-0.4, 0.03 + 0.37 * math.sin(a), 0.27 * math.cos(a)), (0.4, 0.03 + 0.37 * math.sin(a), 0.27 * math.cos(a))], 0.009, 5)
    skin = [[(x, 0.03 + 0.375 * math.sin(a), 0.275 * math.cos(a)) for a in (math.pi * k / 10 for k in range(11))] for x in (-0.39, 0.39)]
    b.loft("Net", skin, closed=False, crease=80)
    for x in (-0.39, 0.39):
        ring = [(x, 0.03 + 0.375 * math.sin(a), 0.275 * math.cos(a)) for a in (math.pi * k / 10 for k in range(11))]
        b.flat("Net", ring if x < 0 else ring[::-1], along=(0, 1, 0))
    b.tube("Rope", [(0.3, 0.1, 0.28), (0.45, 0.02, 0.4), (0.3, 0.015, 0.55), (0.05, 0.015, 0.45), (0.1, 0.02, 0.35)], 0.01, 5)


@piece("shore/pots")
def crab_pots(b):
    for x, y, z, turned in ((-0.5, 0, 0, 6), (0.42, 0, 0.05, -4), (-0.05, 0.41, 0.0, 14)):
        with b.at(move(x, y, z), turn("Y", turned)):
            crab_pot(b)


@piece("shore/net_pile")
def net_pile(b):
    """A heap of net with its floats."""
    b.lump("Net", (0, 0.13, 0), (1.7, 0.55, 1.2), square=0.15, rough=0.3, rings=8, sides=18, flat_foot=0.45, tone=1)
    b.lump("Net", (0.3, 0.3, 0.1), (1.0, 0.45, 0.8), square=0.1, rough=0.35, rings=7, sides=14, tone=4)
    b.lump("Rope", (0.02, 0.10, 0), (1.55, 0.46, 1.05), square=0.15, rough=0.28, rings=8, sides=18, flat_foot=0.45, tone=1, kind=DARK)
    for k in range(12):
        a, r = b.r.uniform(0, TAU), b.r.uniform(0.2, 0.85)
        with b.at(move(math.sin(a) * r, 0.42 * (1 - r * 0.75) + 0.05, math.cos(a) * r * 0.7), turn("Y", b.r.uniform(0, 180)), turn("Z", b.r.uniform(-30, 30))):
            b.tube("Paint", [(-0.055, 0, 0), (0.055, 0, 0)], 0.045, 8)
    path = [vec(math.sin(k * 0.9) * (0.5 + 0.03 * k), 0.40 - 0.018 * k, math.cos(k * 0.9) * (0.4 + 0.02 * k)) for k in range(20)]
    b.tube("Rope", path, 0.014, 5)


@piece("shore/net_hung")
def net_hung(b):
    """A net hung to dry between two poles 3 m apart."""
    for x in (-1.5, 1.5):
        b.log((x, -0.6, 0), (x, 2.2, 0), 0.055, "Wood", steps=2, sides=8)
    b.log((-1.75, 2.1, 0), (1.75, 2.12, 0), 0.04, "Wood", steps=2, sides=7)
    columns, rows = 14, 6
    grid = []
    for row in range(rows + 1):
        t = row / rows
        grid.append([
            vec(-1.42 + 2.84 * k / columns, 2.08 - t * (1.35 + 0.35 * math.sin(k * 0.7 + 1)) - 0.05 * math.sin(k * math.pi / 2) ** 2 * (1 - t), 0.05 + 0.10 * math.sin(k * 1.3) * (0.4 + t) + 0.05 * math.sin(k * 0.6 + row))
            for k in range(columns + 1)
        ])
    b.loft("Net", grid[::-1], closed=False, crease=80)
    for k in range(0, columns + 1, 2):
        p = grid[-1][k]
        b.lump("Paint", p, (0.09, 0.09, 0.09), seed=1, rough=0, square=0, rings=5, sides=8)


@piece("shore/buoy")
def buoy(b):
    b.lump("Paint", (0, 0.26, 0), (0.52, 0.54, 0.52), seed=1, rough=0.01, square=0.0, rings=10, sides=16)
    b.tube("Paint", [(0, 0.48, 0), (0, 0.62, 0)], [0.07, 0.05], 8)
    b.tube("Rope", [(math.cos(a) * 0.07, 0.6 + math.sin(a) * 0.07, 0) for a in (TAU * k / 10 for k in range(11))], 0.015, 5, closed=True)


@piece("shore/buoys")
def buoys(b):
    """Small floats on a rope, to hang on a wall behind them (Z = 0)."""
    b.tube("Rust", [(0, 1.7, 0), (0, 1.7, 0.09)], 0.008, 5)
    for k in range(5):
        x, y = -0.16 + 0.08 * k, 1.05 + 0.14 * (k % 3) - 0.1 * (k == 4)
        b.tube("Rope", [(0, 1.7, 0.07), (x, y + 0.2, 0.1 + 0.02 * (k % 2))], 0.006, 4)
        with b.at(move(x, y, 0.11 + 0.04 * (k % 2))):
            b.lathe("Paint", [(0, -0.17), (0.06, -0.13), (0.075, 0.0), (0.06, 0.13), (0.02, 0.17), (0, 0.18)], 10)


@piece("shore/anchor")
def ship_anchor(b):
    with b.at(move(0, 0.1, 0), turn("X", -80)):
        b.tube("Rust", [(0, 0, 0), (0, 1.5, 0)], [0.055, 0.04], 8)
        b.tube("Rust", [(math.sin(a) * 0.62, 0.62 - math.cos(a) * 0.62, 0) for a in (math.radians(-62 + 12.4 * k) for k in range(11))], [0.02, 0.035, 0.045, 0.05, 0.055, 0.055, 0.055, 0.05, 0.045, 0.035, 0.02], 8)
        for side in (-1, 1):
            with b.at(move(side * 0.55, 0.34, 0), turn("Z", side * -28)):
                b.block("Rust", (0, 0, 0), (0.16, 0.24, 0.03), 0.008)
        b.tube("Rust", [(0, 1.35, -0.55), (0, 1.35, 0.55)], 0.032, 7)
        b.tube("Rust", [(math.cos(a) * 0.1, 1.6 + math.sin(a) * 0.1, 0) for a in (TAU * k / 12 for k in range(13))], 0.018, 6, closed=True)


@piece("shore/rope")
def rope_coil(b):
    path = [vec(math.sin(k * TAU / 14) * (0.30 - 0.0006 * k), 0.025 + 0.05 * (k // 28) + 0.012 * math.sin(k), math.cos(k * TAU / 14) * (0.30 - 0.0006 * k)) for k in range(100)]
    b.tube("Rope", path, 0.022, 6)


@piece("shore/rack")
def fish_rack(b):
    """A frame for drying fish, 3 m long, with a few that nobody took in."""
    for x in (-1.4, 1.4):
        b.log((x, -0.4, -0.7), (x, 2.1, 0.06), 0.045, "Wood", steps=2, sides=7)
        b.log((x, -0.4, 0.7), (x, 2.1, -0.06), 0.045, "Wood", steps=2, sides=7)
    poles = ((2.0, 0.0), (1.35, 0.25), (1.35, -0.25), (0.7, 0.45), (0.7, -0.45))
    for y, z in poles:
        b.log((-1.6, y, z), (1.6, y + b.r.uniform(-0.03, 0.03), z), 0.028, "Wood", steps=2, sides=6)
    for k in range(9):
        y, z = b.r.choice(poles[1:])
        x = b.r.uniform(-1.2, 1.2)
        with b.at(move(x, y - 0.24, z + 0.05)):
            b.lump("Cloth", (0, 0, 0), (0.10, 0.42, 0.035), square=0.1, rough=0.15, rings=6, sides=8, tone=14)


# The yard. -------------------------------------------------------------------------------------------


@piece("yard/well")
def well(b):
    count = 13
    for row in range(3):
        for k in range(count):
            a = TAU * (k + 0.5 * (row % 2)) / count
            out = vec(math.sin(a), 0, math.cos(a))
            b.stone("Stone", out * 0.78 + vec(0, 0.14 + 0.27 * row, 0), out, (0, 1, 0), TAU * 0.84 / count, 0.26, 0.09)
    b.lathe("Rubble", [(0.8, -0.4), (0.8, 0.83), (0.58, 0.83), (0.55, -0.3), (0, -0.3)], 24, tone=5, crease=30)
    for k in range(count):
        a = TAU * k / count
        with b.at(turn("Y", math.degrees(a)), move(0, 0.87, 0.70)):
            b.lump("Stone", (0, 0, 0), (0.4, 0.16, 0.38), square=0.75, rough=0.12, rings=4, sides=8)
    for x in (-0.78, 0.78):
        b.beam("Wood", (x, 0, 0), (x, 2.05, 0), 0.12, 0.12, up=(0, 0, 1), wander=0.02)
    b.tube("Wood", [(-0.85, 1.45, 0), (0.95, 1.45, 0)], 0.075, 9, cap_look="Endgrain")
    b.tube("Rust", [(0.95, 1.45, 0), (1.05, 1.45, 0), (1.05, 1.2, 0), (1.2, 1.2, 0)], 0.013, 6)
    b.tube("Rope", [(math.cos(k * TAU / 8) * 0.0 + -0.12 + 0.03 * k / 8, 1.45 + math.cos(k * TAU / 8) * 0.09, math.sin(k * TAU / 8) * 0.09) for k in range(57)], 0.012, 5)
    b.tube("Rope", [(0.05, 1.45, 0.09), (0.05, 0.75, 0.09)], 0.012, 5)
    for side in (-1, 1):
        with b.at(scale(1, 1, side), move(0, 2.42, 0), turn("X", 40)):
            for k in range(3):
                b.board("Wood", (-1.05, 0.0, 0.12 + 0.21 * k), (1.05, 0.0, 0.12 + 0.21 * k), (0, 1, 0.1), 0.23, 0.02, wander=0.015)
    b.beam("Wood", (-0.95, 2.36, 0), (0.95, 2.36, 0), 0.07, 0.09)
    for x in (-0.78, 0.78):
        for side in (-1, 1):
            b.beam("Wood", (x, 2.36, 0), (x, 1.95, side * 0.5), 0.06, 0.07)


def wheel(b, r=0.55):
    """A spoked wheel in the plane X = 0."""
    with b.at(turn("Z", 90)):
        b.lathe("Rust", [(r, -0.03), (r + 0.012, -0.03), (r + 0.012, 0.03), (r, 0.03)], 28)
        b.lathe("Wood", [(r - 0.07, -0.028), (r, -0.028), (r, 0.028), (r - 0.07, 0.028), (r - 0.07, -0.028)], 28, crease=30)
        b.lathe("Wood", [(0, -0.12), (0.05, -0.12), (0.08, -0.05), (0.08, 0.05), (0.05, 0.12), (0, 0.12)], 12)
    for k in range(10):
        a = TAU * k / 10
        b.beam("Wood", (0, math.sin(a) * 0.06, math.cos(a) * 0.06), (0, math.sin(a) * (r - 0.05), math.cos(a) * (r - 0.05)), 0.04, 0.05, up=(1, 0, 0), chamfer=0.01)


@piece("yard/cart")
def cart(b):
    """A hand cart that rests on its shafts, towards +Z."""
    with b.at(move(0, 0.56, 0), turn("X", 13)):
        for x in (-0.68, 0.68):
            with b.at(move(x, 0, 0)):
                wheel(b)
            b.beam("Wood", (x * 0.72, 0.16, -0.95), (x * 0.72, 0.16, 2.1), 0.07, 0.09, chamfer=0.012)
        b.tube("Rust", [(-0.75, 0, 0), (0.75, 0, 0)], 0.025, 7)
        for k in range(8):
            z = -0.9 + 0.225 * k
            b.board("Wood", (-0.56, 0.21, z), (0.56, 0.21, z), (0, 1, 0), 0.215, 0.025, wander=0.01)
        for x in (-0.56, 0.56):
            for y in (0.34, 0.52):
                b.board("Wood", (x, y, -0.98), (x, y, 0.75), (1 if x > 0 else -1, 0, 0), 0.16, 0.022, wander=0.01)
            for z in (-0.9, -0.1, 0.68):
                b.beam("Wood", (x, 0.1, z), (x, 0.63, z), 0.05, 0.05, up=(0, 0, 1))
        for y in (0.34, 0.52):
            b.board("Wood", (-0.55, y, -0.99), (0.55, y, -0.99), (0, 0, -1), 0.16, 0.022)


@piece("yard/wheel")
def loose_wheel(b):
    """One that leans on what is behind it."""
    with b.at(move(0, 0.55, 0.16), turn("X", -14), turn("Y", 90)):
        wheel(b)


@piece("yard/haystack")
def haystack(b):
    b.lump("Hay", (0, 0.95, 0), (2.9, 2.5, 2.7), square=0.1, rough=0.10, rings=10, sides=22, flat_foot=0.76)
    b.log((0, 1.6, 0), (0.03, 2.75, 0), 0.04, "Wood", sides=6, steps=1)
    for k in range(70):
        a, h = b.r.uniform(0, TAU), b.r.uniform(0.02, 1.0)
        r = 1.42 * math.sqrt(max(0.02, 1 - (max(h * 1.9 - 0.7, 0) / 1.35) ** 2))
        p = vec(math.sin(a) * r, h * 1.9, math.cos(a) * r * 0.93)
        out = unit(vec(math.sin(a), 0.3, math.cos(a)))
        side = vec(math.cos(a), 0, -math.sin(a))
        way = unit(vec(0, -1, 0) + side * b.r.uniform(-0.7, 0.7) + out * 0.35)
        for face in (1, -1):
            corners = [p - side * 0.06, p + side * 0.06, p + way * b.r.uniform(0.18, 0.34)]
            b.flat("Hay", corners[::face], along=way)


@piece("yard/bale")
def bale(b):
    b.lump("Hay", (0, 0.23, 0), (0.98, 0.48, 0.52), square=0.96, rough=0.05, rings=8, sides=20)
    for x in (-0.22, 0.22):
        b.tube("Rope", [(x, 0.0, 0.262), (x, 0.462, 0.262), (x, 0.462, -0.262), (x, 0.0, -0.262)], 0.006, 4)


@piece("yard/trough")
def trough(b):
    for side in (-1, 1):
        b.board("Wood", (-0.8, 0.32, side * 0.17), (0.8, 0.32, side * 0.17), (0, -0.35, side), 0.32, 0.035)
        b.board("Wood", (side * 0.74, 0.32, -0.21), (side * 0.74, 0.32, 0.21), (side, 0, 0), 0.32, 0.03)
    b.board("Wood", (-0.76, 0.18, 0), (0.76, 0.18, 0), (0, 1, 0), 0.28, 0.03)
    for x in (-0.6, 0.6):
        b.beam("Wood", (x, 0, -0.25), (x, 0.42, 0.2), 0.06, 0.06)
        b.beam("Wood", (x + 0.06, 0, 0.25), (x + 0.06, 0.42, -0.2), 0.06, 0.06)


@piece("yard/sign", arms=((1.95, 1, 0.95), (1.68, -1, 0.8)))
@piece("yard/sign_three", arms=((2.05, 1, 0.8), (1.8, -1, 0.95), (1.55, 1, 0.7)))
def signpost(b, arms):
    b.beam("Wood", (0, -0.6, 0), (0.03, 2.3, 0), 0.12, 0.12, up=(0, 0, 1), chamfer=0.016, wander=0.03, steps=2)
    for y, side, long in arms:
        tilt = b.r.uniform(-0.05, 0.05)
        with b.at(turn("Y", b.r.uniform(-18, 18))):
            b.board("Paint", (-0.14 * side, y, 0.055), (long * side, y + tilt, 0.055), (0, 0, 1), 0.2, 0.028, wander=0.02)
            tip = [(long * side, y + tilt - 0.1, 0.083), (long * side + 0.13 * side, y + tilt, 0.083), (long * side, y + tilt + 0.1, 0.083)]
            back = [(x, h, 0.055) for x, h, _ in tip]
            b.flat("Paint", tip[::side], tone=2)
            b.flat("Paint", back[::-side], tone=2)


@piece("yard/hutch")
def hutch(b):
    """A hutch on legs, its front of wire."""
    for x in (-0.5, 0.5):
        for z in (-0.3, 0.3):
            leg(b, x, z, 1.1, 0.06)
    b.block("Wood", (0, 0.42, 0), (1.05, 0.03, 0.66), 0.004)
    for x in (-0.52, 0.52):
        b.board("Wood", (x, 0.44, 0), (x, 1.06, 0), (1 if x > 0 else -1, 0, 0), 0.66, 0.02)
    b.board("Wood", (0, 0.44, -0.32), (0, 1.06, -0.32), (0, 0, -1), 1.04, 0.02)
    b.flat("Net", [(-0.5, 0.44, 0.32), (0.5, 0.44, 0.32), (0.5, 1.06, 0.32), (-0.5, 1.06, 0.32)])
    with b.at(move(0, 1.12, 0), turn("X", 10)):
        for k in range(4):
            b.board("Wood", (-0.62, 0, -0.33 + 0.22 * k), (0.62, 0, -0.33 + 0.22 * k), (0, 1, 0), 0.23, 0.02)


# The camp. -------------------------------------------------------------------------------------------


@piece("camp/fire")
def campfire(b):
    for k in range(11):
        a = TAU * k / 11 + b.r.uniform(-0.1, 0.1)
        wide = b.r.uniform(0.2, 0.32)
        b.lump("Stone", (math.sin(a) * 0.55, wide * 0.22, math.cos(a) * 0.55), (wide, wide * 0.7, wide * 0.85), rings=5, sides=9, square=0.4)
    for k in range(6):
        a = TAU * k / 6 + b.r.uniform(-0.3, 0.3)
        b.log((math.sin(a) * 0.36, 0.05, math.cos(a) * 0.36), (math.sin(a) * -0.06, 0.24, math.cos(a) * -0.06), 0.045, sides=7, steps=1)
    b.lump("Cloth", (0, 0.0, 0), (0.95, 0.12, 0.95), square=0, rough=0.2, rings=5, sides=14, tone=15, seed=9)


@piece("camp/spit")
def spit(b):
    for x in (-0.75, 0.75):
        b.log((x, -0.2, 0), (x, 1.0, 0), 0.025, "Bark", sides=6, steps=1)
        b.log((x, 0.95, 0), (x + 0.02, 1.12, 0.08), 0.016, "Bark", sides=5, steps=1)
        b.log((x, 0.95, 0), (x + 0.02, 1.12, -0.08), 0.016, "Bark", sides=5, steps=1)
    b.log((-0.95, 1.03, 0), (0.95, 1.03, 0), 0.02, "Bark", sides=6, steps=2)
    b.tube("Rust", [(0, 1.02, 0), (0, 0.68, 0)], 0.005, 4)
    with b.at(move(0, 0.42, 0)):
        b.lathe("Rust", [(0, 0), (0.12, 0.01), (0.16, 0.08), (0.15, 0.2), (0.165, 0.21), (0.14, 0.2), (0.0, 0.05)], 14)
        b.tube("Rust", [(math.cos(a) * 0.15, 0.2 + math.sin(a) * 0.09, 0) for a in (math.pi * k / 8 for k in range(9))], 0.005, 4)


def cloth_sheet(b, corners, sag, tone, folds=0.02, across=10, down=8, ragged=0.0):
    """A sheet between four corners (foot left, foot right, head right, head left), hanging in, seen from both sides."""
    p, q, r, s = (vec(*c) for c in corners)
    normal = unit(np_cross(q - p, s - p))
    phase = b.r.uniform(0, 6)
    grid = []
    for n in range(down + 1):
        v = n / down
        row = []
        for k in range(across + 1):
            u = k / across
            at = (p * (1 - u) + q * u) * (1 - v) + (s * (1 - u) + r * u) * v
            hang = math.sin(math.pi * u) * math.sin(math.pi * v)
            at = at - normal * sag * hang + normal * folds * math.sin(u * 17 + phase + v * 3) * (1 - v * 0.6)
            if ragged and n == 0:
                at = at + (s - p) * b.r.uniform(0, ragged)
            row.append(at)
        grid.append(row)
    b.loft("Cloth", grid, closed=False, tone=tone, crease=80)
    b.loft("Cloth", [[at - normal * 0.006 for at in row[::-1]] for row in grid], closed=False, tone=tone, crease=80, kind=DARK)


def np_cross(a, c):
    return vec(a[1] * c[2] - a[2] * c[1], a[2] * c[0] - a[0] * c[2], a[0] * c[1] - a[1] * c[0])


@piece("camp/tent")
def tent(b):
    """A ridge tent, 2.4 m long along Z, 2 m wide, one flap tied back."""
    for z in (-1.2, 1.2):
        b.log((0, 0, z), (0, 1.62, z), 0.028, "Wood", sides=7, steps=1)
    b.log((0, 1.56, -1.4), (0, 1.56, 1.4), 0.025, "Wood", sides=7, steps=1)
    cloth_sheet(b, ((1.05, 0.02, 1.2), (1.05, 0.02, -1.2), (0.02, 1.6, -1.2), (0.02, 1.6, 1.2)), 0.09, 4)
    cloth_sheet(b, ((-1.05, 0.02, -1.2), (-1.05, 0.02, 1.2), (-0.02, 1.6, 1.2), (-0.02, 1.6, -1.2)), 0.09, 4)
    cloth_sheet(b, ((1.03, 0.02, -1.2), (-1.03, 0.02, -1.2), (-0.03, 1.58, -1.2), (0.03, 1.58, -1.2)), 0.03, 5, across=6)
    cloth_sheet(b, ((-1.03, 0.02, 1.2), (-0.3, 0.02, 1.35), (0.0, 1.58, 1.2), (-0.03, 1.58, 1.2)), 0.02, 5, across=5)
    cloth_sheet(b, ((0.72, 0.02, 1.32), (1.03, 0.02, 1.2), (0.03, 1.58, 1.2), (0.0, 1.58, 1.2)), 0.02, 5, across=5)
    for side in (-1, 1):
        for z in (-1.2, 0, 1.2):
            b.tube("Rope", [(side * 0.8, 0.42, z), (side * 1.65, 0.0, z * 1.1)], 0.006, 4)
            b.log((side * 1.62, 0.12, z * 1.1), (side * 1.68, -0.15, z * 1.1), 0.015, "Wood", sides=5, steps=1)


@piece("camp/tarp")
def tarp(b):
    """A sheet stretched from two high poles to two low ones, 3 by 2.6 m, open to +Z."""
    for x in (-1.45, 1.45):
        b.log((x, -0.3, 1.2), (x * 1.02, 2.1, 1.2), 0.035, "Bark", sides=7, steps=2)
        b.log((x, -0.3, -1.3), (x * 1.02, 1.0, -1.3), 0.035, "Bark", sides=7, steps=2)
        b.tube("Rope", [(x, 2.05, 1.2), (x * 1.5, 0.0, 2.4)], 0.007, 4)
    b.log((-1.6, 2.04, 1.2), (1.6, 2.04, 1.2), 0.03, "Bark", sides=7, steps=2)
    cloth_sheet(b, ((-1.5, 2.08, 1.35), (1.5, 2.08, 1.35), (1.5, 1.0, -1.35), (-1.5, 1.0, -1.35)), 0.16, 8, folds=0.012, ragged=0.03)


@piece("camp/bedroll")
def bedroll(b):
    b.lump("Cloth", (0, 0.05, 0), (0.75, 0.12, 1.9), square=0.85, rough=0.14, rings=6, sides=16, tone=12)
    with b.at(move(0, 0.14, -0.78), turn("Z", 90)):
        b.lathe("Cloth", [(0, -0.34), (0.11, -0.33), (0.12, 0.0), (0.11, 0.33), (0, 0.34)], 12, tone=6)


@piece("camp/hides")
def hides(b):
    """A frame with a stretched hide."""
    for x in (-0.75, 0.75):
        b.log((x, -0.3, 0), (x * 0.9, 1.9, -0.25), 0.035, "Bark", sides=7, steps=2)
    for y, z in ((0.25, 0.0), (1.75, -0.2)):
        b.log((-0.9, y, z), (0.9, y, z), 0.03, "Bark", sides=7, steps=2)
    shape = [(-0.42, 0.42), (-0.2, 0.5), (0.0, 0.40), (0.2, 0.5), (0.42, 0.42), (0.36, 0.75), (0.45, 1.05), (0.36, 1.4), (0.5, 1.6), (0.15, 1.52), (0, 1.62), (-0.15, 1.52), (-0.5, 1.6), (-0.36, 1.4), (-0.45, 1.05), (-0.36, 0.75)]
    skin = [(x, y, -0.13 * (y - 0.25) - 0.02) for x, y in shape]
    b.flat("Cloth", skin, tone=14)
    b.flat("Cloth", [(x, y, z - 0.008) for x, y, z in skin[::-1]], tone=11)
    for x, y in ((-0.42, 0.42), (0.42, 0.42), (0.5, 1.6), (-0.5, 1.6)):
        b.tube("Rope", [(x, y, -0.13 * (y - 0.25) - 0.02), (x * 1.55, y * (1.08 if y > 1 else 0.6), -0.13 * (y - 0.25))], 0.005, 4)


# Graves. ---------------------------------------------------------------------------------------------


def slab(b, outline, thick, lean=(0, 0)):
    """A standing stone cut to an outline in X and Y."""
    with b.at(turn("X", lean[0]), turn("Z", lean[1])):
        grow = lambda d, z: [((x - 0) * (1 - d / 0.3) if abs(x) > 0.01 else x, y - (d if y > 0.3 else 0), z) for x, y in outline]
        b.loft("Stone", [grow(0.02, -thick / 2), grow(0, -thick / 2 + 0.02), grow(0, thick / 2 - 0.02), grow(0.02, thick / 2)], crease=35)


@piece("grave/round")
def grave_round(b):
    outline = [(0.27, -0.4), (0.28, 0.62)] + [(0.28 * math.cos(math.pi * k / 8), 0.62 + 0.26 * math.sin(math.pi * k / 8)) for k in range(1, 8)] + [(-0.28, 0.62), (-0.27, -0.4)]
    slab(b, outline, 0.13, (-5, 3))


@piece("grave/plain")
def grave_plain(b):
    slab(b, [(0.24, -0.4), (0.25, 0.66), (0.16, 0.78), (-0.05, 0.8), (-0.2, 0.74), (-0.24, 0.6), (-0.23, -0.4)], 0.15, (7, -6))


@piece("grave/cross")
def grave_cross(b):
    outline = [(0.13, 0.0), (0.09, 0.72), (0.3, 0.72), (0.3, 0.9), (0.085, 0.9), (0.08, 1.25), (-0.08, 1.25), (-0.085, 0.9), (-0.3, 0.9), (-0.3, 0.72), (-0.09, 0.72), (-0.13, 0.0)]
    slab(b, outline, 0.13, (-3, -2))
    # The ring of the old crosses of the west.
    b.tube("Stone", [(math.cos(a) * 0.235, 0.81 + math.sin(a) * 0.235, 0) for a in (TAU * k / 20 for k in range(21))], 0.036, 6, closed=True)
    b.block("Stone", (0, 0.02, 0), (0.62, 0.3, 0.42), 0.04, wander=0.05)


@piece("grave/wood")
def grave_wood(b):
    b.board("Wood", (0, -0.4, -0.02), (0.05, 0.95, -0.02), (0, 0, 1), 0.11, 0.035, wander=0.03)
    b.board("Wood", (-0.27, 0.62, 0.015), (0.31, 0.70, 0.015), (0, 0, 1), 0.10, 0.03, wander=0.03)


@piece("grave/mound")
def mound(b):
    for k in range(16):
        a = TAU * k / 16
        wide = b.r.uniform(0.18, 0.3)
        b.lump("Stone", (math.sin(a) * 0.45, 0.05, math.cos(a) * 1.0), (wide, wide * 0.7, wide), rings=4, sides=8, square=0.4)
