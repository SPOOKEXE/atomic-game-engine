"""Makes the ground materials of the Island and Oasis demos.

    python3 builtin_demos/shared/source/ground/make.py            every graph
    python3 builtin_demos/shared/source/ground/make.py stones     one of them

Each function is one image graph. The text it writes beside this folder is what the build bakes.
"""

import math
import sys
from pathlib import Path

from graph import Graph

PACK = Path(__file__).resolve().parents[2] / "assets/image/ground"


# Parts more than one ground is made of. -------------------------------------------------------------


def polygon(g: Graph, side: int, seed: int, corners: int, wander: float) -> str:
    """0 in the middle and 1 at the edge of an uneven polygon: the farthest of so many straight sides."""
    farthest = None
    for index in range(corners):
        # Any fixed numbers will do that spread the sides unevenly.
        spread = math.sin(seed * 12.9898 + index * 78.233) * 0.5
        angle = 2 * math.pi * (index + spread * wander) / corners
        reach = 0.36 + 0.09 * math.sin(seed * 4.1 + index * 2.7)
        edge = g.add(
            "gradient", [], width=side, height=side, start_x=0.5, start_y=0.5,
            end_x=round(0.5 + math.cos(angle) * reach, 4), end_y=round(0.5 + math.sin(angle) * reach, 4),
        )
        farthest = edge if farthest is None else g.highest(farthest, edge)
    return farthest


def stone_stamp(g: Graph, seed: int, corners: int, round_: float, flat: float, side: int = 128, dents: float = 0.06) -> str:
    """One stone for `scatter`: red the height, green the grain it carries, alpha the shape."""
    shape = polygon(g, side, seed, corners, 0.9)
    ball = g.add("gradient", [], width=side, height=side, type="radial", start_x=0.5, start_y=0.5, end_x=0.93, end_y=0.5)
    shape = g.mix(shape, ball, round_)
    dent = g.pick(
        "0.r 1.r zero one",
        g.noise(3, 3, seed + 100, width=side, height=side), g.noise(3, 3, seed + 171, width=side, height=side),
    )
    shape = g.bend(shape, dent, side * dents, seamless=None)
    grain = g.noise(7, 5, seed + 200, width=side, height=side, gain=0.6)
    top = g.curve(shape, (0, 1), (flat, 0.93), (0.8, 0.7), (0.93, 0.4), (1, 0.1))
    top = g.mix(top, grain, 0.14)
    return g.pick("0.r 1.r zero 2.r", top, grain, g.levels(shape, 0.985, 0.975))


def leaf_stamp(g: Graph, seed: int, width: tuple, bend: float, ribs: float, side: int = 64) -> str:
    """A blade or a leaf that lies along Y: red its height, green how far along it, alpha the shape.

    `width` is its breadth at so many places from the foot to the tip, as points of a curve.
    """
    across = g.add("wave", [], width=side, height=side, scale=1, profile="triangle")
    along = g.add("gradient", [], width=side, height=side, end_x=0, end_y=1)
    shape = g.levels(g.plus(across, g.curve(along, *width)), 0.98, 1.02)
    # Folded along the middle, with ribs that run to the sides.
    body = g.times(g.curve(along, (0, 0.3), (0.45, 1), (1, 0.35)), g.levels(across, 0, 1, 0.45, 1))
    if ribs:
        slant = g.add("wave", [], width=side, height=side, scale=ribs, degrees=62, profile="triangle")
        other = g.add("flip", [slant], horizontal=True, vertical=False)
        half = g.levels(g.add("gradient", [], width=side, height=side), 0.499, 0.501)
        body = g.times(body, g.levels(g.mix(slant, other, half), 0, 1, 0.82, 1))
    leaf = g.pick("0.r 1.r zero 2.r", body, along, shape)
    if not bend:
        return leaf
    sideways = g.pick("0.r 1.r zero one", g.curve(along, (0, 0.5 - bend), (0.5, 0.5 + bend), (1, 0.5 - bend)), g.grey(0.5, side))
    return g.add("warp", [leaf, sideways], strength=side / 2, seamless=None)


def solid(g: Graph, image: str) -> str:
    """A scatter with zero, and not nothing, between its copies."""
    return g.mix(g.grey(0), image, 1)


def pile(g: Graph, under: str, over: str, soft: float = 0.01) -> str:
    """The higher of two scatters at every pixel, with all it carries."""
    difference = g.minus(over, under)
    return g.mix(under, over, g.levels(difference, 0, soft))


def lift(g: Graph, scatter: str, low: float, high: float) -> str:
    """Brings the height of a scatter into a range, and keeps the rest of it."""
    return g.levels(scatter, 0, 1, low, high, channels="r")


def finish(g: Graph, colour: str, height: str, roughness: str, occlusion: str, relief: float, metres: float) -> None:
    """The three maps of a material. `relief` is how far its height reaches over a tile of `metres`."""
    g.output("colour", colour, "srgb")
    g.output("normal", g.add("normal", [height], strength=round(relief * g.side / metres, 2)), "linear")
    g.output("surface", g.surface("surface", roughness, occlusion, height), "linear")


# The grounds. ---------------------------------------------------------------------------------------


def gravel(g: Graph, look: dict) -> None:
    """Stones that lie over each other with sand between them. `look` says of what kind they are."""
    metres, relief = look["metres"], look["relief"]
    silt = g.noise(5, 8, 1, gain=0.62)
    grit = g.noise(180, 2, 2)
    bed = g.plus(g.levels(silt, 0.25, 0.75, 0.0, 0.16), g.levels(grit, 0.3, 0.7, 0, 0.03), name="bed")
    patches = g.levels(g.noise(3, 3, 3), 0.38, 0.6, name="patches")
    a, b, c = (stone_stamp(g, seed, corners, round_, flat) for seed, corners, round_, flat in look["stamps"])
    chips = g.scatter(b, cells=64, copies=5, size_x=1.0, size_y=0.75, size_random=0.6, depth=0.6, lean=0.3, seed=11, name="chips")
    pebbles = g.scatter(a, cells=34, copies=5, size_x=1.1, size_y=0.8, size_random=0.6, depth=0.6, lean=0.28, seed=12, name="pebbles")
    cobbles = g.scatter(
        c, g.levels(patches, 0, 1, *look["cobbles"]), cells=16, copies=3, size_x=1.15, size_y=0.85, size_random=0.6,
        depth=0.5, lean=0.25, seed=13, name="cobbles",
    )
    slabs = g.scatter(
        a, g.levels(patches, 0, 1, *look["slabs"]), cells=7, copies=2, size_x=1.0, size_y=0.75, size_random=0.5,
        depth=0.35, lean=0.18, seed=look["seed"], name="slabs",
    )
    ground = g.pick("0.r 1.r 2.r one", bed, grit, g.grey(0.5))
    all_ = pile(g, ground, lift(g, solid(g, chips), 0.0, 0.24))
    all_ = pile(g, all_, lift(g, solid(g, pebbles), 0.0, 0.42))
    all_ = pile(g, all_, lift(g, solid(g, cobbles), 0.0, 0.68))
    all_ = pile(g, all_, lift(g, solid(g, slabs), 0.0, 1.0))
    height = g.pick("0.r 0.r 0.r one", all_, name="height")
    is_stone = g.levels(g.minus(height, bed), 0.0, 0.02)
    # Colour: every stone its own, then its grain, dust on what lies low, and bleached edges.
    own = g.ramp(all_, *look["stones"], factor="blue")
    grain = g.pick("0.g 0.g 0.g one", all_)
    own = g.mix(own, grain, 0.5, "overlay")
    own = g.mix(own, g.noise(90, 4, 21, gain=0.7), 0.35, "overlay")
    own = g.mix(own, g.noise(300, 2, 23, gain=0.7), 0.3, "overlay")
    sand = g.ramp(g.noise(24, 6, 22, gain=0.7), *look["sand"])
    sand = g.mix(sand, grit, 0.5, "overlay")
    colour = g.mix(sand, own, is_stone)
    colour = g.mix(colour, sand, g.levels(height, 0.12, 0.34, 0.6, 0))
    near, wide = g.hollows(height, 5, 7), g.hollows(height, 22, 4)
    occlusion = g.levels(g.times(near, wide), 0, 1, 0.1, 1, name="occlusion")
    colour = g.mix(colour, g.levels(near, 0, 1, 0.45, 1), 0.8, "multiply")
    colour = g.mix(colour, g.levels(patches, 0, 1, 0.45, 0.53), 0.6, "overlay")
    roughness = g.mix(g.grey(0.92), g.levels(grain, 0.2, 0.8, 0.66, 0.86), is_stone)
    finish(g, colour, height, roughness, occlusion, relief, metres)


