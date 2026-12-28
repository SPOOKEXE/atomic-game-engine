"""What hangs from the roof: crystal clusters, dense fields for the vault, and icicles. The pivot is at the top.

blender.sh crystal_hanging.py [name ...] [--preview]

`roof-cluster-*` and `roof-field-*` wear the look `Hanging`, one mesh each. It reads the UV: U is how far a point is from the edge of its facet,
in metres; V is eight shades of the facet, 0 dark to 7 light, plus how far from the root the point lies, 0 to 1.
"""
import math
import os
import sys

from mathutils import Matrix, Vector

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import crystal_lib
from crystal_lib import aim, crystal, hewn, rock, run, standing

ROOF = (Vector((0, 0, 1)), 0.0)
# The side of a cluster that is painted a little lighter.
LIT = Vector((0.62, -0.62, -0.48))


def fall(angle, tilt):
    return Vector((math.cos(angle) * math.sin(tilt), math.sin(angle) * math.sin(tilt), -math.cos(tilt)))


def crust(rng, build, spots, thick):
    """Flat lumps of ice that hide where the crystals meet the roof. `spots` are (x, y, radius)."""
    for x, y, wide in spots:
        lump = rock(rng, (wide, wide * rng.uniform(0.65, 0.95), thick * rng.uniform(0.7, 1.3)), 13).chamfer(thick * 0.08)
        lump = lump.moved(Matrix.Translation((x, y, 0)) @ Matrix.Rotation(rng.uniform(0, math.tau), 4, "Z"))
        lump.clip(*ROOF, "cut")
        build.solid(lump, hewn(rng, 0.6))


def ceiling(rng, build, length, seconds, crowd, hearts):
    """One long crystal, a few shorter neighbours and a crowd that shortens towards the edge, all hanging nearly straight.

    The roof is eight metres up and more, so only the long crystals wear bevels.
    """
    build.least_edge = 0.018
    thick = 0.15 + 0.052 * length
    foot = thick * 2.6 + 0.12 * length
    standing(rng, build, (0, 0, 0), fall(rng.uniform(0, math.tau), 0.03), length, thick, "Ice", "Frost", ROOF, 0.08,
             sharp=0.22, taper=0.045, chips=4, twin=1.0)
    start = rng.uniform(0, math.tau)
    for k in range(seconds):
        angle = start + (k + rng.uniform(-0.25, 0.25)) * math.tau / seconds
        out = foot * rng.uniform(0.32, 0.5)
        clear = k % 3 == 1
        standing(rng, build, (math.cos(angle) * out, math.sin(angle) * out, 0), fall(angle, rng.uniform(0.04, 0.17)),
                 length * rng.uniform(0.42, 0.8), thick * rng.uniform(0.55, 0.82), "IceClear" if clear else "Ice", "Frost", ROOF, 0.08,
                 plates=4 if clear else 0, sharp=0.24, taper=0.045, chips=3, twin=0.0 if clear else 0.7)
    for k in range(crowd):
        # Golden angle and square root fill the foot evenly; the length falls towards the edge.
        t = (k + 0.5) / crowd
        angle, out = start + k * 2.39996 + rng.uniform(-0.2, 0.2), foot * (0.2 + 0.85 * math.sqrt(t))
        large = 1 - t
        near = large > 0.45
        name = "IceClear" if k % 6 == 2 else "Frost" if k % 9 == 4 and not near else "Ice"
        standing(rng, build, (math.cos(angle) * out, math.sin(angle) * out, 0), fall(angle + rng.uniform(-0.5, 0.5), 0.04 + 0.3 * t * rng.uniform(0.6, 1.4)),
                 length * (0.07 + 0.38 * large ** 1.4) * rng.uniform(0.7, 1.25), thick * (0.17 + 0.42 * large) * rng.uniform(0.8, 1.15),
                 name, None, ROOF, 0, chips=1 if near else 0, sharp=0.28)
    for k in range(hearts):
        angle = start + 0.6 + k * math.tau / hearts
        standing(rng, build, (math.cos(angle) * foot * 0.42, math.sin(angle) * foot * 0.42, 0), fall(angle, rng.uniform(0.02, 0.25)),
                 length * rng.uniform(0.2, 0.36), thick * rng.uniform(0.2, 0.3), "Rune", None, ROOF, 0, sharp=0.25, chips=1)
    spots = [(math.cos(start + k * 0.628) * foot * 0.72, math.sin(start + k * 0.628) * foot * 0.72, foot * rng.uniform(0.32, 0.5)) for k in range(10)] + [(0, 0, foot * 0.8)]
    crust(rng, build, spots, 0.05 + 0.03 * length)


