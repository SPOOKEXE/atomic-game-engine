"""Makes the pictures of IsleKit's materials as image graphs, and the `.mat` beside each.

    python3 builtin_demos/SurvivalIsles/source/surfaces.py            every graph
    python3 builtin_demos/SurvivalIsles/source/surfaces.py wood rust  some of them

Each function is one graph with three outputs: `colour`, `normal`, and `surface` with roughness, occlusion and height. The
alpha of `colour` is how long a coat of paint, zinc or lime holds at a place, 0 where it goes first: `Surface.luau` lays
the coat over the picture with the colour of the part. The grain of wood runs along V.
"""
import importlib.util
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
GROUND = HERE.parents[1] / "shared/source/ground"
sys.path.insert(0, str(GROUND))
from graph import Graph  # noqa: E402

_spec = importlib.util.spec_from_file_location("ground", GROUND / "make.py")
ground = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(ground)

PACK = HERE.parent / "assets/image"


def finish(g: Graph, colour: str, hold: str | None, height: str, roughness: str, occlusion: str, relief: float, metres: float) -> None:
    if hold:
        colour = g.pick("0.r 0.g 0.b 1.r", colour, hold, name="coated")
    g.output("colour", colour, "srgb")
    g.output("normal", g.add("normal", [height], strength=round(relief * g.side / metres, 2)), "linear")
    g.output("surface", g.surface("surface", roughness, occlusion, height), "linear")


def fibres(g: Graph, seed: int, across: tuple[int, int] = (11, 7), along: int = 3, octaves: int = 7) -> str:
    """Grain that runs along V. Two squeezed noises whose repeats never meet inside the picture. Few octaves make it long."""
    one = g.stretch(g.noise(along * 2, octaves, seed, gain=0.62), across[0], 1)
    two = g.stretch(g.noise(along * 2, octaves, seed + 50, gain=0.62), across[1], 1)
    return g.mix(one, two, 0.5)


def cracks(g: Graph, seed: int, across: int, width: float, open_: tuple[float, float], cells: int = 4, octaves: int = 4) -> str:
    """1 in thin splits along the grain, 0 elsewhere."""
    split = g.stretch(g.noise(cells, octaves, seed, gain=0.45), across, 1)
    line = g.curve(split, (0, 0), (0.5 - width, 0), (0.5, 1), (0.5 + width, 0), (1, 0))
    return g.times(line, g.levels(g.stretch(g.noise(5, 3, seed + 9), 3, 1), *open_))


def wood(g: Graph) -> None:
    """Boards that have stood in salt rain for forty years: silver, split along the grain, brown where they were kept dry."""
    metres, relief = 1.5, 0.006
    sway = g.flow(3, 3, 5)
    fine = g.levels(g.bend(fibres(g, 1, (19, 13), 1, 5), sway, 14), 0.25, 0.75, name="fine")
    hair = g.levels(g.bend(fibres(g, 21, (61, 47), 2, 4), sway, 14), 0.25, 0.75, name="hair")
    broad = g.levels(g.bend(g.stretch(g.noise(3, 4, 3, gain=0.5), 5, 1), sway, 14), 0.28, 0.72, name="broad")
    # Knots, a few to a board, dark with a ring round them.
    disc = g.add("gradient", [], width=128, height=128, type="radial", start_x=0.5, start_y=0.5, end_x=0.95, end_y=0.5)
    stamp = g.pick("0.r 0.r zero 1.r", g.curve(disc, (0, 0.5), (0.35, 0.25), (0.55, 1), (0.72, 0.35), (1, 0)), g.levels(disc, 1.0, 0.8))
    knots = g.mix(g.grey(0), g.scatter(stamp, cells=6, copies=1, size_x=0.13, size_y=0.2, size_random=0.6, degrees_random=6, depth=0.2, seed=7), 0.85)
    knot = g.pick("0.r 0.r 0.r one", g.bend(knots, sway, 14), name="knot")
    split = g.highest(g.bend(cracks(g, 31, 23, 0.020, (0.46, 0.62), 2, 3), sway, 14), g.bend(cracks(g, 41, 41, 0.035, (0.47, 0.60), 2, 3), sway, 14), name="split")
    height = g.minus(g.plus(g.levels(fine, 0, 1, 0.35, 0.72), g.levels(hair, 0, 1, 0, 0.22)), g.levels(split, 0, 1, 0, 0.5), name="height")
    height = g.minus(height, g.levels(knot, 0, 1, 0, 0.12))
    colour = g.ramp(fine, (0.0, "#4c453c"), (0.3, "#77706a"), (0.6, "#938d84"), (1.0, "#aaa59b"))
    colour = g.mix(colour, g.ramp(hair, (0.1, "#6e6860"), (0.5, "#7f7c78"), (0.9, "#99958e")), 0.7, "overlay")
    # Under the silver the wood is still brown.
    warm = g.ramp(fine, (0, "#4a3726"), (0.5, "#7d6448"), (1, "#9a8262"))
    colour = g.mix(colour, warm, g.levels(broad, 0.35, 1.0, 0.05, 0.6))
    colour = g.mix(colour, g.add("solid", [], colour=[62, 47, 35, 255]), g.levels(knot, 0.1, 1, 0, 0.75))
    stain = g.levels(g.stretch(g.noise(3, 5, 61, gain=0.55), 5, 1), 0.5, 0.8, 0, 0.4)
    colour = g.mix(colour, g.add("solid", [], colour=[58, 54, 48, 255]), stain)
    colour = g.mix(colour, g.add("solid", [], colour=[36, 30, 25, 255]), g.levels(split, 0.1, 0.9, 0, 0.85))
    occlusion = g.levels(g.times(g.hollows(height, 3, 3), g.levels(split, 0, 1, 1, 0.35)), 0, 1, 0.25, 1, name="occlusion")
    roughness = g.levels(fine, 0, 1, 0.92, 0.78)
    # Paint lets go along the splits, round the knots and in flakes that are longer than wide.
    flakes = g.stretch(g.bend(g.cells(9, "cell", 71), g.flow(12, 4, 73, 0.6), 24), 3, 1)
    patch = g.levels(g.noise(4, 6, 75, gain=0.62), 0.25, 0.75)
    hold = g.plus(g.plus(g.times(patch, 0.5), g.times(flakes, 0.26)), g.times(fine, 0.24))
    hold = g.minus(hold, g.plus(g.times(split, 0.45), g.times(knot, 0.2)), name="hold")
    finish(g, colour, hold, height, roughness, occlusion, relief, metres)