def stones(g: Graph) -> None:
    """The stones of a mountain river: broken, half worn, brown and grey, with sand between them."""
    gravel(g, {
        "metres": 2.9, "relief": 0.14, "seed": 15, "cobbles": (0.3, 0.9), "slabs": (0.0, 0.45),
        "stamps": ((1, 5, 0.35, 0.6), (2, 5, 0.2, 0.62), (3, 6, 0.55, 0.45)),
        "stones": (
            (0, "#605a53"), (0.16, "#857a6d"), (0.3, "#6d6a66"), (0.42, "#958772"), (0.55, "#78716a"), (0.66, "#846a5a"),
            (0.74, "#676868"), (0.86, "#9c9081"), (0.94, "#73685c"), (1, "#82817e"),
        ),
        "sand": ((0.25, "#5f5343"), (0.5, "#83745e"), (0.75, "#a3937a")),
    })


def pebbles(g: Graph) -> None:
    """Shingle that waves have rolled smooth: round, pale, grey and cream."""
    gravel(g, {
        "metres": 2.2, "relief": 0.11, "seed": 27, "cobbles": (0.35, 0.95), "slabs": (0.0, 0.3),
        "stamps": ((5, 7, 0.88, 0.3), (6, 6, 0.8, 0.35), (7, 8, 0.92, 0.25)),
        "stones": (
            (0, "#8b8a86"), (0.15, "#a89d8c"), (0.3, "#77797a"), (0.45, "#b3a894"), (0.6, "#908c85"), (0.72, "#a08c78"),
            (0.84, "#6b7074"), (0.93, "#c0b8a8"), (1, "#979a9b"),
        ),
        "sand": ((0.25, "#7d705c"), (0.5, "#9f907a"), (0.75, "#bcae96")),
    })


BLADE = ((0, 0.12), (0.3, 0.2), (0.7, 0.14), (1, 0.0))
BROAD = ((0, 0.02), (0.15, 0.4), (0.4, 0.85), (0.7, 0.6), (1, 0.02))


def meadow(g: Graph) -> None:
    """Short grass seen from above: blades every way over old straw, with herbs and a little bare soil."""
    metres, relief = 3.4, 0.04
    soil = g.levels(g.noise(40, 6, 1, gain=0.65), 0.3, 0.7, 0, 0.22, name="soil")
    clumps = g.levels(g.noise(9, 4, 3), 0.36, 0.64, name="clumps")
    bent, other = leaf_stamp(g, 1, BLADE, 0.16, 0), leaf_stamp(g, 2, BLADE, -0.12, 0)
    herb = leaf_stamp(g, 3, BROAD, 0, 5)
    straw = g.scatter(bent, cells=26, copies=16, size_x=0.34, size_y=1.25, size_random=0.5, depth=0.7, lean=0.1, seed=31, name="straw")
    low = g.scatter(
        other, g.levels(clumps, 0, 1, 0.45, 1), cells=30, copies=16, size_x=0.4, size_y=1.3, size_random=0.5,
        depth=0.7, lean=0.2, seed=32, name="low",
    )
    high = g.scatter(
        bent, g.levels(clumps, 0.1, 0.9, 0.12, 1), cells=30, copies=16, size_x=0.42, size_y=1.5, size_random=0.5,
        depth=0.6, lean=0.25, seed=33, name="high",
    )
    herbs = g.scatter(
        herb, g.levels(g.noise(7, 3, 5), 0.44, 0.75, 0, 0.5), cells=34, copies=6, size_x=0.55, size_y=0.75, size_random=0.5,
        depth=0.6, lean=0.2, seed=34, name="herbs",
    )
    ground = g.pick("0.r 0.r zero one", soil)
    dead = pile(g, ground, lift(g, solid(g, straw), 0, 0.42))
    is_dead = g.levels(g.minus(dead, soil), 0, 0.01)
    green = pile(g, lift(g, solid(g, low), 0, 0.74), lift(g, solid(g, high), 0, 1))
    green = pile(g, green, lift(g, solid(g, herbs), 0, 0.86))
    is_green = g.levels(g.minus(green, dead), 0, 0.01)
    height = g.pick("0.r 0.r 0.r one", g.highest(dead, green), name="height")
    earth = g.ramp(g.noise(50, 5, 41, gain=0.7), (0.3, "#2b2118"), (0.7, "#4e3f2e"))
    hay = g.ramp(dead, (0, "#7d6c48"), (0.4, "#94825a"), (0.7, "#6b5a3b"), (1, "#a8976d"), factor="blue")
    leafy = g.ramp(
        green, (0, "#47591f"), (0.25, "#5a6b2a"), (0.45, "#3d4f1c"), (0.65, "#6d7a34"), (0.82, "#4c6126"), (0.95, "#7f8440"),
        (1, "#8f8a50"), factor="blue",
    )
    # Pale at the foot, and yellow at the tips of some.
    leafy = g.mix(leafy, g.ramp(green, (0, "#8c8a58"), (0.3, "#5a6a2c"), (0.8, "#55652a"), (1, "#8c8650"), factor="green"), 0.4)
    colour = g.mix(g.mix(earth, hay, is_dead), leafy, is_green)
    near, wide = g.hollows(height, 4, 3.2), g.hollows(height, 14, 2.6)
    occlusion = g.levels(g.times(near, wide), 0, 1, 0.12, 1, name="occlusion")
    colour = g.mix(colour, g.levels(near, 0, 1, 0.35, 1), 0.85, "multiply")
    # Some of the meadow is greener than the rest.
    colour = g.mix(colour, g.ramp(g.noise(4, 4, 6), (0.3, "#8d8270"), (0.7, "#72846c")), 0.5, "overlay")
    roughness = g.levels(g.mix(g.grey(0.95), g.grey(0.72), is_green), 0, 1, 0, 1)
    finish(g, colour, height, roughness, occlusion, relief, metres)


