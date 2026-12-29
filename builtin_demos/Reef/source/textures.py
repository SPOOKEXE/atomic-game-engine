"""Writes the image graphs of the Reef demo, which the Image Composer opens and the build bakes.

    python3 builtin_demos/Reef/source/textures.py            every graph
    python3 builtin_demos/Reef/source/textures.py brain      one of them

Every graph has one output, `relief`: red and green are the normal, blue is the height, and alpha
says something of its own for each. The shaders give colour, so one picture serves corals of every
colour. All of them tile but the fan and the shell.
"""

import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[1] / "shared/source/ground"))
from graph import Graph  # noqa: E402

PACK = HERE.parent / "assets/image"


def finish(g: Graph, height: str, extra: str, strength: float, **normal) -> None:
    """Packs a height, its normal and one more value into `relief`."""
    slope = g.add("normal", [height], strength=strength, **normal)
    g.output("relief", g.pick("0.r 0.g 1.r 2.r", slope, height, extra, name="relief"), "linear")


def brain(g: Graph) -> None:
    """Ridges that wind like a maze, with a groove along their tops. Alpha is the floor between them."""
    maze = g.ridges(6, 3, 180, turn_scale=4, seed=3, name="maze")
    # Where two directions meet the ridges break along a hair. A blur closes it and leaves the ridges.
    maze = g.levels(g.blur(maze, 7), 0.12, 0.88)
    # A wall with a flat top, and the thin line where two colonies of polyps meet along it.
    wall = g.curve(maze, (0, 0), (0.22, 0.12), (0.5, 0.72), (0.72, 0.97), (0.88, 1), (1, 0.86))
    comb = g.ridges(48, 2, 180, turn_scale=30, seed=8, name="comb")
    height = g.mix(wall, comb, 0.12, "overlay")
    height = g.mix(height, g.noise(60, 3, 5), 0.1, "overlay")
    finish(g, g.blur(height, 1.2), g.levels(maze, 0.42, 0.08), 9, )


def polyps(g: Graph) -> None:
    """Small cups packed side by side, each with its mouth. Alpha is the mouth and the tentacles in it."""
    near = g.cells(13, "f1", 4, randomness=0.72)
    edge = g.cells(13, "edge", 4, randomness=0.72)
    cup = g.curve(near, (0, 0.08), (0.12, 0.16), (0.24, 0.86), (0.34, 1), (0.52, 0.62), (0.75, 0.2), (1, 0.1))
    cup = g.times(cup, g.levels(edge, 0.0, 0.12, 0.35, 1))
    grain = g.noise(70, 3, 6)
    height = g.blur(g.mix(cup, grain, 0.2, "overlay"), 1.2)
    finish(g, height, g.levels(near, 0.27, 0.1), 10)


def rock(g: Graph) -> None:
    """Old reef limestone: lumps, pits that worms and sponges bored, and crusts. Alpha is where a crust grows."""
    lumps = g.bend(g.noise(4, 7, 11, gain=0.55), g.flow(3, 3, 12), 60)
    knobs = g.levels(g.cells(9, "f1", 13), 0.75, 0.05)
    base = g.mix(lumps, g.bend(knobs, g.flow(8, 3, 14), 40), 0.45)
    pits = g.levels(g.bend(g.cells(22, "f1", 15), g.flow(12, 2, 16), 18), 0.12, 0.34)
    few = g.levels(g.noise(5, 3, 17), 0.42, 0.56)
    base = g.times(base, g.mix(g.grey(1), g.levels(pits, 0, 1, 0.25, 1), few))
    crust = g.levels(g.bend(g.noise(5, 5, 18), g.flow(9, 3, 19), 50), 0.5, 0.56, name="crust")
    # A crust lies on the stone as a thin plate with a rim of its own.
    height = g.plus(g.times(base, 0.86), g.times(crust, 0.09))
    height = g.mix(height, g.noise(90, 4, 20, gain=0.65), 0.22, "overlay")
    finish(g, height, crust, 26)


def sand(g: Graph) -> None:
    """Ripples the swell has laid, that fork as real ones do. Alpha is grains and broken shell."""
    ripple = g.ridges(4, 2.4, 30, degrees=90, turn_scale=2, seed=5, name="ripple")
    ripple = g.levels(g.blur(ripple, 22), 0.08, 0.92)
    # The crest is narrow and the trough wide.
    ripple = g.curve(ripple, (0, 0.05), (0.35, 0.2), (0.7, 0.62), (0.9, 0.95), (1, 1))
    # Ripples fade where fish have dug.
    calm = g.levels(g.noise(3, 3, 21), 0.35, 0.6, 0.35, 1)
    ripple = g.times(ripple, calm)
    grain = g.noise(260, 2, 22, gain=0.8)
    height = g.plus(g.plus(g.times(ripple, 0.72), g.times(g.noise(9, 5, 23), 0.2)), g.times(grain, 0.06))
    chips = g.levels(g.cells(70, "f1", 24), 0.16, 0.1)
    kept = g.levels(g.cells(70, "cell", 24), 0.72, 0.76)
    shell = g.times(chips, kept)
    height = g.plus(height, g.times(shell, 0.05))
    finish(g, height, g.highest(g.levels(grain, 0.3, 0.7, 0, 0.5), shell), 22)