def shake(g: Graph) -> None:
    """Split cedar: deep grooves where the froe tore it, black at the bottom, grey on top."""
    metres, relief = 1.2, 0.011
    sway = g.flow(4, 3, 5)
    deep = g.levels(g.bend(fibres(g, 11, (9, 7), 2), sway, 12), 0.27, 0.73, name="deep")
    hair = g.levels(g.bend(fibres(g, 25, (23, 19), 4), sway, 12), 0.25, 0.75, name="hair")
    split = g.bend(cracks(g, 33, 13, 0.03, (0.42, 0.58)), sway, 12)
    height = g.minus(g.plus(g.levels(deep, 0, 1, 0.1, 0.85), g.levels(hair, 0, 1, 0, 0.15)), g.levels(split, 0, 1, 0, 0.4), name="height")
    colour = g.ramp(deep, (0, "#2f2a25"), (0.3, "#5b554d"), (0.65, "#7e786f"), (1, "#97928a"))
    colour = g.mix(colour, g.ramp(hair, (0.1, "#666058"), (0.9, "#959089")), 0.6, "overlay")
    colour = g.mix(colour, g.ramp(deep, (0, "#38281c"), (1, "#86694b")), g.levels(g.noise(5, 5, 45), 0.5, 0.75, 0, 0.6))
    lichen = g.levels(g.noise(16, 6, 51, gain=0.66), 0.6, 0.68, 0, 0.6)
    colour = g.mix(colour, g.ramp(hair, (0.2, "#8a8d74"), (0.8, "#acae96")), lichen)
    colour = g.mix(colour, g.add("solid", [], colour=[20, 17, 15, 255]), g.levels(split, 0.1, 0.7, 0, 0.9))
    occlusion = g.levels(g.hollows(height, 5, 3), 0, 1, 0.2, 1, name="occlusion")
    colour = g.mix(colour, occlusion, 0.55, "multiply")
    finish(g, colour, None, height, g.levels(deep, 0, 1, 0.95, 0.82), occlusion, relief, metres)