def woodland(g: Graph) -> None:
    """The floor of a broad-leaved wood: brown leaves in drifts, twigs, dark mould and cushions of moss."""
    metres, relief = 3.2, 0.085
    mould = g.levels(g.noise(30, 7, 1, gain=0.68), 0.28, 0.72, 0, 0.3, name="mould")
    drift = g.levels(g.noise(5, 4, 3), 0.36, 0.62, name="drift")
    broad, narrow = leaf_stamp(g, 1, BROAD, 0.05, 6, 96), leaf_stamp(g, 2, ((0, 0.02), (0.2, 0.5), (0.5, 0.62), (0.8, 0.35), (1, 0.0)), -0.12, 7, 96)
    stick = leaf_stamp(g, 3, ((0, 0.1), (0.5, 0.09), (1, 0.05)), 0.07, 0, 96)
    crumbs = g.scatter(narrow, cells=52, copies=8, size_x=0.5, size_y=0.9, size_random=0.6, depth=0.6, lean=0.35, seed=51, name="crumbs")
    under = g.scatter(broad, g.levels(drift, 0, 1, 0.5, 1), cells=17, copies=7, size_x=0.75, size_y=1.05, size_random=0.45, depth=0.55, lean=0.4, seed=52, name="under")
    over = g.scatter(narrow, g.levels(drift, 0.2, 1, 0.05, 0.9), cells=15, copies=5, size_x=0.66, size_y=1.15, size_random=0.4, depth=0.45, lean=0.5, seed=53, name="over")
    sticks = g.scatter(stick, cells=7, copies=2, size_x=0.35, size_y=1.6, size_random=0.6, depth=0.4, lean=0.1, seed=54, name="sticks")
    leaves = pile(g, lift(g, solid(g, crumbs), 0, 0.5), lift(g, solid(g, under), 0, 0.72))
    leaves = pile(g, leaves, lift(g, solid(g, over), 0, 0.92))
    is_leaf = g.levels(g.minus(leaves, mould), 0, 0.01)
    # Moss grows where no leaves lie.
    cushion = g.invert(g.cells(16, "f1", 7))
    fuzz = g.scatter(narrow, cells=90, copies=10, size_x=0.4, size_y=1.0, size_random=0.5, depth=0.7, lean=0.2, seed=55, name="fuzz")
    moss = g.plus(g.levels(cushion, 0.25, 0.95, 0, 0.55), g.levels(fuzz, 0, 1, 0, 0.16))
    moss = g.times(moss, g.levels(g.minus(g.noise(4, 5, 8), g.levels(drift, 0, 1, 0, 0.22)), 0.36, 0.47), name="moss")
    leafy = g.highest(mould, leaves)
    is_moss = g.levels(g.minus(moss, leafy), 0, 0.02)
    floor = g.highest(leafy, moss)
    wood = lift(g, solid(g, sticks), 0, 1)
    is_wood = g.levels(g.minus(wood, floor), 0, 0.01)
    height = g.pick("0.r 0.r 0.r one", g.highest(floor, wood), name="height")
    earth = g.ramp(g.noise(60, 5, 41, gain=0.7), (0.3, "#1f1711"), (0.7, "#43352a"))
    brown = g.ramp(
        leaves, (0, "#5d4128"), (0.18, "#7a5a37"), (0.36, "#4a3423"), (0.52, "#8e7048"), (0.66, "#694a30"), (0.8, "#857153"),
        (0.92, "#57432f"), (1, "#70502f"), factor="blue",
    )
    brown = g.mix(brown, g.noise(110, 4, 42, gain=0.7), 0.4, "overlay")
    green = g.ramp(g.pick("0.r 0.r 0.r one", moss), (0.1, "#2d3216"), (0.4, "#474f24"), (0.7, "#626936"))
    bark = g.mix(g.ramp(wood, (0, "#4d4136"), (0.6, "#6d6053"), (1, "#83786a"), factor="blue"), g.noise(120, 3, 43), 0.4, "overlay")
    colour = g.mix(g.mix(g.mix(earth, brown, is_leaf), green, is_moss), bark, is_wood)
    near, wide = g.hollows(height, 5, 4), g.hollows(height, 20, 3)
    occlusion = g.levels(g.times(near, wide), 0, 1, 0.1, 1, name="occlusion")
    colour = g.mix(colour, g.levels(near, 0, 1, 0.4, 1), 0.8, "multiply")
    roughness = g.mix(g.grey(0.94), g.grey(0.78), is_leaf)
    finish(g, colour, height, roughness, occlusion, relief, metres)


def sand(g: Graph) -> None:
    """Dry sand close up: soft hollows, a hint of ripples, grains of more than one colour and a few chips of shell."""
    metres, relief = 2.6, 0.05
    soft = g.noise(3, 5, 1, gain=0.45, name="soft")
    crest = g.bend(g.add("wave", [], scale=16, degrees=90, profile="triangle"), g.flow(2, 4, 4, 0.42), 150, name="crest")
    crest = g.times(g.curve(crest, (0, 0), (0.5, 0.3), (0.85, 0.95), (1, 1)), g.levels(g.noise(4, 3, 6), 0.35, 0.65))
    grains = g.noise(256, 2, 8, gain=0.8, name="grains")
    clots = g.levels(g.noise(48, 5, 9, gain=0.7), 0.3, 0.7, name="clots")
    base = g.plus(g.plus(g.levels(soft, 0.25, 0.75, 0.05, 0.6), g.levels(crest, 0, 1, 0, 0.12)), g.plus(g.levels(clots, 0, 1, 0, 0.035), g.levels(grains, 0.2, 0.8, 0, 0.02)), name="base")
    chip = stone_stamp(g, 4, 6, 0.6, 0.5, 64)
    chips = solid(g, g.scatter(
        chip, g.levels(g.noise(6, 4, 11), 0.45, 0.75, 0.0, 0.3), cells=72, copies=3, size_x=0.7, size_y=0.45, size_random=0.7,
        depth=0.3, lean=0.3, seed=61, name="chips",
    ))
    is_chip = g.levels(g.pick("0.r 0.r 0.r one", chips), 0.05, 0.25)
    height = g.plus(base, g.levels(g.pick("0.r 0.r 0.r one", chips), 0, 1, 0, 0.09), name="height")
    colour = g.ramp(g.noise(5, 6, 12, gain=0.6), (0.25, "#8f7a5b"), (0.5, "#a18c6b"), (0.75, "#ae9a79"))
    colour = g.mix(colour, g.ramp(grains, (0.15, "#4a4038"), (0.35, "#77706a"), (0.5, "#828080"), (0.7, "#928c80"), (0.9, "#c8bfae")), 0.55, "overlay")
    # Loose dry sand on the crests is paler than what lies between.
    colour = g.mix(colour, g.levels(crest, 0, 1, 0.48, 0.55), 0.8, "overlay")
    colour = g.mix(colour, g.ramp(chips, (0, "#7a6c5a"), (0.4, "#b8ad98"), (0.7, "#8a7862"), (1, "#c6bfb0"), factor="blue"), is_chip)
    occlusion = g.levels(g.hollows(height, 9, 5), 0, 1, 0.45, 1, name="occlusion")
    colour = g.mix(colour, g.levels(occlusion, 0.45, 1, 0.75, 1), 0.7, "multiply")
    roughness = g.levels(clots, 0, 1, 0.9, 0.97)
    finish(g, colour, height, roughness, occlusion, relief, metres)