def fan(g: Graph) -> None:
    """A sea fan: ribs that fork as they leave the foot, with a net between them. Alpha is the shape."""
    foot = {"centre_x": 0.5, "centre_y": 0.985}
    round_ = g.add("polar", [], degrees=90, radius=1.0, **foot, name="round")
    round_ = g.bend(round_, g.flow(5, 3, 31), 60, seamless=None)
    far = g.pick("0.g 0.g 0.g one", round_, name="far")

    def ribs(turns: int, width: float, start: float, seed: int) -> str:
        """So many ribs to a turn, all as wide at the rim as at the foot, that begin at `start`."""
        ridge = g.ridges(turns / 4, 4, 14, round_, turn_scale=9, bandwidth=0.7, seed=seed, profile="triangle")
        # A share of a turn is longer further out, so the ridge is cut nearer to its top there.
        points = [(at, max(0.0, 1 - width * turns / 3.14 / at)) for at in (0.04, 0.08, 0.13, 0.2, 0.3, 0.45, 0.7, 1.0)]
        cut = g.curve(far, *[(at, round(value, 4)) for at, value in points])
        rib = g.levels(g.minus(ridge, cut), 0, 0.02)
        return g.times(rib, g.levels(far, start, start + 0.02)) if start else rib

    main_ = ribs(20, 0.0075, 0, 33)
    second = ribs(44, 0.0045, 0.2, 34)
    third = ribs(92, 0.003, 0.42, 38)
    net = g.levels(g.bend(g.cells(64, "edge", 35), g.flow(20, 2, 36), 10), 0.12, 0.05, name="net")
    whole = g.highest(main_, g.times(second, 0.85))
    whole = g.highest(whole, g.times(third, 0.72))
    whole = g.highest(whole, g.times(net, 0.55))
    # The outline is round, with lobes, and only the stem goes down to the foot.
    middle = g.add("polar", [], centre_x=0.5, centre_y=0.5, radius=0.5)
    middle = g.pick("0.g 0.g 0.g one", middle)
    outline = g.levels(g.plus(middle, g.levels(g.noise(5, 4, 37), 0.25, 0.75, 0, 0.3)), 1.0, 0.985)
    whole = g.times(whole, outline)
    post = g.levels(g.minus(g.add("wave", [], scale=1, profile="triangle", phase=0), g.grey(0.96)), 0, 0.008)
    stem = g.times(post, g.levels(far, 0.2, 0.12))
    whole = g.highest(whole, stem, name="whole")
    finish(g, g.blur(whole, 1.5, seamless=None), g.levels(whole, 0.2, 0.4), 8, seamless=None)


def shell(g: Graph) -> None:
    """The back of a turtle: horn plates with the rings they grew by. Alpha is the seam between two plates."""
    place = {"randomness": 0.55, "seed": 44}
    seam = g.levels(g.cells(5, "edge", **place), 0.09, 0.03, name="seam")
    near, own = g.cells(5, "f1", **place), g.cells(5, "cell", **place)
    # Rings follow one another as the distance grows, and lie elsewhere on every plate.
    rings = g.ridges(4, 4, 0, g.pick("0.r 1.r zero one", near, own), seamless=None, name="rings")
    height = g.times(g.levels(near, 0, 0.9, 1, 0.5), g.levels(seam, 0, 1, 1, 0.35))
    height = g.mix(height, rings, 0.22, "overlay")
    height = g.mix(height, g.noise(24, 4, 46), 0.25, "overlay")
    finish(g, g.blur(height, 1.5), seam, 8)


def stripes(g: Graph) -> None:
    """The lines of a fish that lie along it and fork. Alpha is spots, for the ones that have those."""
    lines = g.ridges(4, 3, 26, degrees=90, turn_scale=3, seed=51, name="lines")
    spots = g.levels(g.cells(12, "f1", 52, randomness=0.7), 0.42, 0.3)
    finish(g, lines, spots, 4)


SIDES = {"sand": 1024, "rock": 1024, "fan": 1024}


def main() -> None:
    PACK.mkdir(parents=True, exist_ok=True)
    every = (brain, polyps, rock, sand, fan, shell, stripes)
    for make in every:
        if len(sys.argv) > 1 and make.__name__ not in sys.argv[1:]:
            continue
        g = Graph(SIDES.get(make.__name__, 512))
        make(g)
        g.write(PACK / f"{make.__name__}.imagegraph")


main()