def bark(g: Graph) -> None:
    """Fir: long thick plates with dark furrows between them."""
    metres, relief = 1.2, 0.035
    sway = g.flow(6, 5, 5, 0.6)
    edge = g.stretch(g.cells(7, "edge", 3), 2, 1)
    small = g.stretch(g.cells(11, "edge", 9), 3, 1)
    plates = g.levels(g.bend(edge, sway, 70), 0.02, 0.24, name="plates")
    chips = g.levels(g.bend(small, sway, 50), 0.0, 0.2, name="chips")
    grain = g.levels(g.bend(fibres(g, 13, (7, 5), 6), sway, 20), 0.27, 0.73, name="grain")
    height = g.plus(g.times(g.plus(g.levels(plates, 0, 1, 0, 0.62), g.levels(chips, 0, 1, 0, 0.2)), g.levels(grain, 0, 1, 0.8, 1)), g.levels(grain, 0, 1, 0, 0.14), name="height")
    colour = g.ramp(height, (0, "#1d1713"), (0.3, "#3f332a"), (0.65, "#6a5b4f"), (1, "#8a7d70"))
    colour = g.mix(colour, grain, 0.4, "overlay")
    colour = g.mix(colour, g.ramp(grain, (0.2, "#6f7560"), (0.8, "#989d86")), g.levels(g.noise(9, 6, 31, gain=0.65), 0.56, 0.66, 0, 0.5))
    occlusion = g.levels(g.times(g.hollows(height, 6, 3), g.hollows(height, 22, 2.4)), 0, 1, 0.12, 1, name="occlusion")
    finish(g, colour, None, height, g.levels(grain, 0, 1, 0.95, 0.82), occlusion, relief, metres)


def endgrain(g: Graph) -> None:
    """Sixteen sawn ends, four by four, each with its rings, its splits from the heart and a dark rim."""
    metres, relief = 1.0, 0.006
    side = 256
    disc = g.add("gradient", [], width=side, height=side, type="radial", start_x=0.5, start_y=0.5, end_x=1.0, end_y=0.5)
    push = g.pick("0.r 1.r zero one", g.noise(3, 4, 1, width=side, height=side), g.noise(3, 4, 2, width=side, height=side))
    bent = g.bend(disc, push, 34, seamless=None)
    # One ring, pale in spring and dark at its end, repeated by the distance from the heart.
    ring = g.curve(g.add("gradient", [], width=side, height=side), (0, 0.95), (0.7, 0.62), (0.94, 0.1), (1, 0.95))
    rings = g.add("lookup", [ring, g.pick("0.r zero zero one", bent)], scale_x=13)
    turned = g.stretch(rings, 4, 4)
    # The rings of no two ends are alike.
    turned = g.pick("0.r 0.r 0.r one", g.bend(turned, g.flow(5, 4, 21, 0.55), 26), name="rings")
    whole = g.stretch(disc, 4, 4)
    grit = g.levels(g.noise(120, 4, 31, gain=0.7), 0.25, 0.75, name="grit")
    angle = g.stretch(g.add("wave", [], width=side, height=side, scale=1, profile="triangle"), 4, 4)
    line = g.bend(angle, g.flow(9, 4, 41, 0.6), 30)
    check = g.times(g.levels(line, 0.965, 0.995), g.levels(g.noise(6, 3, 43), 0.42, 0.5), name="check")
    height = g.minus(g.plus(g.levels(turned, 0, 1, 0.45, 0.75), g.levels(grit, 0, 1, 0, 0.2)), g.levels(check, 0, 1, 0, 0.55), name="height")
    colour = g.ramp(turned, (0, "#4e4033"), (0.5, "#83735f"), (1, "#a1937e"))
    colour = g.mix(colour, grit, 0.45, "overlay")
    colour = g.mix(colour, g.ramp(g.noise(4, 5, 47), (0.3, "#6d6a66"), (0.7, "#8e8468")), 0.6, "overlay")
    colour = g.mix(colour, g.add("solid", [], colour=[46, 37, 30, 255]), g.levels(whole, 0.66, 0.9, 0, 0.75))
    colour = g.mix(colour, g.add("solid", [], colour=[22, 17, 14, 255]), g.levels(check, 0, 0.7, 0, 0.95))
    occlusion = g.levels(g.times(g.hollows(height, 3, 3), g.levels(check, 0, 1, 1, 0.2)), 0, 1, 0.3, 1, name="occlusion")
    finish(g, colour, None, height, g.levels(grit, 0, 1, 0.85, 0.95), occlusion, relief, metres)