def ripples(g: Graph) -> None:
    """Wind ripples on a sandy flat: crests that wander, fork and fade, coarse pale grains on top of them."""
    metres, relief = 8.0, 0.13
    # Little sideways, so that the crests stay lines and do not curl.
    wander = g.flow(2, 4, 4, 0.42)
    steep = ((0, 0), (0.45, 0.25), (0.8, 0.95), (0.9, 1), (1, 0.9))
    one = g.bend(g.add("wave", [], scale=26, degrees=90, profile="triangle"), wander, 130)
    two = g.bend(g.add("wave", [], scale=23, degrees=90, profile="triangle"), g.flow(2, 4, 14, 0.42), 130)
    # Where one set of crests gives way to the other they run into forks.
    crest = g.curve(g.mix(one, two, g.levels(g.noise(4, 2, 5), 0.42, 0.58)), *steep, name="crest")
    strength = g.levels(g.noise(3, 4, 6), 0.3, 0.55, 0.25, 1, name="strength")
    crest = g.times(crest, strength)
    grains = g.noise(300, 2, 8, gain=0.8, name="grains")
    rough = g.levels(g.noise(60, 5, 9, gain=0.7), 0.3, 0.7, name="rough")
    base = g.plus(g.levels(g.noise(3, 5, 1, gain=0.5), 0.25, 0.75, 0.0, 0.5), g.levels(crest, 0, 1, 0, 0.36))
    height = g.plus(base, g.plus(g.levels(rough, 0, 1, 0, 0.04), g.levels(grains, 0.2, 0.8, 0, 0.012)), name="height")
    colour = g.ramp(crest, (0, "#94805f"), (0.4, "#9c8768"), (0.8, "#a59071"), (1, "#ab9778"))
    colour = g.mix(colour, g.ramp(g.noise(4, 6, 12, gain=0.6), (0.25, "#74706c"), (0.5, "#807f7e"), (0.75, "#8b8a86")), 0.9, "overlay")
    colour = g.mix(colour, g.levels(grains, 0.2, 0.8, 0.3, 0.7), 0.5, "overlay")
    colour = g.mix(colour, rough, 0.18, "overlay")
    # Dark heavy grains gather in the troughs, in streaks.
    streaks = g.levels(g.minus(g.noise(14, 6, 21, gain=0.65), g.levels(crest, 0, 1, 0, 0.3)), 0.42, 0.62, 0, 0.5)
    colour = g.mix(colour, g.ramp(grains, (0.2, "#5d4c3a"), (0.8, "#94795a")), streaks)
    occlusion = g.levels(g.hollows(height, 12, 5), 0, 1, 0.5, 1, name="occlusion")
    roughness = g.levels(rough, 0, 1, 0.88, 0.96)
    finish(g, colour, height, roughness, occlusion, relief, metres)


def beach(g: Graph) -> None:
    """The sand of a cold coast: trodden and lumpy, with drifts of gravel, broken shell and scraps of dry weed."""
    metres, relief = 9.0, 0.2
    swell = g.noise(4, 5, 1, gain=0.5, name="swell")
    lumps = g.levels(g.noise(22, 6, 2, gain=0.6), 0.28, 0.72, name="lumps")
    grains = g.noise(300, 2, 8, gain=0.8, name="grains")
    drift = g.levels(g.plus(g.noise(4, 6, 5, gain=0.62), g.levels(swell, 0.3, 0.7, 0.12, 0)), 0.48, 0.68, name="drift")
    base = g.plus(g.levels(swell, 0.25, 0.75, 0, 0.5), g.plus(g.levels(lumps, 0, 1, 0, 0.12), g.levels(grains, 0.2, 0.8, 0, 0.014)), name="base")
    a, b = stone_stamp(g, 1, 6, 0.6, 0.5, 64), stone_stamp(g, 2, 5, 0.3, 0.6, 64)
    fine = solid(g, g.scatter(b, g.levels(drift, 0, 1, 0.07, 0.62), cells=110, copies=4, size_x=1.0, size_y=0.6, size_random=0.6, depth=0.4, lean=0.3, seed=71, name="fine"))
    coarse = solid(g, g.scatter(a, g.levels(drift, 0.2, 1, 0.03, 0.26), cells=44, copies=4, size_x=0.9, size_y=0.6, size_random=0.7, depth=0.4, lean=0.25, seed=72, name="coarse"))
    pebbles = pile(g, lift(g, fine, 0, 0.45), coarse)
    grey = g.pick("0.r 0.r 0.r one", pebbles)
    is_stone = g.levels(grey, 0.02, 0.1)
    # A stone lies in the sand, not on it.
    height = g.plus(base, g.levels(grey, 0, 1, 0, 0.26), name="height")
    colour = g.ramp(g.noise(5, 7, 12, gain=0.62), (0.25, "#7d6c51"), (0.42, "#8b7859"), (0.58, "#968364"), (0.75, "#a18e6f"))
    colour = g.mix(colour, g.levels(grains, 0.2, 0.8, 0.25, 0.75), 0.6, "overlay")
    colour = g.mix(colour, lumps, 0.25, "overlay")
    own = g.ramp(
        pebbles, (0, "#8a8170"), (0.2, "#a3947b"), (0.4, "#75706a"), (0.55, "#b1a58e"), (0.7, "#80705f"), (0.85, "#6b6b69"), (1, "#bdb4a2"),
        factor="blue",
    )
    colour = g.mix(colour, g.mix(own, grains, 0.4, "overlay"), is_stone)
    # Weed the tide left: thin dark scraps, thickest where the gravel is.
    scrap = leaf_stamp(g, 3, ((0, 0.05), (0.3, 0.2), (0.7, 0.16), (1, 0.02)), 0.14, 0)
    weed = solid(g, g.scatter(scrap, g.levels(drift, 0, 1, 0.01, 0.2), cells=36, copies=4, size_x=0.5, size_y=1.1, size_random=0.6, depth=0.5, seed=73, name="weed"))
    is_weed = g.levels(g.pick("0.r 0.r 0.r one", weed), 0.02, 0.2, 0, 0.85)
    colour = g.mix(colour, g.ramp(weed, (0, "#3a3122"), (0.6, "#57472f"), (1, "#6b5b3a"), factor="blue"), is_weed)
    occlusion = g.levels(g.times(g.hollows(height, 4, 9), g.hollows(height, 16, 4)), 0, 1, 0.3, 1, name="occlusion")
    colour = g.mix(colour, g.levels(occlusion, 0.3, 1, 0.55, 1), 0.75, "multiply")
    roughness = g.mix(g.grey(0.95), g.grey(0.8), is_stone)
    finish(g, colour, height, roughness, occlusion, relief, metres)