def hang(rng, build, solid, reach, root=Vector()):
    """Adds a solid in the look `Hanging`, whose light stands at `root` and is gone `reach` metres from there. Its sides are light and dark by turns, so its form reads from everywhere below."""
    for k, (points, tag) in enumerate(solid.faces):
        if tag in ("base", "cut"):
            continue
        normal = crystal_lib._normal(points)
        light = 0.5 + 0.28 * normal.dot(LIT) + (0.3 if k % 2 else -0.3) + rng.uniform(-0.08, 0.08)
        shade = round(7 * min(max(light, 0), 1))
        middle = sum(points, Vector()) / len(points)

        def across(p, inset):
            # The export turns V over, so the engine reads the sum itself.
            return (inset, 1 - shade - min(max((p - root).length / reach, 0.01), 0.99))
        sides = [(points[i - 1], p) for i, p in enumerate(points) if (p - points[i - 1]).length > 1e-4]
        inset = min((middle - p).cross((p - q).normalized()).length for q, p in sides)
        for q, p in sides:
            build.face("Hanging", [q, p, middle], [across(q, 0), across(p, 0), across(middle, inset)])


def prism(rng, at, way, length, radius):
    """A straight six-sided crystal with one pointed end, cut off at the roof."""
    solid = crystal(rng, length, radius, sharp=0.44, taper=0.012, chips=0, sink=radius, shear=0.2)
    solid = solid.moved(aim(way, rng.uniform(0, math.tau), at))
    solid.clip(*ROOF, "cut")
    return solid


def cluster(rng, build, length, thick, others):
    """One long crystal hangs from a hewn root, and shorter ones spread from it like a druse, uneven in direction and length.

    None is level: level ones make a cross or a propeller of it when one stands below.

    `others` are (compass angle in degrees, tilt from straight down in degrees, length and thickness as shares of the long one).
    """
    hang(rng, build, prism(rng, (0, 0, 0), fall(rng.uniform(0, math.tau), 0.13), length, thick), length)
    for turn, tilt, share, wide in others:
        # The more level one is, the lower it starts, so it does not run into the slope of the vault.
        low = 0.02 * length + 0.07 * length * math.sin(math.radians(tilt)) ** 2
        hang(rng, build, prism(rng, (0, 0, -low), fall(math.radians(turn), math.radians(tilt)), length * share, thick * wide), length)
    start = rng.uniform(0, math.tau)
    for k in range(5):
        # One lump holds all the feet, and small ones break its rim.
        angle, out, size = start + k * math.tau / 4, thick * (1.25 if k else 0), thick * (0.8 if k else 1.75)
        lump = rock(rng, (size, size * rng.uniform(0.75, 0.95), 0.03 * length + thick * (0.3 if k else 0.6)), 11)
        lump = lump.moved(Matrix.Translation((math.cos(angle) * out, math.sin(angle) * out, 0)) @ Matrix.Rotation(angle, 4, "Z"))
        lump.clip(*ROOF, "cut")
        hang(rng, build, lump, length)


def paint(material):
    """A likeness of the look `Hanging`, whose real form is a shader in IceThroneKit/Shaders.luau."""
    tree = material.node_tree
    tree.nodes.clear()

    def node(kind, *inputs, **settings):
        made = tree.nodes.new(kind)
        for name, value in settings.items():
            setattr(made, name, value)
        for socket, value in zip(made.inputs, inputs):
            if hasattr(value, "links"):
                tree.links.new(value, socket)
            else:
                socket.default_value = value
        return made

    def sum_of(operation, *inputs):
        return node("ShaderNodeMath", *inputs, operation=operation).outputs[0]
    uv = node("ShaderNodeSeparateXYZ", node("ShaderNodeUVMap", uv_map="UVMap").outputs[0]).outputs
    packed = sum_of("SUBTRACT", 1.0, uv[1])
    shade = sum_of("DIVIDE", sum_of("FLOOR", packed), 7.0)
    root = sum_of("EXPONENT", sum_of("MULTIPLY", sum_of("POWER", sum_of("DIVIDE", sum_of("FRACT", packed), 0.4), 2.0), -1.0))
    rim = sum_of("LESS_THAN", uv[0], 0.014)
    light = sum_of("ADD", sum_of("MULTIPLY", sum_of("ADD", sum_of("MULTIPLY", shade, 0.6), 0.25), root), sum_of("MULTIPLY", rim, 0.25))
    light = sum_of("ADD", light, sum_of("MULTIPLY", sum_of("MULTIPLY", shade, shade), 0.16))
    shine = node("ShaderNodeEmission", (0.16, 0.66, 1.0, 1), sum_of("ADD", light, 0.02))
    tree.links.new(shine.outputs[0], node("ShaderNodeOutputMaterial").inputs[0])