def planks(g: Graph) -> None:
    """Floor and lining boards seen in one picture: twelve of them, trodden brown, with nails, joints and gaps."""
    metres, relief, count = 2.4, 0.005, 12
    x = g.add("gradient", [])
    y = g.add("gradient", [], end_x=0, end_y=1)
    place = g.pick("0.r 1.r zero one", x, y, name="place")
    # One pixel for each length of board: three lengths along each of the twelve.
    each = g.cells(24, "cell", 3, width=count, height=3)
    own = g.add("lookup", [each, place], filter="nearest", name="own")
    shift = g.pick("zero 0.r zero one", own)
    grained = fibres(g, 5, (17, 13), 4)
    grain = g.levels(g.bend(grained, g.pick("0.g 0.r zero one", shift), 500), 0.25, 0.75, name="grain")
    hair = g.levels(fibres(g, 27, (31, 29), 6), 0.25, 0.75, name="hair")
    across = g.add("wave", [], scale=count, profile="triangle")
    gap = g.levels(across, 0.045, 0.0, name="gap")
    ends = g.add("lookup", [g.levels(g.add("wave", [], degrees=90, scale=3, profile="triangle"), 0.006, 0.002), place], name="ends")
    seam = g.highest(gap, ends, name="seam")
    worn = g.levels(g.noise(4, 5, 41), 0.3, 0.7, name="worn")
    height = g.minus(g.plus(g.plus(g.levels(grain, 0, 1, 0.45, 0.62), g.levels(hair, 0, 1, 0, 0.08)), g.levels(own, 0, 1, 0, 0.14)), g.levels(seam, 0, 1, 0, 0.45), name="height")
    colour = g.ramp(grain, (0, "#463524"), (0.4, "#6d563d"), (0.75, "#866d50"), (1, "#97805f"))
    colour = g.mix(colour, g.ramp(own, (0, "#5c5347"), (0.3, "#8a7f6e"), (0.6, "#6d6a68"), (1, "#a3937c")), 0.75, "overlay")
    colour = g.mix(colour, hair, 0.35, "overlay")
    colour = g.mix(colour, g.ramp(grain, (0, "#625b51"), (1, "#9a9388")), g.levels(worn, 0.4, 1, 0, 0.55))
    colour = g.mix(colour, g.add("solid", [], colour=[34, 28, 23, 255]), g.levels(g.noise(6, 6, 51, gain=0.65), 0.56, 0.75, 0, 0.45))
    colour = g.mix(colour, g.add("solid", [], colour=[14, 11, 9, 255]), g.levels(seam, 0, 0.8, 0, 0.95))
    occlusion = g.levels(g.times(g.hollows(height, 4, 3), g.levels(seam, 0, 1, 1, 0.15)), 0, 1, 0.2, 1, name="occlusion")
    finish(g, colour, None, height, g.levels(worn, 0, 1, 0.86, 0.66), occlusion, relief, metres)


def rust(g: Graph) -> None:
    """Iron in sea air: scale, pits and runs down V. Its coat is zinc or paint."""
    metres, relief = 2.0, 0.004
    cloud = g.levels(g.noise(5, 7, 1, gain=0.62), 0.27, 0.73, name="cloud")
    scale = g.levels(g.bend(g.noise(26, 6, 3, gain=0.65), g.flow(14, 4, 7), 14), 0.27, 0.73, name="scale")
    grit = g.levels(g.noise(150, 3, 5, gain=0.75), 0.25, 0.75, name="grit")
    pits = g.levels(g.bend(g.cells(48, "f1", 11), g.flow(40, 3, 13), 8), 0.10, 0.34)
    pits = g.highest(pits, g.invert(g.levels(g.noise(8, 4, 15), 0.46, 0.62)), name="pits")
    runs = g.levels(g.stretch(g.noise(4, 5, 17, gain=0.6), 9, 1), 0.3, 0.7, name="runs")
    height = g.minus(g.plus(g.plus(g.levels(scale, 0, 1, 0.3, 0.6), g.levels(grit, 0, 1, 0, 0.14)), g.levels(cloud, 0, 1, 0, 0.2)), g.levels(pits, 0, 1, 0.25, 0), name="height")
    colour = g.ramp(scale, (0, "#2c1c16"), (0.35, "#472c20"), (0.65, "#60402d"), (1, "#7c5a40"))
    colour = g.mix(colour, g.ramp(cloud, (0, "#5f5450"), (0.5, "#7f7a78"), (1, "#a08c74")), 0.85, "overlay")
    colour = g.mix(colour, grit, 0.4, "overlay")
    colour = g.mix(colour, g.add("solid", [], colour=[44, 25, 19, 255]), g.levels(runs, 0.55, 1, 0, 0.5))
    colour = g.mix(colour, g.add("solid", [], colour=[30, 18, 14, 255]), g.levels(pits, 1, 0, 0, 0.7))
    occlusion = g.levels(g.hollows(height, 4, 3), 0, 1, 0.35, 1, name="occlusion")
    hold = g.plus(g.plus(g.times(cloud, 0.45), g.times(runs, 0.25)), g.plus(g.times(scale, 0.2), g.times(grit, 0.10)))
    hold = g.times(hold, g.levels(pits, 0, 1, 0.55, 1), name="hold")
    finish(g, colour, hold, height, g.levels(scale, 0, 1, 0.95, 0.72), occlusion, relief, metres)