def track(g: Graph) -> None:
    """The earth of a cart road: packed hard and pale where it is trodden, with grit pressed into it and crumbs in the dips."""
    metres, relief = 3.0, 0.045
    swell = g.noise(3, 5, 1, gain=0.5, name="swell")
    pits = g.levels(g.noise(14, 6, 2, gain=0.62), 0.3, 0.7, name="pits")
    grains = g.noise(260, 3, 8, gain=0.8, name="grains")
    # Trodden earth is level on top and broken below.
    packed = g.curve(pits, (0, 0), (0.35, 0.55), (0.6, 0.9), (1, 1))
    base = g.plus(g.levels(swell, 0.25, 0.75, 0, 0.3), g.plus(g.levels(packed, 0, 1, 0, 0.26), g.levels(grains, 0.2, 0.8, 0, 0.05)), name="base")
    loose = g.levels(packed, 0.9, 0.35, name="loose")
    a, b = stone_stamp(g, 1, 6, 0.6, 0.5, 64), stone_stamp(g, 2, 5, 0.35, 0.6, 64)
    grit = solid(g, g.scatter(b, g.levels(loose, 0, 1, 0.16, 0.8), cells=120, copies=3, size_x=0.9, size_y=0.65, size_random=0.7, depth=0.4, lean=0.3, seed=71, name="grit"))
    gravel_ = solid(g, g.scatter(a, g.levels(loose, 0, 1, 0.05, 0.22), cells=38, copies=3, size_x=0.85, size_y=0.65, size_random=0.7, depth=0.35, lean=0.2, seed=72, name="gravel"))
    stones_ = pile(g, lift(g, grit, 0, 0.4), gravel_)
    grey = g.pick("0.r 0.r 0.r one", stones_)
    is_stone = g.levels(grey, 0.03, 0.12)
    height = g.plus(base, g.levels(grey, 0, 1, 0, 0.3), name="height")
    colour = g.ramp(g.noise(4, 7, 12, gain=0.62), (0.25, "#5f4c38"), (0.42, "#6d5942"), (0.58, "#7b664c"), (0.75, "#8a7558"))
    # Damp and dark in the dips, bleached where wheels and feet go.
    colour = g.mix(colour, g.ramp(packed, (0, "#6b6156"), (1, "#98918a")), 0.55, "overlay")
    colour = g.mix(colour, g.levels(grains, 0.2, 0.8, 0.25, 0.75), 0.5, "overlay")
    own = g.ramp(
        stones_, (0, "#7d7263"), (0.2, "#94856e"), (0.4, "#6e6860"), (0.55, "#a2957f"), (0.7, "#776654"), (0.85, "#666462"), (1, "#a99f8d"),
        factor="blue",
    )
    colour = g.mix(colour, g.mix(own, grains, 0.4, "overlay"), g.levels(is_stone, 0, 1, 0, 0.8))
    straw = leaf_stamp(g, 3, ((0, 0.03), (0.4, 0.07), (0.8, 0.05), (1, 0.01)), 0.1, 0)
    bits = solid(g, g.scatter(straw, g.levels(loose, 0, 1, 0.04, 0.24), cells=26, copies=4, size_x=0.35, size_y=1.2, size_random=0.6, depth=0.5, seed=73, name="straw"))
    colour = g.mix(colour, g.ramp(bits, (0, "#6a5a3a"), (1, "#a08f62"), factor="blue"), g.levels(g.pick("0.r 0.r 0.r one", bits), 0.02, 0.2, 0, 0.8))
    occlusion = g.levels(g.times(g.hollows(height, 3, 7), g.hollows(height, 14, 3)), 0, 1, 0.35, 1, name="occlusion")
    colour = g.mix(colour, g.levels(occlusion, 0.35, 1, 0.6, 1), 0.7, "multiply")
    roughness = g.mix(g.grey(0.94), g.grey(0.82), is_stone)
    finish(g, colour, height, roughness, occlusion, relief, metres)


def slab_stamp(g: Graph, seed: int, corners: int, side: int = 160) -> str:
    """A block of broken rock for `scatter`: a level face with sides that fall off steeply, and some chipped corners."""
    shape = polygon(g, side, seed, corners, 0.7)
    chips = g.pick(
        "0.r 1.r zero one",
        g.noise(5, 4, seed + 300, width=side, height=side), g.noise(5, 4, seed + 371, width=side, height=side),
    )
    shape = g.bend(shape, chips, side * 0.045, seamless=None)
    grain = g.noise(4, 5, seed + 400, width=side, height=side, gain=0.6)
    face = g.curve(shape, (0, 1), (0.72, 0.95), (0.86, 0.82), (0.95, 0.5), (1, 0.0))
    return g.pick("0.r 1.r zero 2.r", g.mix(face, grain, 0.08), grain, g.levels(shape, 0.985, 0.975))


def cracks(g: Graph, scale: int, seed: int, width: float, bend: float) -> str:
    """0 in thin wandering cracks and 1 beside them, gone in places so that they do not close into cells."""
    edge = g.bend(g.cells(scale, "edge", seed), g.flow(6, 5, seed + 30, 0.6), bend)
    open_ = g.levels(g.noise(scale, 3, seed + 60), 0.42, 0.6)
    return g.blur(g.highest(g.levels(edge, 0, width), g.invert(open_)), 1.5)


def crag(g: Graph) -> None:
    """A mountain side from some way off: slabs of grey rock that joints cut, standing out of turf."""
    metres, relief = 30.0, 2.4
    a, b = slab_stamp(g, 1, 5), slab_stamp(g, 2, 6)
    broad = solid(g, g.scatter(a, cells=4, copies=5, size_x=1.0, size_y=1.7, size_random=0.5, degrees_random=18, depth=0.8, lean=0.34, seed=81, name="broad"))
    ribs = solid(g, g.scatter(b, cells=9, copies=7, size_x=0.9, size_y=1.7, size_random=0.6, degrees_random=22, depth=0.7, lean=0.35, seed=82, name="ribs"))
    rubble = solid(g, g.scatter(a, cells=30, copies=5, size_x=1.0, size_y=1.2, size_random=0.6, degrees_random=60, depth=0.7, lean=0.4, seed=83, name="rubble"))
    form = g.levels(g.noise(3, 4, 4, gain=0.5), 0.28, 0.72, name="form")
    # Three sizes of break, each on the one before it, and bent so that no edge is ruled.
    rock = g.plus(g.levels(form, 0, 1, 0, 0.16), g.plus(g.levels(broad, 0, 1, 0, 0.58), g.plus(g.levels(ribs, 0, 1, 0, 0.18), g.levels(rubble, 0, 1, 0, 0.03))))
    bent = g.flow(9, 5, 9, 0.6)
    rock = g.pick("0.r 0.r 0.r one", g.blur(g.bend(rock, bent, 18), 1.5), name="rock")
    weather = g.levels(g.noise(40, 6, 10, gain=0.7), 0.28, 0.72, name="weather")
    joints = g.times(cracks(g, 7, 20, 0.07, 60), g.levels(cracks(g, 19, 21, 0.09, 40), 0, 1, 0.5, 1), name="joints")
    rock = g.plus(g.minus(rock, g.levels(joints, 0, 1, 0.06, 0)), g.levels(weather, 0, 1, 0, 0.035))
    # Turf in what lies low or out of the wind.
    low = g.invert(g.blur(rock, 6))
    shelter = g.levels(g.minus(g.blur(rock, 30), rock), -0.08, 0.14)
    turf = g.levels(g.plus(g.plus(g.times(shelter, 0.5), g.times(low, 0.45)), g.times(g.noise(7, 6, 12, gain=0.65), 0.7)), 0.71, 0.79, name="turf")
    tufts = g.noise(90, 4, 13, gain=0.7)
    # Turf has soil under it, which fills the joints and rounds the steps below.
    soil = g.plus(g.blur(rock, 14), g.plus(g.levels(tufts, 0.2, 0.8, 0, 0.05), g.levels(g.noise(22, 4, 18, gain=0.6), 0.25, 0.75, 0, 0.07)))
    height = g.pick("0.r 0.r 0.r one", g.mix(rock, soil, turf), name="height")
    # Each block has a tone of its own, which is what still tells one from the next at a distance.
    own = g.ramp(g.pick("0.b 0.b 0.b one", g.bend(broad, bent, 18)), (0, "#5d5a58"), (0.3, "#8d877d"), (0.55, "#6d6966"), (0.8, "#a0988a"), (1, "#625f62"))
    step = g.ramp(g.pick("0.b 0.b 0.b one", g.bend(ribs, bent, 18)), (0, "#6f6d6b"), (0.5, "#8c8984"), (1, "#787573"))
    own = g.mix(own, step, 0.5, "overlay")
    face = g.mix(own, g.ramp(g.noise(6, 7, 14, gain=0.65), (0.25, "#625b59"), (0.5, "#807b76"), (0.75, "#a3998a")), 0.8, "overlay")
    face = g.mix(face, weather, 0.35, "overlay")
    # Streaks where water runs down, and grey green lichen.
    streak = g.levels(g.stretch(g.noise(4, 5, 15, gain=0.6), 6, 1), 0.46, 0.68, 0, 0.7)
    face = g.mix(face, g.add("solid", [], colour=[74, 70, 66, 255]), streak)
    lichen = g.levels(g.noise(26, 6, 16, gain=0.65), 0.54, 0.62, 0, 0.55)
    face = g.mix(face, g.ramp(tufts, (0.3, "#8b8c66"), (0.7, "#a9a87c")), lichen)
    green = g.ramp(g.mix(tufts, g.noise(8, 5, 17, gain=0.6), 0.6), (0.3, "#34391b"), (0.42, "#4c5226"), (0.52, "#5f5f2e"), (0.62, "#776a3c"), (0.72, "#6b5638"))
    colour = g.mix(face, green, turf)
    near, wide = g.hollows(height, 4, 7), g.hollows(height, 24, 5)
    occlusion = g.levels(g.times(near, wide), 0, 1, 0.12, 1, name="occlusion")
    colour = g.mix(colour, g.times(g.levels(near, 0, 1, 0.45, 1), g.levels(wide, 0, 1, 0.5, 1)), 0.9, "multiply")
    roughness = g.mix(g.levels(weather, 0, 1, 0.74, 0.9), g.grey(0.95), turf)
    finish(g, colour, height, roughness, occlusion, relief, metres)