def field(rng, build, heads):
    """Four families of crystals on a patch of about 4 x 4 m, with bare vault between them.

    A head is (x, y, length): one large crystal, middling ones in two rings round it and two small ones at the rim.
    """
    for x, y, high in heads:
        foot, start = Vector((x, y, 0)), rng.uniform(0, math.tau)
        grown = [(0, 0.05, high, 0.07 + 0.075 * high)]
        wide = grown[0][3]
        for k in range(6):
            # Three stand against the large one and nearly along it, three lean out behind them.
            outer = k > 2
            grown.append((wide * (2.1 if outer else 1.3), rng.uniform(0.4, 0.8) if outer else rng.uniform(0.08, 0.35),
                          high * ((0.52 if outer else 0.78) - 0.1 * (k % 3)) * rng.uniform(0.9, 1.1), wide * ((0.62 if outer else 0.82) - 0.06 * (k % 3))))
        for k in range(2):
            grown.append((wide * 2.3, rng.uniform(0.6, 1.0), high * rng.uniform(0.18, 0.26), wide * 0.42))
        for k, (out, tilt, long, wide) in enumerate(grown):
            angle = start + k * 2.2 + rng.uniform(-0.25, 0.25)
            at = foot + Vector((math.cos(angle) * out, math.sin(angle) * out, 0))
            hang(rng, build, prism(rng, at, fall(angle, tilt), long, wide * rng.uniform(0.9, 1.1)), 1.15 * high, foot)
        lump = rock(rng, (wide * 3.3, wide * 2.9, 0.12 + 0.07 * high), 11)
        lump = lump.moved(Matrix.Translation(foot) @ Matrix.Rotation(start, 4, "Z"))
        lump.clip(*ROOF, "cut")
        hang(rng, build, lump, 1.15 * high, foot)


def icicle(rng, build, x, y, length, radius, body="Ice", sides=8):
    """An icicle of frozen runs: a fluted drop whose rings swell where the water stopped."""
    steps = max(10, int(length * 26))
    flutes = [rng.uniform(0.62, 1.2) for _ in range(sides)]
    beat, bend, way = rng.uniform(34, 46), rng.uniform(0.02, 0.05), rng.uniform(0, math.tau)
    rings = []
    for i in range(steps + 1):
        t = i / steps
        # Rings that swell and pinch unevenly, a broad root, and a last thin run below a drop.
        ripple = 0.2 * math.sin(t * length * beat) + 0.12 * math.sin(t * length * beat * 0.37 + bend * 90)
        shape = (0.9 * (1 - t) ** 1.15 + 0.16 * (1 - t) ** 0.3) * (1 + 1.0 * math.exp(-t * 8)) * (1 + ripple * (1 - 0.6 * t))
        middle = Vector((x + math.cos(way) * bend * length * t * t, y + math.sin(way) * bend * length * t * t, -t * length))
        rings.append([middle + Vector((math.cos(k * math.tau / sides), math.sin(k * math.tau / sides), 0)) * max(radius * shape * flutes[k], 0.0015)
                      for k in range(sides)])
    for i in range(steps):
        for k in range(sides):
            n = (k + 1) % sides
            u, w = k * radius * 0.8, (k + 1) * radius * 0.8
            build.face(body, [rings[i][n], rings[i][k], rings[i + 1][k], rings[i + 1][n]],
                       [(w, rings[i][n].z), (u, rings[i][k].z), (u, rings[i + 1][k].z), (w, rings[i + 1][n].z)], smooth=True)