def stone(g: Graph) -> None:
    """The face of one stone after another: grey schist with quartz, rust and lichen."""
    metres, relief = 1.6, 0.022
    sway = g.flow(6, 5, 9, 0.6)
    broad = g.levels(g.noise(4, 6, 1, gain=0.55), 0.27, 0.73, name="broad")
    beds = g.levels(g.bend(g.stretch(g.noise(4, 6, 3, gain=0.6), 1, 5), sway, 60), 0.28, 0.72, name="beds")
    rough = g.levels(g.noise(44, 6, 5, gain=0.7), 0.27, 0.73, name="rough")
    chips = g.levels(g.bend(g.cells(17, "f2_f1", 7), sway, 40), 0.0, 0.35, name="chips")
    crack = ground.cracks(g, 9, 20, 0.035, 50)
    height = g.minus(g.plus(g.plus(g.levels(broad, 0, 1, 0.1, 0.42), g.levels(beds, 0, 1, 0, 0.22)), g.plus(g.levels(rough, 0, 1, 0, 0.14), g.levels(chips, 0, 1, 0, 0.12))), g.levels(crack, 0, 1, 0.18, 0), name="height")
    colour = g.ramp(beds, (0, "#5b5854"), (0.35, "#75716b"), (0.7, "#8b867e"), (1, "#a09a90"))
    colour = g.mix(colour, g.ramp(broad, (0, "#6b6462"), (0.5, "#807f7e"), (1, "#9a9181")), 0.8, "overlay")
    colour = g.mix(colour, rough, 0.45, "overlay")
    colour = g.mix(colour, g.ramp(rough, (0.2, "#6d5138"), (0.8, "#94744f")), g.levels(g.noise(7, 6, 31, gain=0.62), 0.58, 0.74, 0, 0.55))
    # Lichen: pale rosettes, and small orange ones as on every shore.
    crust = g.levels(g.noise(15, 6, 33, gain=0.62), 0.58, 0.64, 0, 0.75, name="crust")
    colour = g.mix(colour, g.ramp(rough, (0.2, "#97998a"), (0.8, "#bfc0b1")), crust)
    colour = g.mix(colour, g.ramp(rough, (0.2, "#8d6323"), (0.8, "#b98a35")), g.levels(g.noise(22, 5, 37, gain=0.6), 0.665, 0.70, 0, 0.8))
    occlusion = g.levels(g.times(g.hollows(height, 4, 4), g.hollows(height, 18, 2.5)), 0, 1, 0.25, 1, name="occlusion")
    colour = g.mix(colour, occlusion, 0.45, "multiply")
    finish(g, colour, None, height, g.levels(rough, 0, 1, 0.78, 0.94), occlusion, relief, metres)


def rubble(g: Graph) -> None:
    """Dry stone close up: small packing stones in the dark behind the large ones."""
    metres, relief = 2.4, 0.13
    a, c = ground.slab_stamp(g, 3, 5), ground.slab_stamp(g, 4, 6)
    broad = ground.solid(g, g.scatter(a, cells=9, copies=5, size_x=1.6, size_y=0.8, size_random=0.5, degrees_random=16, depth=0.7, lean=0.25, seed=91, name="broad"))
    small = ground.solid(g, g.scatter(c, cells=20, copies=5, size_x=1.5, size_y=0.9, size_random=0.6, degrees_random=26, depth=0.6, lean=0.3, seed=92, name="small"))
    all_ = ground.pile(g, ground.lift(g, small, 0, 0.62), broad)
    grain = g.levels(g.noise(60, 5, 5, gain=0.7), 0.27, 0.73, name="grain")
    height = g.pick("0.r 0.r 0.r one", g.plus(g.blur(g.bend(all_, g.flow(9, 4, 9), 12), 1.5), g.levels(grain, 0, 1, 0, 0.07)), name="height")
    colour = g.ramp(all_, (0, "#5d5a56"), (0.3, "#7b756c"), (0.5, "#69676a"), (0.75, "#8c8375"), (1, "#74706b"), factor="blue")
    colour = g.mix(colour, grain, 0.6, "overlay")
    colour = g.mix(g.add("solid", [], colour=[34, 30, 26, 255]), colour, g.levels(height, 0.08, 0.35, 0.1, 1))
    near, wide = g.hollows(height, 5, 5), g.hollows(height, 22, 3.5)
    occlusion = g.levels(g.times(near, wide), 0, 1, 0.08, 1, name="occlusion")
    colour = g.mix(colour, g.levels(near, 0, 1, 0.35, 1), 0.85, "multiply")
    finish(g, colour, None, height, g.levels(grain, 0, 1, 0.85, 0.96), occlusion, relief, metres)