def bedded(g: Graph, look: dict) -> None:
    """Pale limestone in beds: courses of blocks with dark joints between, pitted and streaked by rain."""
    metres, relief = look["metres"], look["relief"]
    a, b = slab_stamp(g, 3, 5), slab_stamp(g, 4, 6)
    broad = solid(g, g.scatter(a, cells=look["cells"], copies=8, size_x=1.9, size_y=0.75, size_random=0.5, degrees_random=9, depth=0.75, lean=0.22, seed=91, name="broad"))
    small = solid(g, g.scatter(b, cells=look["cells"] * 3, copies=6, size_x=1.7, size_y=0.8, size_random=0.6, degrees_random=16, depth=0.7, lean=0.3, seed=92, name="small"))
    # Beds of unlike hardness, some worn back and some left standing.
    course = g.stretch(g.noise(3, 5, 5, gain=0.55), 1, 5)
    course = g.levels(course, 0.3, 0.7, name="course")
    form = g.levels(g.noise(3, 4, 4, gain=0.5), 0.28, 0.72, name="form")
    rock = g.plus(g.plus(g.levels(form, 0, 1, 0, 0.1), g.levels(course, 0, 1, 0, 0.2)), g.plus(g.levels(broad, 0, 1, 0, 0.46), g.levels(small, 0, 1, 0, 0.18)))
    sway = g.flow(5, 6, 9, 0.6)
    # The edges of the blocks are cut to the pixel, which shows as steps on a slope this gentle.
    rock = g.pick("0.r 0.r 0.r one", g.blur(g.bend(rock, sway, 20), 2), name="rock")
    pits = g.levels(g.bend(g.cells(56, "f1", 23), g.flow(40, 3, 24), 9), 0.12, 0.42)
    pits = g.highest(pits, g.invert(g.levels(g.noise(7, 4, 25), 0.46, 0.6)), name="pits")
    weather = g.levels(g.noise(36, 6, 10, gain=0.7), 0.28, 0.72, name="weather")
    joints = cracks(g, look["cells"] * 2, 20, 0.05, 50)
    rock = g.minus(g.plus(rock, g.levels(weather, 0, 1, 0, 0.05)), g.plus(g.levels(pits, 0, 1, 0.045, 0), g.levels(joints, 0, 1, 0.06, 0)))
    height = g.pick("0.r 0.r 0.r one", rock, name="height")
    own = g.ramp(g.pick("0.b 0.b 0.b one", g.bend(broad, sway, 20)), *look["stones"])
    face = g.mix(own, g.ramp(g.noise(5, 7, 14, gain=0.65), (0.25, "#676360"), (0.5, "#807e7b"), (0.75, "#9a948b")), 0.85, "overlay")
    face = g.mix(face, g.levels(course, 0, 1, 0.42, 0.57), 0.6, "overlay")
    face = g.mix(face, weather, 0.3, "overlay")
    rust = g.levels(g.noise(9, 6, 18, gain=0.62), 0.54, 0.7, 0, 0.55)
    face = g.mix(face, g.ramp(weather, (0.2, "#84674a"), (0.8, "#a98d68")), rust)
    streak = g.levels(g.stretch(g.noise(4, 5, 15, gain=0.6), 7, 1), 0.52, 0.75, 0, look["streaks"])
    face = g.mix(face, g.add("solid", [], colour=[70, 66, 62, 255]), streak)
    near, wide = g.hollows(height, 4, 7), g.hollows(height, 22, 4)
    occlusion = g.levels(g.times(near, wide), 0, 1, 0.12, 1, name="occlusion")
    colour = g.mix(face, g.levels(near, 0, 1, 0.42, 1), 0.85, "multiply")
    roughness = g.levels(weather, 0, 1, 0.72, 0.9)
    finish(g, colour, height, roughness, occlusion, relief, metres)


def cliff(g: Graph) -> None:
    """A sea cliff of pale limestone, seen from its foot."""
    bedded(g, {
        "metres": 12.0, "relief": 1.0, "cells": 4, "streaks": 0.4,
        "stones": ((0, "#8f887c"), (0.25, "#a0988a"), (0.5, "#857f75"), (0.75, "#a89f8e"), (1, "#958d81")),
    })


def ledge(g: Graph) -> None:
    """The same stone where the sea washes it: greyer, worn round, full of pits and pools."""
    metres, relief = 5.0, 0.5
    a = stone_stamp(g, 8, 6, 0.4, 0.75, 160, 0.08)
    humps = solid(g, g.scatter(a, cells=4, copies=7, size_x=1.7, size_y=1.2, size_random=0.5, depth=0.7, lean=0.25, seed=95, name="humps"))
    form = g.levels(g.noise(3, 5, 4, gain=0.5), 0.28, 0.72, name="form")
    sway = g.flow(6, 5, 9, 0.55)
    rock = g.plus(g.levels(form, 0, 1, 0, 0.2), g.levels(g.blur(humps, 3), 0, 1, 0, 0.5))
    rock = g.pick("0.r 0.r 0.r one", g.bend(rock, sway, 40), name="rock")
    # Pits of two sizes that eat into each other, as salt leaves them.
    large = g.levels(g.bend(g.cells(13, "f1", 22), g.flow(16, 4, 26), 26), 0.15, 0.5)
    fine = g.levels(g.bend(g.cells(42, "f1", 23), g.flow(40, 3, 24), 12), 0.1, 0.5)
    where = g.levels(g.noise(4, 5, 25), 0.38, 0.6, name="where")
    pits = g.plus(g.levels(g.highest(large, g.invert(where)), 0, 1, 0.17, 0), g.levels(g.highest(fine, g.invert(where)), 0, 1, 0.07, 0), name="pits")
    weather = g.levels(g.noise(50, 6, 10, gain=0.7), 0.28, 0.72, name="weather")
    joints = cracks(g, 5, 20, 0.05, 60)
    rock = g.minus(g.plus(rock, g.levels(weather, 0, 1, 0, 0.05)), g.plus(pits, g.levels(joints, 0, 1, 0.1, 0)))
    height = g.pick("0.r 0.r 0.r one", rock, name="height")
    face = g.ramp(g.noise(6, 7, 14, gain=0.65), (0.25, "#6c675f"), (0.5, "#857f75"), (0.75, "#9d968a"))
    face = g.mix(face, g.levels(form, 0, 1, 0.4, 0.6), 0.7, "overlay")
    face = g.mix(face, weather, 0.4, "overlay")
    # Black weed film in the low places, pale crust on the high ones.
    film = g.levels(g.minus(g.noise(8, 6, 18, gain=0.62), g.levels(rock, 0.2, 0.8, 0, 0.3)), 0.25, 0.5, 0, 0.6)
    face = g.mix(face, g.ramp(weather, (0.2, "#3f3c33"), (0.8, "#5a5546")), film)
    crust = g.levels(g.times(g.noise(20, 6, 19, gain=0.68), g.levels(rock, 0.25, 0.75, 0.6, 1.1)), 0.52, 0.62, 0, 0.6)
    face = g.mix(face, g.ramp(weather, (0.2, "#a39c8d"), (0.8, "#bdb6a6")), crust)
    near, wide = g.hollows(height, 4, 7), g.hollows(height, 22, 4)
    occlusion = g.levels(g.times(near, wide), 0, 1, 0.12, 1, name="occlusion")
    colour = g.mix(face, g.levels(near, 0, 1, 0.42, 1), 0.85, "multiply")
    roughness = g.levels(weather, 0, 1, 0.68, 0.9)
    finish(g, colour, height, roughness, occlusion, relief, metres)