def icicles(rng, build, drops, wide, root):
    """A row of icicles under a lip of frost."""
    for x, y, length, radius in drops:
        icicle(rng, build, x, y, length, radius, "IceClear" if length < 0.25 else "Ice")
        if length > 0.4:
            # Side runs freeze on to the large ones, so none is a plain spike.
            for _ in range(3):
                angle, share = rng.uniform(0, math.tau), rng.uniform(0.35, 0.72)
                icicle(rng, build, x + math.cos(angle) * radius * 0.75, y + math.sin(angle) * radius * 0.75, length * share, radius * rng.uniform(0.35, 0.55), "Ice", 6)
    count = max(3, int(wide / 0.13))
    for k in range(count):
        lump = rock(rng, (wide / count * 0.85, 0.075 * root, 0.05 * root), 12).chamfer(0.006)
        lump = lump.moved(Matrix.Translation(((k + 0.5) / count * wide - wide / 2, 0, 0)))
        lump.clip(*ROOF, "cut")
        build.solid(lump, "Frost")


crystal_lib.PAINTERS["Hanging"] = paint

BELOW = (0.8, -1, -0.15)
UNDER = (0.5, -0.8, -1.1)

run({
    "ceiling-a": lambda r, b: ceiling(r, b, 1.5, 4, 34, 3) or {"budget": 7000, "views": (BELOW,)},
    "ceiling-b": lambda r, b: ceiling(r, b, 2.6, 5, 42, 4) or {"budget": 9000, "views": (BELOW,)},
    "ceiling-c": lambda r, b: ceiling(r, b, 4.3, 6, 52, 5) or {"budget": 11000, "views": (BELOW,)},
    "ceiling-d": lambda r, b: ceiling(r, b, 6.8, 7, 64, 6) or {"budget": 14000, "views": (BELOW,)},
    "roof-cluster-a": lambda r, b: cluster(r, b, 1.7, 0.19, [(20, 27, 0.6, 0.8), (62, 48, 0.42, 0.66), (118, 33, 0.48, 0.7), (150, 62, 0.3, 0.5), (222, 40, 0.36, 0.62), (258, 58, 0.44, 0.6), (318, 52, 0.25, 0.48)]) or {"budget": 1200, "views": (BELOW, UNDER)},
    "roof-cluster-b": lambda r, b: cluster(r, b, 2.3, 0.24, [(40, 26, 0.62, 0.8), (78, 52, 0.4, 0.62), (112, 38, 0.3, 0.52), (165, 30, 0.5, 0.74), (190, 60, 0.38, 0.58), (246, 45, 0.46, 0.66), (284, 64, 0.26, 0.48), (338, 56, 0.32, 0.54)]) or {"budget": 1300, "views": (BELOW, UNDER)},
    "roof-cluster-c": lambda r, b: cluster(r, b, 3.0, 0.29, [(60, 25, 0.6, 0.78), (95, 47, 0.4, 0.62), (132, 62, 0.28, 0.5), (178, 32, 0.52, 0.74), (205, 55, 0.4, 0.6), (240, 41, 0.3, 0.54), (285, 28, 0.45, 0.68), (322, 60, 0.36, 0.56), (12, 50, 0.24, 0.46)]) or {"budget": 1400, "views": (BELOW, UNDER)},
    "roof-field-a": lambda r, b: field(r, b, [(-0.4, 1.0, 1.9), (1.1, -0.5, 1.4), (-1.2, -0.7, 1.1), (0.2, -1.5, 0.9)]) or {"budget": 3500, "views": (UNDER,)},
    "roof-field-b": lambda r, b: field(r, b, [(0.5, 0.1, 2.2), (-1.1, 0.9, 1.2), (-0.8, -1.2, 1.5), (1.0, 1.6, 0.9)]) or {"budget": 3500, "views": (UNDER,)},
    "icicle-a": lambda r, b: icicles(r, b, [(0, 0, 0.75, 0.05), (0.07, 0.01, 0.34, 0.03), (-0.06, -0.01, 0.2, 0.024)], 0.2, 0.8) or {"views": (BELOW,)},
    "icicle-b": lambda r, b: icicles(r, b, [(0, 0, 1.3, 0.075), (0.13, 0.02, 0.8, 0.055), (-0.12, 0, 0.55, 0.045), (0.22, 0, 0.3, 0.03), (-0.2, 0.01, 0.24, 0.028)], 0.46, 1.2) or {"views": (BELOW,)},
    "icicle-c": lambda r, b: icicles(r, b, [(-0.72 + 0.12 * k + r.uniform(-0.03, 0.03), r.uniform(-0.02, 0.02), 0.18 + 0.62 * r.random() ** 1.6 + (0.3 if k == 4 else 0), r.uniform(0.028, 0.052)) for k in range(13)], 1.6, 1.0) or {"views": (BELOW,)},
})