def mortar(g: Graph) -> None:
    """Rough lime render with pebbles in it, cracked and damp. Its coat is whitewash."""
    metres, relief = 2.4, 0.03
    wave = g.levels(g.noise(6, 5, 1, gain=0.55), 0.27, 0.73, name="wave")
    lumps = g.levels(g.noise(30, 5, 3, gain=0.62), 0.27, 0.73, name="lumps")
    grit = g.levels(g.noise(170, 3, 5, gain=0.75), 0.25, 0.75, name="grit")
    pebble = ground.stone_stamp(g, 5, 7, 0.8, 0.4, 64)
    stones = ground.solid(g, g.scatter(pebble, cells=54, copies=4, size_x=0.8, size_y=0.65, size_random=0.6, depth=0.5, lean=0.2, seed=12, name="stones"))
    pebbles = g.pick("0.r 0.r 0.r one", stones)
    crack = ground.cracks(g, 5, 24, 0.022, 70)
    height = g.minus(g.plus(g.plus(g.levels(wave, 0, 1, 0.1, 0.5), g.levels(lumps, 0, 1, 0, 0.18)), g.plus(g.levels(grit, 0, 1, 0, 0.05), g.levels(pebbles, 0, 1, 0, 0.16))), g.levels(crack, 0, 1, 0.22, 0), name="height")
    colour = g.ramp(lumps, (0, "#7a7265"), (0.5, "#948b7b"), (1, "#aba290"))
    colour = g.mix(colour, g.ramp(stones, (0, "#77736d"), (0.4, "#8e8476"), (0.7, "#66625e"), (1, "#a39a8a"), factor="blue"), g.levels(pebbles, 0.35, 0.6, 0, 0.8))
    colour = g.mix(colour, grit, 0.45, "overlay")
    colour = g.mix(colour, g.ramp(wave, (0.1, "#6d6b69"), (0.9, "#8f8a82")), 0.6, "overlay")
    damp = g.levels(g.stretch(g.noise(4, 6, 31, gain=0.6), 3, 1), 0.5, 0.75, 0, 0.5)
    colour = g.mix(colour, g.ramp(grit, (0.2, "#4b4a3c"), (0.8, "#65634f")), damp)
    colour = g.mix(colour, g.add("solid", [], colour=[40, 36, 31, 255]), g.levels(crack, 1, 0, 0, 0.8))
    occlusion = g.levels(g.times(g.hollows(height, 4, 4), g.levels(crack, 0, 1, 0.4, 1)), 0, 1, 0.3, 1, name="occlusion")
    flakes = g.bend(g.cells(16, "cell", 71), g.flow(14, 4, 73, 0.6), 26)
    hold = g.plus(g.plus(g.times(g.levels(g.noise(4, 6, 75, gain=0.62), 0.25, 0.75), 0.55), g.times(flakes, 0.2)), g.times(lumps, 0.25))
    hold = g.times(hold, g.levels(crack, 0, 1, 0.3, 1), name="hold")
    finish(g, colour, hold, height, g.levels(grit, 0, 1, 0.86, 0.97), occlusion, relief, metres)