def regolith(g: Graph) -> None:
    """Dust of a body without air: beaten soft and full of small pits, one over the other, with crumbs and broken stones on it."""
    metres, relief = 4.2, 0.2
    side = 96
    rim = g.add("gradient", [], width=side, height=side, type="radial", start_x=0.5, start_y=0.5, end_x=0.98, end_y=0.5)
    worn = g.noise(4, 4, 300, width=side, height=side, gain=0.55)
    # A pit is a bowl with a lip: 0.5 is the ground it was struck into.
    bowl = g.curve(rim, (0, 0.06), (0.25, 0.12), (0.5, 0.42), (0.62, 0.66), (0.72, 0.62), (1, 0.5))
    pit = g.pick("0.r 1.r zero 2.r", bowl, worn, g.levels(rim, 1.0, 0.72))

    def pits(cells: int, copies: int, density: float, seed: int, name: str) -> str:
        """Pits of one size as a height around 0.5, softer in some places than in others."""
        laid = g.scatter(
            pit, g.grey(density), cells=cells, copies=copies, size_x=0.95, size_y=0.95, size_random=0.6, depth=0.02, lean=0.0,
            seed=seed, name=name,
        )
        old = g.levels(g.noise(cells + 2, 3, seed + 40), 0.3, 0.7, 0.35, 1)
        return g.mix(g.grey(0.5), g.pick("0.r 0.r 0.r one", g.mix(g.grey(0.5), laid, 1)), old)

    soft = g.levels(g.noise(3, 5, 1, gain=0.5), 0.25, 0.75, name="soft")
    clods = g.levels(g.noise(56, 6, 9, gain=0.72), 0.28, 0.72, name="clods")
    grains = g.noise(256, 2, 8, gain=0.8, name="grains")
    base = g.levels(soft, 0, 1, 0.1, 0.3)
    for laid, deep in ((pits(4, 1, 0.75, 31, "wide"), 0.34), (pits(9, 2, 0.6, 32, "middle"), 0.17), (pits(23, 2, 0.55, 33, "small"), 0.07)):
        base = g.plus(base, g.levels(laid, 0, 1, 0, deep))
    base = g.plus(base, g.plus(g.levels(clods, 0, 1, 0, 0.055), g.levels(grains, 0.2, 0.8, 0, 0.012)), name="base")
    a, b = stone_stamp(g, 1, 5, 0.15, 0.55), stone_stamp(g, 2, 6, 0.25, 0.5, 64)
    where = g.levels(g.noise(5, 4, 11), 0.42, 0.72, name="where")
    crumbs = solid(g, g.scatter(b, g.levels(where, 0, 1, 0.08, 0.7), cells=90, copies=3, size_x=0.8, size_y=0.6, size_random=0.8, depth=0.4, lean=0.3, seed=61, name="crumbs"))
    stones_ = solid(g, g.scatter(a, g.levels(where, 0, 1, 0.03, 0.4), cells=22, copies=2, size_x=0.75, size_y=0.55, size_random=0.8, depth=0.4, lean=0.25, seed=62, name="stones"))
    loose = pile(g, lift(g, crumbs, 0, 0.3), stones_)
    grey = g.pick("0.r 0.r 0.r one", loose)
    is_stone = g.levels(grey, 0.03, 0.1)
    height = g.plus(base, g.levels(grey, 0, 1, 0, 0.2), name="height")
    colour = g.ramp(g.noise(5, 6, 12, gain=0.6), (0.25, "#77746f"), (0.5, "#83807a"), (0.75, "#8e8b85"))
    colour = g.mix(colour, g.levels(clods, 0, 1, 0.4, 0.58), 0.6, "overlay")
    colour = g.mix(colour, g.levels(grains, 0.2, 0.8, 0.36, 0.64), 0.5, "overlay")
    own = g.ramp(loose, (0, "#6f6c68"), (0.3, "#98948d"), (0.55, "#7c7974"), (0.8, "#a5a19a"), (1, "#85827d"), factor="blue")
    colour = g.mix(colour, g.mix(own, g.pick("0.g 0.g 0.g one", loose), 0.35, "overlay"), g.levels(is_stone, 0, 1, 0, 0.85))
    occlusion = g.levels(g.times(g.hollows(height, 4, 6), g.hollows(height, 20, 3)), 0, 1, 0.4, 1, name="occlusion")
    colour = g.mix(colour, g.levels(occlusion, 0.4, 1, 0.75, 1), 0.6, "multiply")
    roughness = g.mix(g.grey(0.97), g.grey(0.9), is_stone)
    finish(g, colour, height, roughness, occlusion, relief, metres)


# Covers: laid over ground and rock by a `ProjectedDecal` with `TileSize` and `HeightMix`. ----------


def cover(g: Graph, colour: str, height: str, roughness: str, occlusion: str, rank: str, relief: float, metres: float) -> None:
    """The maps of a cover. What has the lowest `rank` goes first where it thins out, and nothing lies where it is zero."""
    g.output("colour", g.pick("0.r 0.g 0.b 1.r", colour, rank, name="cover"), "srgb")
    g.output("normal", g.add("normal", [height], strength=round(relief * g.side / metres, 2)), "linear")
    g.output("surface", g.surface("surface", roughness, occlusion, height), "linear")