def rock(g: Graph) -> None:
    """Weathered basalt of the shore for boulders: worn faces, joints, pits, lichen. Moss comes from the shader."""
    metres, relief = 3.0, 0.09
    sway = g.flow(6, 5, 9, 0.6)
    a = ground.slab_stamp(g, 6, 5)
    broken = ground.solid(g, g.scatter(a, cells=6, copies=6, size_x=1.5, size_y=1.0, size_random=0.5, degrees_random=60, depth=0.7, lean=0.35, seed=95, name="broken"))
    form = g.levels(g.noise(3, 6, 4, gain=0.52), 0.27, 0.73, name="form")
    face = g.pick("0.r 0.r 0.r one", g.blur(g.bend(broken, sway, 34), 3), name="face")
    rough = g.levels(g.noise(34, 7, 10, gain=0.7), 0.27, 0.73, name="rough")
    pits = g.levels(g.bend(g.cells(44, "f1", 23), g.flow(40, 3, 24), 10), 0.10, 0.4)
    pits = g.highest(pits, g.invert(g.levels(g.noise(6, 4, 25), 0.44, 0.62)), name="pits")
    crack = ground.cracks(g, 6, 20, 0.03, 60)
    height = g.minus(g.plus(g.plus(g.levels(form, 0, 1, 0, 0.35), g.levels(face, 0, 1, 0, 0.3)), g.levels(rough, 0, 1, 0, 0.16)), g.plus(g.levels(pits, 0, 1, 0.07, 0), g.levels(crack, 0, 1, 0.13, 0)), name="height")
    colour = g.ramp(form, (0, "#565451"), (0.35, "#6c6963"), (0.7, "#827e76"), (1, "#948f85"))
    colour = g.mix(colour, g.ramp(g.pick("0.b 0.b 0.b one", g.bend(broken, sway, 34)), (0, "#6f6c69"), (0.5, "#8a8781"), (1, "#7a7571")), 0.5, "overlay")
    colour = g.mix(colour, rough, 0.5, "overlay")
    colour = g.mix(colour, g.ramp(rough, (0.2, "#5d4936"), (0.8, "#7f664a")), g.levels(g.noise(6, 6, 31, gain=0.62), 0.58, 0.76, 0, 0.45))
    crust = g.levels(g.noise(11, 7, 33, gain=0.62), 0.56, 0.61, 0, 0.7, name="crust")
    colour = g.mix(colour, g.ramp(rough, (0.2, "#8c8f80"), (0.8, "#b3b5a5")), crust)
    colour = g.mix(colour, g.ramp(rough, (0.2, "#7f5b22"), (0.8, "#a87e33")), g.levels(g.noise(17, 6, 37, gain=0.62), 0.675, 0.71, 0, 0.7))
    occlusion = g.levels(g.times(g.hollows(height, 4, 5), g.hollows(height, 24, 3)), 0, 1, 0.15, 1, name="occlusion")
    colour = g.mix(colour, occlusion, 0.5, "multiply")
    finish(g, colour, None, height, g.levels(rough, 0, 1, 0.76, 0.94), occlusion, relief, metres)


def diagonal(g: Graph, image: str, down: int = 1) -> str:
    """A picture of bands sheared so that it climbs. It still tiles."""
    slant = g.plus(g.times(g.add("gradient", []), 0.5), g.times(g.add("gradient", [], end_x=0, end_y=1), 0.5))
    return g.add("lookup", [image, g.pick("0.r 0.r zero one", slant)], scale_x=2 * down, scale_y=2 * down)


def rope(g: Graph) -> None:
    """Laid hemp: three strands that climb round, and their yarns the other way."""
    metres, relief = 0.5, 0.006
    strand = diagonal(g, g.add("wave", [], scale=9, profile="sine"), 1)
    yarn = diagonal(g, g.add("wave", [], scale=54, profile="sine"), 1)
    fuzz = g.levels(g.noise(90, 5, 5, gain=0.7), 0.27, 0.73, name="fuzz")
    height = g.plus(g.plus(g.times(strand, 0.7), g.times(yarn, 0.12)), g.times(fuzz, 0.16), name="height")
    colour = g.ramp(height, (0, "#3a2f20"), (0.4, "#7a6847"), (1, "#a8956c"))
    colour = g.mix(colour, fuzz, 0.45, "overlay")
    colour = g.mix(colour, g.ramp(g.noise(4, 5, 9), (0.3, "#6b6d66"), (0.7, "#90866f")), 0.7, "overlay")
    finish(g, colour, None, height, g.grey(0.95), g.levels(height, 0.1, 0.6, 0.25, 1), relief, metres)


def net(g: Graph) -> None:
    """Knotted twine with holes of 4 cm: alpha is the twine."""
    metres, relief = 1.0, 0.004
    push = g.flow(8, 4, 3, 0.55)
    one = g.bend(diagonal(g, g.add("wave", [], scale=9, profile="triangle"), 1), push, 24)
    two = g.add("flip", [one], horizontal=True, vertical=False)
    line = g.highest(g.levels(one, 0.80, 0.95), g.levels(two, 0.80, 0.95))
    knot = g.times(g.levels(one, 0.55, 0.9), g.levels(two, 0.55, 0.9))
    twine = g.highest(line, g.levels(knot, 0.45, 0.6), name="twine")
    fuzz = g.levels(g.noise(110, 4, 5, gain=0.7), 0.27, 0.73, name="fuzz")
    height = g.plus(g.times(twine, 0.7), g.times(fuzz, 0.25), name="height")
    colour = g.ramp(fuzz, (0, "#8f8f8c"), (1, "#d8d6cc"))
    finish(g, colour, g.levels(twine, 0.25, 0.75), height, g.grey(0.9), g.levels(height, 0.1, 0.6, 0.4, 1), relief, metres)