def litter(g: Graph) -> None:
    """Fallen leaves of a broad-leaved wood, with nothing between them but the shade they cast. Each goes as a whole."""
    metres, relief = 1.5, 0.03
    broad, long_ = leaf_stamp(g, 1, BROAD, 0.05, 7, 128), leaf_stamp(g, 2, ((0, 0.03), (0.2, 0.42), (0.5, 0.56), (0.8, 0.3), (1, 0.0)), -0.12, 8, 128)
    # They hardly lean, or one would cut through the next, and lie at heights of their own.
    low = g.scatter(long_, cells=21, copies=4, size_x=0.72, size_y=1.1, size_random=0.4, depth=0.85, lean=0.08, seed=71, name="low")
    middle = g.scatter(broad, cells=17, copies=3, size_x=0.8, size_y=1.0, size_random=0.45, depth=0.85, lean=0.1, seed=72, name="middle")
    top = g.scatter(long_, cells=14, copies=2, size_x=0.78, size_y=1.15, size_random=0.4, depth=0.85, lean=0.1, seed=73, name="top")
    leaves = pile(g, lift(g, solid(g, low), 0, 0.5), lift(g, solid(g, middle), 0, 0.78))
    leaves = pile(g, leaves, lift(g, solid(g, top), 0, 1))
    # The same pile a little aside is the shade on what lies below, and goes with its leaf.
    aside = g.pick("0.r 1.r zero one", g.grey(0.62), g.grey(0.7))
    under = g.bend(leaves, aside, 26, name="under")

    def there(image: str) -> str:
        return g.levels(g.pick("0.r 0.r 0.r one", image), 0.02, 0.05)

    def number(image: str) -> str:
        # A little is left even to the lowest, or it would never lie.
        return g.levels(g.pick("0.b 0.b 0.b one", image), 0, 1, 0.12, 1)

    height = g.pick("0.r 0.r 0.r one", leaves, name="height")
    is_leaf = there(leaves)
    along = g.pick("0.g 0.g 0.g one", leaves)
    brown = g.ramp(
        leaves, (0, "#5a4430"), (0.12, "#94754c"), (0.24, "#4a3626"), (0.36, "#a98a5c"), (0.48, "#7a5232"), (0.58, "#8c8060"),
        (0.68, "#5e4630"), (0.78, "#9a6c3c"), (0.88, "#6e5a42"), (1, "#b09468"), factor="blue",
    )
    # Paler to the tip, spotted, with dark ribs, and dark where one lies under the next.
    brown = g.mix(brown, g.levels(along, 0, 1, 0.4, 0.6), 0.7, "overlay")
    brown = g.mix(brown, g.noise(70, 5, 42, gain=0.72), 0.55, "overlay")
    ribs, near = g.hollows(height, 2, 14), g.hollows(height, 7, 4)
    occlusion = g.levels(g.times(near, g.hollows(height, 16, 2)), 0, 1, 0.2, 1, name="occlusion")
    colour = g.mix(brown, g.levels(ribs, 0, 1, 0.45, 1), 0.8, "multiply")
    colour = g.mix(colour, g.levels(near, 0, 1, 0.3, 1), 0.9, "multiply")
    colour = g.mix(g.ramp(height, (0, "#1c140d"), (1, "#1c140d")), colour, is_leaf)
    rank = g.mix(g.times(there(under), number(under)), number(leaves), is_leaf, name="rank")
    roughness = g.levels(along, 0, 1, 0.74, 0.86)
    cover(g, colour, height, roughness, occlusion, rank, relief, metres)


def soil(g: Graph) -> None:
    """Crumbling brown earth of a wood with small stones, roots and needles. The hollows between its crumbs go first."""
    metres, relief = 2.3, 0.05
    a, b = stone_stamp(g, 1, 6, 0.6, 0.35, 96, 0.12), stone_stamp(g, 2, 5, 0.3, 0.5, 96)
    thread = leaf_stamp(g, 3, ((0, 0.06), (0.5, 0.08), (1, 0.03)), 0.16, 0, 96)
    lumps = g.levels(g.noise(7, 6, 1, gain=0.6), 0.25, 0.75, 0, 0.45, name="lumps")
    fine = g.noise(150, 3, 2, gain=0.75, name="fine")
    base = g.plus(lumps, g.levels(fine, 0.2, 0.8, 0, 0.07), name="base")
    crumbs = g.scatter(a, cells=70, copies=6, size_x=0.95, size_y=0.8, size_random=0.7, depth=0.6, lean=0.2, seed=81, name="crumbs")
    clods = g.scatter(a, g.levels(g.noise(6, 4, 5), 0.35, 0.7, 0.1, 0.8), cells=26, copies=3, size_x=0.9, size_y=0.75, size_random=0.7, depth=0.6, lean=0.2, seed=82, name="clods")
    grit = g.scatter(b, g.levels(g.noise(5, 4, 6), 0.45, 0.75, 0.0, 0.5), cells=40, copies=2, size_x=0.7, size_y=0.55, size_random=0.7, depth=0.4, lean=0.3, seed=83, name="grit")
    roots = g.scatter(thread, cells=9, copies=3, size_x=0.12, size_y=1.5, size_random=0.6, depth=0.4, lean=0.1, seed=84, name="roots")

    def one(image: str) -> str:
        return g.pick("0.r 0.r 0.r one", solid(g, image))

    earth = g.plus(base, g.plus(g.levels(one(crumbs), 0, 1, 0, 0.13), g.levels(one(clods), 0, 1, 0, 0.26)), name="earth")
    stone = g.plus(g.levels(lumps, 0, 0.45, 0, 0.45), g.levels(one(grit), 0, 1, 0, 0.36))
    is_stone = g.times(g.levels(one(grit), 0.05, 0.15), g.levels(g.minus(stone, earth), 0, 0.03), name="is_stone")
    is_root = g.levels(one(roots), 0.1, 0.4)
    height = g.plus(g.mix(earth, stone, is_stone), g.levels(is_root, 0, 1, 0, 0.09), name="height")
    colour = g.ramp(g.noise(9, 6, 12, gain=0.65), (0.25, "#362a1d"), (0.5, "#4f3d2c"), (0.75, "#6a553e"))
    colour = g.mix(colour, g.levels(fine, 0.2, 0.8, 0.3, 0.7), 0.5, "overlay")
    colour = g.mix(colour, g.ramp(solid(g, crumbs), (0, "#413325"), (0.4, "#725c43"), (0.7, "#55422f"), (1, "#8a7355"), factor="blue"), g.levels(one(crumbs), 0.1, 0.5, 0, 0.6))
    colour = g.mix(colour, g.ramp(solid(g, grit), (0, "#5b564e"), (0.4, "#7d766a"), (0.7, "#66594a"), (1, "#8d877c"), factor="blue"), is_stone)
    colour = g.mix(colour, g.ramp(solid(g, roots), (0, "#8a6e4e"), (0.5, "#b89872"), (1, "#6d543a"), factor="blue"), is_root)
    near = g.hollows(height, 5, 5)
    occlusion = g.levels(g.times(near, g.hollows(height, 20, 3)), 0, 1, 0.2, 1, name="occlusion")
    colour = g.mix(colour, g.levels(near, 0, 1, 0.45, 1), 0.7, "multiply")
    roughness = g.mix(g.grey(0.96), g.grey(0.82), is_stone)
    cover(g, colour, height, roughness, occlusion, g.levels(height, 0.1, 0.62, 0.06, 1, name="rank"), relief, metres)


GRAPHS = {
    "meadow": meadow, "woodland": woodland, "stones": stones, "pebbles": pebbles, "sand": sand, "ripples": ripples,
    "beach": beach, "crag": crag, "cliff": cliff, "ledge": ledge, "track": track, "regolith": regolith,
    "litter": litter, "soil": soil,
}


def main() -> None:
    for name in sys.argv[1:] or GRAPHS:
        graph = Graph()
        GRAPHS[name](graph)
        path = PACK / f"{name}.imagegraph"
        graph.write(path)
        print(f"{path.name}: {len(graph.nodes)} nodes, {path.stat().st_size} bytes")


if __name__ == "__main__":
    main()