def cloth(g: Graph) -> None:
    """Heavy canvas that has been out in the wet: a plain weave with creases and tide marks. The part gives the colour."""
    metres, relief = 1.0, 0.003
    warp, weft = g.add("wave", [], scale=170, profile="sine"), g.add("wave", [], scale=170, degrees=90, profile="sine")
    weave = g.times(g.levels(g.highest(warp, weft), 0.3, 1), 1.0, name="weave")
    fold = g.levels(g.bend(g.noise(5, 6, 1, gain=0.55), g.flow(4, 4, 2), 60), 0.27, 0.73, name="fold")
    crease = g.curve(g.noise(4, 5, 5, gain=0.5), (0, 0), (0.47, 0), (0.5, 1), (0.53, 0), (1, 0))
    height = g.plus(g.plus(g.times(fold, 0.6), g.times(weave, 0.14)), g.times(crease, 0.16), name="height")
    colour = g.ramp(fold, (0, "#b9b6ab"), (1, "#dddacf"))
    colour = g.mix(colour, weave, 0.25, "overlay")
    stain = g.levels(g.noise(4, 7, 11, gain=0.6), 0.5, 0.56, 0, 0.35)
    colour = g.mix(colour, g.add("solid", [], colour=[120, 108, 84, 255]), stain)
    colour = g.mix(colour, g.add("solid", [], colour=[70, 66, 50, 255]), g.levels(g.noise(30, 5, 13, gain=0.7), 0.6, 0.75, 0, 0.6))
    finish(g, colour, None, height, g.grey(0.93), g.levels(g.hollows(height, 6, 3), 0, 1, 0.5, 1), relief, metres)


def hay(g: Graph) -> None:
    """Dry stalks that lie every way but mostly down."""
    metres, relief = 1.2, 0.03
    stalk = ground.leaf_stamp(g, 1, ((0, 0.10), (0.5, 0.12), (1, 0.05)), 0.05, 0)
    blade = ground.leaf_stamp(g, 2, ((0, 0.06), (0.4, 0.22), (1, 0.0)), -0.10, 0)
    low = ground.solid(g, g.scatter(stalk, cells=17, copies=16, size_x=0.42, size_y=2.0, size_random=0.4, degrees_random=60, depth=0.7, seed=31, name="low"))
    high = ground.solid(g, g.scatter(blade, cells=13, copies=12, size_x=0.34, size_y=2.0, size_random=0.4, degrees_random=45, depth=0.5, seed=33, name="high"))
    all_ = ground.pile(g, ground.lift(g, low, 0, 0.75), high)
    height = g.pick("0.r 0.r 0.r one", all_, name="height")
    colour = g.ramp(all_, (0, "#77643a"), (0.3, "#94804f"), (0.6, "#a8956a"), (0.85, "#817253"), (1, "#b8a77c"), factor="blue")
    colour = g.mix(colour, g.ramp(g.noise(4, 5, 9), (0.3, "#6d6a60"), (0.7, "#8f8570")), 0.7, "overlay")
    near, wide = g.hollows(height, 3, 3.4), g.hollows(height, 12, 2.6)
    occlusion = g.levels(g.times(near, wide), 0, 1, 0.12, 1, name="occlusion")
    colour = g.mix(colour, g.levels(near, 0, 1, 0.3, 1), 0.85, "multiply")
    finish(g, colour, None, height, g.grey(0.9), occlusion, relief, metres)


GRAPHS = {
    "wood": wood, "shake": shake, "bark": bark, "endgrain": endgrain, "planks": planks, "rust": rust, "stone": stone, "rubble": rubble,
    "mortar": mortar, "rock": rock, "rope": rope, "net": net, "cloth": cloth, "hay": hay,
}


def main() -> None:
    PACK.mkdir(parents=True, exist_ok=True)
    for name in sys.argv[1:] or GRAPHS:
        graph = Graph()
        GRAPHS[name](graph)
        path = PACK / f"{name}.imagegraph"
        graph.write(path)
        first = GRAPHS[name].__doc__.split(":")[0].split(".")[0]
        (PACK / f"{name}.mat").write_text(
            f"# {first}.\ncolour = {name}.imagegraph#colour\nnormal = {name}.imagegraph#normal\npacked_pbr = {name}.imagegraph#surface\n"
            "packed_roughness = r\npacked_occlusion = g\npacked_height = b\npacked_metalness = none\n"
        )
        print(f"{path.name}: {len(graph.nodes)} nodes, {path.stat().st_size} bytes")


if __name__ == "__main__":
    main()
