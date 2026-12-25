"""The visitor's costume: a hooded cloak, a tunic and boots over the engine's own character, which stands inside unseen.

    blender.sh regalia_visitor.py [names] [draw] [dry] [views=...]     as `regalia_lib.run`, plus `all` for one picture of the whole

Written in the character's own units, 5 tall, about its root: the floor is at z -2.5 and it walks toward +Y, the engine's -Z.
The assets come out in the metres of the palace, so they are placed at the palace's scale like all others.
`visitor-cloak` is skinned to a ring of short chains and `visitor-skirt` to a ring of hinges under the belt, which the legs
push outward; `IceThroneVisitor/Cloth.luau`, written from here, lists them.
"""
import math
import os
import random
import sys
from types import SimpleNamespace

import bpy
import numpy as np
from mathutils import Matrix, Vector

import icelib
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import queen_glb
import queen_rig
import regalia_lib as lib

METRE = 1 / 2.75  # of the palace, for one unit of the character
TAU = math.tau
CLOTH = os.path.join(os.path.dirname(icelib.ROOT), "mono.engine/examples/assets/scripts/libraries/IceThroneVisitor/Cloth.luau")


def smooth(x):
    x = np.clip(x, 0, 1)
    return x * x * (3 - 2 * x)


def table(rows, at):
    """Smooth values between the rows of (at, value...); one column for each value."""
    rows = np.asarray(rows, float)
    at = np.clip(np.asarray(at, float), rows[0, 0], rows[-1, 0])
    slope = np.gradient(rows[:, 1:], rows[:, 0], axis=0)
    k = np.clip(np.searchsorted(rows[:, 0], at, side="right") - 1, 0, len(rows) - 2)
    wide = rows[k + 1, 0] - rows[k, 0]
    s = ((at - rows[k, 0]) / wide)[..., None]
    a, b, wide = rows[k, 1:], rows[k + 1, 1:], wide[..., None]
    return ((1 + 2 * s) * a + s * slope[k] * wide) * (1 - s) ** 2 + ((3 - 2 * s) * b - (1 - s) * slope[k + 1] * wide) * s * s


def grid(points, closed=False):
    """(vertices, faces) of rows by columns of points; `closed` joins the last column to the first."""
    rows, columns = points.shape[:2]
    faces = []
    for r in range(rows - 1):
        for c in range(columns if closed else columns - 1):
            d = (c + 1) % columns
            faces.append([r * columns + c, r * columns + d, (r + 1) * columns + d, (r + 1) * columns + c])
    return [Vector(p) for p in points.reshape(-1, 3)], faces


# ---- the cloak --------------------------------------------------------------------------------------------------

# t from the neck to the hem: height, half width, reach behind, reach in front, half the turn it covers in degrees.
CUT = [
    (0.00, 1.44, 0.40, 0.38, 0.34, 158), (0.06, 1.30, 0.70, 0.49, 0.44, 156), (0.13, 1.08, 0.96, 0.59, 0.53, 153), (0.22, 0.80, 1.10, 0.66, 0.60, 149),
    (0.45, -0.02, 1.16, 0.79, 0.66, 142), (0.75, -1.15, 1.30, 1.02, 0.76, 135), (1.00, -2.28, 1.50, 1.28, 0.88, 130),
]


def cloak(u, t, off=0.0, plain=False):
    """Places on the cloth: u from -1 at the left front edge over 0 at the back to 1, t from the neck to the hem."""
    u, t = np.broadcast_arrays(np.asarray(u, float), np.asarray(t, float))
    high, wide, back, front, turn = np.moveaxis(table(CUT, t), -1, 0)
    a = u * np.radians(turn)
    across, along = np.sin(a), -np.cos(a)
    reach = np.where(along < 0, back, front)
    out = np.stack([across / wide, along / reach], -1)
    out /= np.linalg.norm(out, axis=-1, keepdims=True)
    x, y = wide * np.sign(across) * np.abs(across) ** 0.86, reach * along
    if not plain:
        # Folds of uneven width that lean a little and grow from the shoulders to the hem.
        phase = 6.5 * math.pi * (u + 0.034 * np.sin(7.3 * u + 1.0) + 0.013 * np.sin(16 * u + 2.0)) + 0.55 * np.sin(2.6 * t + 3 * u)
        size = 0.175 * smooth((t - 0.09) / 0.95) ** 0.8 * (0.90 + 0.18 * np.sin(8.3 * u + 2.2))
        # Round in the valleys too: a sharp one falls between the columns of the mesh and draws a broken line.
        deep = size * ((np.cos(phase) ** 2 + 0.05) ** 0.4 - 0.62)
        slip = 0.12 * size * np.sin(2 * phase)
        x, y = x + out[..., 0] * deep - out[..., 1] * slip, y + out[..., 1] * deep + out[..., 0] * slip
    return np.stack([x + out[..., 0] * off, y + out[..., 1] * off, high], -1)


# The chains the cloth hangs on: five round the body, three joints each, and one still joint for the shoulders.
COLUMNS = (-0.92, -0.48, 0.0, 0.48, 0.92)
ROWS = (0.20, 0.46, 0.73)


def joints():
    """(name, parent, place) of each joint in palace metres."""
    made = [("Shoulders", -1, np.zeros(3))]
    for c, u in enumerate(COLUMNS):
        for r, t in enumerate(ROWS):
            made.append((f"Cloth{c + 1}{r + 1}", len(made) - 1 if r else 0, cloak(u, t, plain=True) * METRE))
    return made


def weigh(u, t):
    """Four joints and their weights for each place on the cloth."""
    u, t = np.ravel(u), np.ravel(t)
    held = np.zeros((len(u), 1 + len(COLUMNS) * len(ROWS)))
    beside = np.clip(np.interp(u, COLUMNS, range(len(COLUMNS))), 0, len(COLUMNS) - 1)
    low = np.minimum(beside.astype(int), len(COLUMNS) - 2)
    share = smooth(beside - low)
    below = np.interp(t, (ROWS[0] - 0.09, ROWS[0] + 0.09, ROWS[1] + 0.05, ROWS[2] + 0.05), (0, 1, 2, 3))
    row = np.minimum(below.astype(int), 2)
    deep = below - row
    every = np.arange(len(u))
    for side, part in ((low, 1 - share), (low + 1, share)):
        held[every, 1 + side * 3 + row] += part * deep
        held[every, np.where(row > 0, side * 3 + row, 0)] += part * (1 - deep)
    return queen_glb.top_four(held)


class Cloth:
    """A sheet or a strip on the cloak: places, where on the cloth each is held, triangles."""

    def __init__(self):
        self.parts = []

    def add(self, places, u, t, faces, normals=None):
        places = np.asarray(places, float).reshape(-1, 3)
        faces = np.asarray([[f[0], f[k], f[k + 1]] for f in faces for k in range(1, len(f) - 1)])
        if normals is None:
            normals = np.zeros_like(places)
            a, b, c = (places[faces[:, k]] for k in range(3))
            flat = np.cross(b - a, c - a)
            for k in range(3):
                np.add.at(normals, faces[:, k], flat)
        normals = np.asarray(normals, float).reshape(-1, 3)
        normals = normals / np.maximum(np.linalg.norm(normals, axis=1, keepdims=True), 1e-9)
        held, weights = weigh(np.broadcast_to(u, places.shape[:1]) if np.ndim(u) == 0 else u, t)
        uvs = np.stack([np.ravel(u) * 3.6, -np.ravel(t) * 3.7], 1) * METRE
        self.parts.append(queen_glb.Mesh(places * METRE, normals, uvs, faces, held, weights))

    def mesh(self):
        return queen_glb.Mesh.join(self.parts)


def sheet(columns, rows, off, inward, down=1.3):
    """One side of the cloth, its rows closer at the shoulders where it turns the most."""
    u, t = np.meshgrid(np.linspace(-1, 1, columns + 1), np.linspace(0, 1, rows + 1) ** down)
    places, step = cloak(u, t, off), 1e-3
    normals = np.cross(cloak(u + step, t, off) - cloak(u - step, t, off), cloak(u, np.minimum(t + step, 1), off) - cloak(u, np.maximum(t - step, 0), off))
    outward = np.stack([places[..., 0], places[..., 1], np.zeros_like(u)], -1)
    # The folds overhang, so the sheet as a whole says which way is out, not each place.
    normals *= -1 if (normals * outward).sum() < 0 else 1
    # Light sees softer folds than there are: edge on, the cloth's fuzz draws a pale broken line down the narrow valleys.
    plain = cloak(u, t, 1, True) - cloak(u, t, 0, True)
    normals = normals / np.linalg.norm(normals, axis=-1, keepdims=True) + 0.45 * plain / np.linalg.norm(plain, axis=-1, keepdims=True)
    faces = grid(places)[1]
    return places, u, t, faces, normals * (-1 if inward else 1)


def lining(columns, rows):
    """The inside of the cloth: smooth, and so far in that no fold of the outside reaches it, but joined to it at both front edges."""
    _, u, t, faces, normals = sheet(columns, rows, 0.0, True)
    out = cloak(u, t, 1, True) - cloak(u, t, 0, True)
    places = cloak(u, t, plain=True) - out * (0.02 + 0.13 * smooth((t - 0.05) / 0.5))[..., None]
    edge = np.abs(u) > 0.999
    places[edge] = cloak(u, t, -0.03)[edge]
    return places, u, t, faces, normals


def stitched(strips, width, off=0.022):
    """Flat threads laid on the folds. Each strip is a row of (u, t) places; `width` in units."""
    for path in strips:
        path = np.asarray(path, float)
        mid = cloak(path[:, 0], path[:, 1], off)
        along = np.gradient(mid, axis=0)
        out = cloak(path[:, 0], path[:, 1], off + 0.05, True) - cloak(path[:, 0], path[:, 1], off, True)
        side = np.cross(along, out)
        side /= np.linalg.norm(side, axis=1, keepdims=True)
        places = np.concatenate([mid - side * width / 2, mid + side * width / 2])
        n = len(path)
        faces = [[i, i + 1, n + i + 1, n + i] for i in range(n - 1)]
        yield places, np.tile(path[:, 0], 2), np.tile(path[:, 1], 2), faces, np.tile(out, (2, 1))


def snowflake(u, t, radius, branches, cuts):
    """The threads of a flake sewn round (u, t)."""
    high, wide, back, _, turn = table(CUT, np.array(t))
    span = np.radians(turn) * (abs(np.cos(u * np.radians(turn))) * wide + abs(np.sin(u * np.radians(turn))) * back)
    fall = -(table(CUT, np.array(t + 0.01)) - table(CUT, np.array(t - 0.01)))[0] / 0.02
    lines = []
    for k in range(6):
        a = TAU * k / 6
        ahead = np.array([math.sin(a), math.cos(a)])
        lines.append((ahead * radius * 0.05, ahead * radius))
        for at, long in branches:
            for lean in (-1, 1):
                b = a + lean * TAU / 6
                lines.append((ahead * radius * at, ahead * radius * at + np.array([math.sin(b), math.cos(b)]) * radius * long))
    for start, end in lines:
        path = np.linspace(start, end, cuts + 1)
        yield [(u + x / span, t - z / fall) for x, z in path]


def make_cloak():
    """The skinned meshes of the cloak by look."""
    rng = np.random.default_rng(5)
    wool, silver, fur = Cloth(), Cloth(), Cloth()
    wool.add(*sheet(112, 30, 0.0, False))
    wool.add(*lining(40, 9))

    # Fur along both front edges and the hem.
    down = np.linspace(0.1, 1, 30)
    edge = np.concatenate([np.stack([np.full(30, -1.0), down], 1), np.stack([np.linspace(-1, 1, 122)[1:-1], np.ones(120)], 1), np.stack([np.full(30, 1.0), down[::-1]], 1)])
    mid = cloak(edge[:, 0], edge[:, 1], -0.015)
    along = np.gradient(mid, axis=0)
    along /= np.linalg.norm(along, axis=1, keepdims=True)
    out = cloak(edge[:, 0], edge[:, 1], 1, True) - cloak(edge[:, 0], edge[:, 1], 0, True)
    side = np.cross(along, out)
    side /= np.linalg.norm(side, axis=1, keepdims=True)
    out = np.cross(side, along)
    sides, n = 6, len(edge)
    a = TAU * np.arange(sides) / sides
    size = 0.088 * rng.uniform(0.72, 1.3, (n, sides, 1))
    ring = mid[:, None] + size * (np.cos(a)[None, :, None] * out[:, None] + np.sin(a)[None, :, None] * side[:, None] * 1.25)
    fur.add(ring, np.repeat(edge[:, 0], sides), np.repeat(edge[:, 1], sides), grid(ring, True)[1], (ring - mid[:, None]))

    around = np.linspace(-0.975, 0.975, 113)
    for width, paths in (
        (0.040, [np.stack([around, np.full(113, t)], 1) for t in (0.846, 0.948)]),
        (0.034, list(snowflake(0, 0.42, 0.50, ((0.40, 0.30), (0.66, 0.24)), 4))),
        (0.022, [np.stack([np.linspace(-0.97, 0.97, 241), 0.897 + 0.026 * lean * np.array([0, 1, 0, -1] * 60 + [0])], 1) for lean in (-1, 1)]),
    ):
        for strip in stitched(paths, width):
            silver.add(*strip)
    return {"Carpet": wool.mesh(), "Frost": fur.mesh(), "Silver": silver.mesh()}


def write_skinned(asset, made, places, low, high):
    """Writes the meshes of a skinned asset and returns the slots of the joints each look uses, from 1. `places` are (name, parent, metres)."""
    rest = []
    for _, _, at in places:
        still = np.eye(4)
        still[:3, 3] = queen_rig.TO_ENGINE @ at
        rest.append(still)
    names = [name for name, _, _ in places]
    queen_glb.rig = SimpleNamespace(JOINTS=places, NAMES=names, REST=rest, TO_ENGINE=queen_rig.TO_ENGINE)
    # The box the engine culls by holds every pose.
    queen_glb.LOW, queen_glb.HIGH = np.array(low), np.array(high)
    folder = os.path.join(icelib.ROOT, "queen")
    return {look: [names.index(name) + 1 for name in queen_glb.write(look, mesh, os.path.join(folder, f"{asset}__{look}.glb"))] for look, mesh in made.items()}


def write_cloth():
    """The cloak, the skirt and the list of their joints for the script."""
    tree = joints()
    cloak_parts = write_skinned("visitor-cloak", make_cloak(), tree, [-0.95, -1.0, -0.75], [0.95, 0.75, 0.95])
    ring = hinges()
    skirt_parts = write_skinned("visitor-skirt", make_skirt(), [(name, parent, at * METRE) for name, parent, at, _ in ring], [-0.60, -0.75, -0.65], [0.60, 0.15, 0.65])

    def vector(at):
        return "Vector3.new({:.5g}, {:.5g}, {:.5g})".format(*(queen_rig.TO_ENGINE @ at + 0.0))

    def parts(rows):
        return [f"\t{look} = {{ {', '.join(map(str, slots))} }}," for look, slots in rows.items()] + ["} :: { [string]: { number } }", ""]

    lines = ["--!strict", "-- Made by DemoAssets/queen/source/regalia_visitor.py. Do not edit.", "--",
             "-- The joints of `visitor-cloak` in parent order, metres of the palace about the visitor's root; `Around` is 0 behind",
             "-- them and 1 at the right front edge. `Parts` lists the joints of each mesh. `Hinges` and `SkirtParts` are the same for",
             "-- `visitor-skirt`: the belt first, then the ring under it, and the way each hinge leans.", "",
             "export type Joint = { Name: string, Parent: number, At: Vector3, Around: number, Row: number }",
             "export type Hinge = { Name: string, At: Vector3, Out: Vector3 }", "", "local Cloth = {}", "", "Cloth.Joints = {"]
    for k, (name, parent, at) in enumerate(tree):
        row = (k - 1) % 3 + 1 if k else 0
        lines.append(f'\t{{ Name = "{name}", Parent = {parent + 1}, At = {vector(at)}, Around = {COLUMNS[(k - 1) // 3] if k else 0:g}, Row = {row} }},')
    lines += ["} :: { Joint }", "", "Cloth.Parts = {", *parts(cloak_parts), "Cloth.Hinges = {"]
    for name, _, at, out in ring:
        lines.append(f'\t{{ Name = "{name}", At = {vector(at * METRE)}, Out = {vector(out)} }},')
    lines += ["} :: { Hinge }", "", "Cloth.SkirtParts = {", *parts(skirt_parts), "return Cloth", ""]
    os.makedirs(os.path.dirname(CLOTH), exist_ok=True)
    with open(CLOTH, "w") as out:
        out.write("\n".join(lines))


def draw_cloth():
    """Blender objects of the cloak and the skirt at rest, for pictures; the cloak's three come first."""
    made = []
    for name, look, mesh in [("cloak", *row) for row in make_cloak().items()] + [("skirt", *row) for row in make_skirt().items()]:
        data = bpy.data.meshes.new(f"{name}_{look}")
        data.from_pydata([Vector(p) for p in mesh.places], [], mesh.triangles.tolist())
        data.materials.append(icelib.material("Tunic" if (name, look) == ("skirt", "Carpet") else look))
        data.polygons.foreach_set("use_smooth", [True] * len(data.polygons))
        data.normals_split_custom_set_from_vertices([Vector(n) for n in mesh.normals])
        made.append(bpy.data.objects.new(data.name, data))
        bpy.context.scene.collection.objects.link(made[-1])
    return made


# ---- the skirt --------------------------------------------------------------------------------------------------

# From the belt to the hem: height, half width, reach in front, reach behind.
SKIRT = [(0.06, 0.53, 0.36, 0.31), (-0.12, 0.55, 0.38, 0.33), (-0.42, 0.63, 0.46, 0.40), (-0.80, 0.70, 0.55, 0.47), (-1.20, 0.76, 0.63, 0.54), (-1.50, 0.80, 0.69, 0.60)]
# The hinges, by the angle round the body: 90 is before it, 0 at its right side.
HINGES = (90, 40, 0, -50, -90, -130, 180, 140)
HINGE_AT = -0.10


def skirt(a, z, grow=1.0):
    """Places on the skirt at the angle `a` in radians and the height `z`."""
    a, z = np.broadcast_arrays(np.asarray(a, float), np.asarray(z, float))
    rows = SKIRT[::-1]
    wide, front, back = np.moveaxis(table(rows, z), -1, 0)
    deep = smooth((0.06 - z) / 1.56 * 1.4 - 0.4)
    r = grow + 0.14 * deep * (np.abs(np.cos(4 * a + 0.4 * np.sin(3 * a))) - 0.6)
    return np.stack([np.cos(a) * wide * r, np.where(np.sin(a) > 0, front, back) * np.sin(a) * r, z], -1)


def hinges():
    """(name, parent, place, way it leans) of the belt and each hinge, in units."""
    made = [("Belt", -1, np.zeros(3), np.zeros(3))]
    for k, turn in enumerate(HINGES):
        a = math.radians(turn)
        made.append((f"Hinge{k + 1}", 0, skirt(a, HINGE_AT), np.array([math.cos(a), math.sin(a), 0])))
    return made


def hang(a, z):
    """Four joints and their weights: the belt above, below it the two hinges beside each place."""
    a, z = np.ravel(a), np.ravel(z)
    held = np.zeros((len(a), 1 + len(HINGES)))
    share = smooth((HINGE_AT + 0.05 - z) / 0.35)
    order = np.argsort(np.mod(HINGES, 360))
    turns = np.mod(np.asarray(HINGES, float), 360)[order]
    turn = np.mod(np.degrees(a), 360)
    after = np.searchsorted(turns, turn, side="right") % len(turns)
    first, second = order[after - 1], order[after]
    gap = np.mod(turns[after] - turns[after - 1], 360)
    part = smooth(np.mod(turn - turns[after - 1], 360) / gap)
    every = np.arange(len(a))
    held[every, 0] = 1 - share
    held[every, 1 + first] += share * (1 - part)
    held[every, 1 + second] += share * part
    return queen_glb.top_four(held)


def make_skirt():
    """The skinned meshes of the skirt by look, its seam behind."""
    a = np.linspace(-TAU / 4, TAU * 3 / 4, 57)
    z = np.array([0.06, -0.12, -0.32, -0.62, -0.95, -1.25, -1.50])
    around, high = np.meshgrid(a, z)
    places, step = skirt(around, high), 1e-3
    normals = np.cross(skirt(around + step, high) - skirt(around - step, high), skirt(around, high + step) - skirt(around, high - step))
    normals /= np.linalg.norm(normals, axis=-1, keepdims=True)

    def mesh(places, normals, uvs, faces, a, z):
        faces = np.asarray([[f[0], f[k], f[k + 1]] for f in faces for k in (1, 2)])
        return queen_glb.Mesh(places.reshape(-1, 3) * METRE, normals.reshape(-1, 3), uvs.reshape(-1, 2) * METRE, faces, *hang(a, z))

    wool = mesh(places, normals, np.stack([around * 0.7, high], -1), grid(places)[1], around, high)
    # A thin roll of fur along the hem.
    rng, sides = np.random.default_rng(11), 5
    mid, b = skirt(a, -1.50, 1.012), TAU * np.arange(sides) / sides
    out = np.stack([np.cos(a), np.sin(a), 0 * a], -1)
    size = 0.058 * rng.uniform(0.86, 1.12, (len(a), sides, 1))
    size[-1] = size[0]
    way = np.cos(b)[None, :, None] * out[:, None] + np.sin(b)[None, :, None] * np.array([0, 0, 1.0])
    ring = mid[:, None] + size * way
    wide = np.broadcast_to(a[:, None], ring.shape[:2])
    fur_uv = np.stack([wide * 0.8, np.broadcast_to(b * 0.058, ring.shape[:2])], -1)
    return {"Carpet": wool, "Frost": mesh(ring, way, fur_uv, grid(ring, True)[1], wide, np.full(ring.shape[:2], -1.50))}


# ---- fur and tubes ----------------------------------------------------------------------------------------------

SMALL = Matrix.Scale(METRE, 4)


def fur(piece, path, radius, tufts, seed, sides=9, long=0.15, flat=1.0, closed=True, fall=(0, 0, -0.5)):
    """A roll of fur along a path: a shaggy tube with pointed locks that hang a little."""
    rng = np.random.default_rng(seed)
    path = np.asarray(path, float)
    along = np.roll(path, -1, 0) - np.roll(path, 1, 0) if closed else np.gradient(path, axis=0)
    along /= np.linalg.norm(along, axis=1, keepdims=True)
    middle = path.mean(0)
    out = path - middle
    out -= along * (out * along).sum(1, keepdims=True)
    out /= np.linalg.norm(out, axis=1, keepdims=True)
    side = np.cross(along, out)
    a = TAU * np.arange(sides) / sides
    size = radius * rng.uniform(0.86, 1.12, (len(path), sides, 1))
    ring = path[:, None] + size * (np.cos(a)[None, :, None] * out[:, None] + np.sin(a)[None, :, None] * side[:, None] * flat)
    piece.add("Frost", grid(np.concatenate([ring, ring[:1]]) if closed else ring, True), SMALL, smooth=True)
    for _ in range(tufts):
        k, b = rng.integers(len(path)), rng.uniform(-0.62, 0.62) * math.pi
        away = math.cos(b) * out[k] + math.sin(b) * side[k] * flat
        root = path[k] + away * radius * 0.8 + along[k] * rng.uniform(-0.5, 0.5) * np.linalg.norm(path[1] - path[0])
        lean = away + np.asarray(fall) * rng.uniform(0.5, 1.4) + along[k] * rng.uniform(-0.7, 0.7)
        lean /= np.linalg.norm(lean)
        across = np.cross(lean, along[k])
        across /= np.linalg.norm(across)
        other = np.cross(lean, across)
        w, reach = radius * rng.uniform(0.2, 0.32), long * rng.uniform(0.7, 1.3)
        foot = [Vector(root + w * (math.cos(q) * across + math.sin(q) * other)) for q in (0, TAU / 3, 2 * TAU / 3)]
        piece.add("Frost", (foot + [Vector(root + lean * reach)], [[0, 1, 3], [1, 2, 3], [2, 0, 3]]), SMALL, smooth=True)


def loft(rows, around=32, folds=None):
    """A closed skin round upright ellipses: rows of (z, half width, reach in front, reach behind, middle y)."""
    rows = np.asarray(rows, float)
    a = TAU * np.arange(around) / around
    points = []
    for index, (z, wide, front, back, y) in enumerate(rows):
        r = 1 + (folds(a, index / (len(rows) - 1)) if folds else 0)
        points.append(np.stack([np.cos(a) * wide * r, y + np.where(np.sin(a) > 0, front, back) * np.sin(a) * r, np.full(around, z)], -1))
    vertices, faces = grid(np.array(points), True)
    return vertices, faces + [list(range(around))[::-1], [(len(rows) - 1) * around + i for i in range(around)]]


def tube(path, radii, steps=5, sides=14):
    """A round limb through the places of `path`."""
    at = np.linspace(0, len(path) - 1, (len(path) - 1) * steps + 1)
    rows = [(k, *p, r) for k, (p, r) in enumerate(zip(path, radii))]
    smooth_path = table(rows, at)
    return lib.sweep([Vector(p[:3]) for p in smooth_path], lib.wire(1.0, sides), sizes=[p[3] for p in smooth_path])


def egg(middle, size, around=24, rings=14):
    place = SMALL @ Matrix.Translation(Vector(middle)) @ Matrix.Diagonal((*size, 1))
    return lib.bead(1.0, around, rings), place


def turn_in(piece, look, first=0):
    """Turns the faces of a look from the `first` on: `Piece.add` points every open sheet outward, and a lining is seen from within."""
    points, polygons = piece.parts[look]
    piece.parts[look] = (points, polygons[:first] + [(polygon[::-1], soft) for polygon, soft in polygons[first:]])


# ---- the pieces -------------------------------------------------------------------------------------------------

def hood():
    """Hood, fur collar, scarf, face and clasp: all that turns with nothing but the chest."""
    piece = lib.Piece("visitor-hood")
    # From the rim to the tip that droops behind: y, middle z, half width, up, down.
    shape = [(0, 0.60, 1.86, 0.45, 0.42, 0.56), (0.15, 0.44, 1.90, 0.58, 0.63, 0.67), (0.4, 0.02, 1.93, 0.67, 0.77, 0.76), (0.62, -0.34, 1.90, 0.64, 0.70, 0.78),
             (0.82, -0.64, 1.84, 0.46, 0.47, 0.62), (0.94, -0.82, 1.77, 0.23, 0.22, 0.30), (1, -0.92, 1.70, 0.0, 0.0, 0.0)]

    def shell(rows, around, off, look):
        s, a = np.meshgrid(np.linspace(0, 1, rows + 1), TAU * np.arange(around) / around, indexing="ij")
        y, middle, wide, up, down = np.moveaxis(table(shape, s), -1, 0)
        top = np.cos(a)
        # The brow leans over the face and the chin is tucked in. The crown comes to a soft ridge, and cloth gathers in soft folds toward the tip and the neck.
        wide = wide * (1 - 0.13 * np.clip(top, 0, 1) ** 2)
        crease = 0.024 * np.sin(math.pi * np.clip(s * 1.05, 0, 1)) * np.cos(8 * a)
        r = 1 + (crease + off) / np.maximum(wide, 0.12)
        points = np.stack([np.sin(a) * wide * r, y + (0.13 * top + 0.03) * (1 - s) ** 2, middle + np.where(top > 0, up, down) * top * r], -1)
        piece.add(look, grid(points, True), SMALL, smooth=True)

    shell(18, 40, 0.0, "Carpet")
    shell(7, 22, -0.05, "IceDark")
    turn_in(piece, "IceDark")
    a = np.linspace(0, TAU, 45)[:-1]
    fur(piece, np.stack([np.sin(a) * 0.465 * (1 - 0.13 * np.clip(np.cos(a), 0, 1) ** 2), 0.64 + 0.13 * np.cos(a), 1.86 + np.where(np.cos(a) > 0, 0.44, 0.56) * np.cos(a)], 1),
        0.115, 120, 3, sides=7, long=0.12, fall=(0, 0.1, -0.2))
    a = np.linspace(0, TAU, 57)[:-1]
    fur(piece, np.stack([np.sin(a) * 0.64, 0.02 + np.cos(a) * np.where(np.cos(a) > 0, 0.50, 0.50), 1.26 - 0.09 * np.cos(a)], 1), 0.205, 420, 7, sides=10, long=0.19, flat=0.9)

    piece.add("Marble", *egg((0, 0.05, 1.93), (0.365, 0.38, 0.50), 18, 11), smooth=True)
    for side in (-1, 1):
        eye, place = egg((0, 0, 0), (0.093, 0.050, 0.046), 10, 6)
        piece.add("IceDark", eye, SMALL @ Matrix.Translation((side * 0.118, 0.385, 2.005)) @ Matrix.Rotation(side * -0.16, 4, "Y") @ SMALL.inverted() @ place, smooth=True)
        # One lamp glints in both, so on the same side of each.
        piece.add("GemPale", *egg((side * 0.118 + 0.028, 0.432, 2.020), (0.016, 0.010, 0.016), 5, 3))
    # The lining falls from the rim over brow and temples, so no edge of the head shows: only a band of skin at the eyes.
    a = TAU * np.arange(28) / 28
    x, z = 0.262 * np.sin(a), 1.945 + np.where(np.cos(a) > 0, 0.108, 0.085) * np.cos(a)
    near = np.stack([x, 0.066 + 0.38 * np.sqrt(1 - (x / 0.365) ** 2 - ((z - 1.93) / 0.50) ** 2), z], -1)
    y, middle, wide, up, down = table(shape, 0.10)
    top = np.cos(a)
    far = np.stack([np.sin(a) * (wide - 0.03) * (1 - 0.13 * np.clip(top, 0, 1) ** 2), y + (0.13 * top + 0.03) * 0.81, middle + np.where(top > 0, up, down) * top * 0.95], -1)
    # It sags a little on its way.
    rows = [near + (far - near) * k - np.array([0, 0.05, 0.03]) * math.sin(math.pi * k) for k in (0, 0.2, 0.5, 1)]
    before = len(piece.parts["IceDark"][1])
    piece.add("IceDark", grid(np.array(rows), True), SMALL, smooth=True)
    turn_in(piece, "IceDark", before)
    # The scarf, over all below the eyes.
    a = TAU * np.arange(28) / 28
    rows = []
    for k, (z, wide, reach) in enumerate(((1.36, 0.40, 0.42), (1.46, 0.43, 0.47), (1.60, 0.42, 0.485), (1.75, 0.41, 0.485), (1.86, 0.40, 0.460), (1.89, 0.37, 0.41))):
        wave = 0.020 * np.sin(3 * a + k * 1.7)
        rows.append(np.stack([np.cos(a) * (wide + wave), 0.03 + np.sin(a) * (reach + wave), z + 0.05 * np.sin(a) + 0.02 * np.sin(2 * a + k)], -1))
    piece.add("Carpet", grid(np.array(rows), True), SMALL, smooth=True)

    # The clasp, before the collar.
    front = SMALL @ Matrix.Translation((0, 0.79, 1.07)) @ Matrix.Rotation(math.pi, 4, "Z") @ Matrix.Rotation(math.radians(-14), 4, "X")
    outline = [(x, z - 0.19) for x, z in lib.kite(0.38, 0.27, 0.52, 0.22)]
    piece.add("Silver", lib.peak([(x * 1.32, z * 1.27) for x, z in outline], 0.03, 0.04), front)
    piece.add("GemPale", lib.brilliant(outline, 0.12, 0.02, 0.52), front @ Matrix.Translation((0, -0.012, 0)))
    for side in (-1, 1):
        for tilt, long in ((62, 0.36), (92, 0.44), (122, 0.34)):
            end = lib.polar(long, side * tilt)
            piece.add("Silver", lib.bar(end * 0.34, end, 0.055, 0.03, 1.4, 0.6), front)
    return piece


def torso():
    """The upper tunic with its belt, under whose edge the skirt begins."""
    piece = lib.Piece("visitor-torso")
    rows = [(1.36, 0.30, 0.28, 0.26, 0.0), (1.20, 0.50, 0.34, 0.30, 0.0), (0.98, 0.58, 0.39, 0.32, 0.0), (0.60, 0.57, 0.42, 0.33, 0.0), (0.22, 0.54, 0.38, 0.32, 0.0), (0.04, 0.53, 0.36, 0.31, 0.0)]
    piece.add("Carpet", loft(rows[::-1], 44), SMALL, smooth=True)
    belt = [(0.17, 0.575, 0.40, 0.345, 0), (0.15, 0.60, 0.425, 0.37, 0), (0.0, 0.60, 0.425, 0.37, 0), (-0.02, 0.575, 0.40, 0.345, 0)]
    piece.add("Silver", loft(belt[::-1], 40), SMALL)
    # A placket of silver thread down the breast.
    for z in (0.92, 0.70, 0.48):
        piece.add("Silver", lib.bar((-0.16, 0.445, z), (0.16, 0.445, z), 0.055, 0.02, 1.2, back=0.02), SMALL)
    return piece


def arms():
    """Both sleeves, held before the belt with the hands in one muff, so nothing cuts the cloak when it walks."""
    piece = lib.Piece("visitor-arms")
    path = [(0.46, 0.06, 1.02), (0.58, 0.10, 0.72), (0.62, 0.18, 0.28), (0.56, 0.40, 0.06), (0.40, 0.60, 0.10), (0.20, 0.68, 0.14)]
    for side in (-1, 1):
        piece.add("Carpet", tube([(side * x, y, z) for x, y, z in path], (0.20, 0.215, 0.195, 0.185, 0.18, 0.20), 4, 16), SMALL, smooth=True)
    a = np.linspace(0, TAU, 14)[:-1]
    for k, (x, r) in enumerate(((-0.27, 0.20), (-0.13, 0.245), (0.0, 0.255), (0.13, 0.245), (0.27, 0.20))):
        fur(piece, np.stack([np.full(13, x), 0.69 + np.cos(a) * r * 0.62, 0.14 + np.sin(a) * r * 0.72], 1), 0.095, 34, 20 + k, sides=6, long=0.12, fall=(0, 0.2, -0.4))
    return piece


def leg():
    """The left leg and its boot, about the character's root; the right one is its mirror."""
    piece = lib.Piece("visitor-leg-left")
    piece.add("Carpet", tube([(-0.36, 0.0, -0.45), (-0.36, 0.04, -1.05), (-0.35, 0.02, -1.55), (-0.35, -0.02, -2.10), (-0.35, -0.03, -2.36)], (0.27, 0.23, 0.215, 0.185, 0.19), 3, 16), SMALL, smooth=True)
    # The foot from the welt up, high over the instep and blunt at the toe, and a dark sole that stands out round it.
    boot = [(-2.42, 0.180, 0.52, 0.22, 0.0), (-2.34, 0.186, 0.52, 0.23, 0.0), (-2.24, 0.178, 0.45, 0.23, 0.0), (-2.14, 0.165, 0.31, 0.21, 0.0), (-2.04, 0.150, 0.18, 0.19, 0.0)]
    sole = [(-2.50, 0.200, 0.555, 0.245, 0.0), (-2.42, 0.205, 0.560, 0.250, 0.0)]
    for look, rows in (("Carpet", boot), ("IceDark", sole)):
        vertices, faces = loft(rows, 22, lambda a, t: 0.09 * np.sin(2 * a) ** 2)
        piece.add(look, ([v + Vector((-0.36, 0, 0)) for v in vertices], faces), SMALL, smooth=look == "Carpet")
    a = np.linspace(0, TAU, 17)[:-1]
    fur(piece, np.stack([-0.35 + np.cos(a) * 0.215, 0.02 + np.sin(a) * 0.215, np.full(16, -1.62)], 1), 0.085, 70, 31, sides=7, long=0.13)
    piece.add("Silver", loft([(z, 0.215 + s, 0.215 + s, 0.215 + s, 0.0) for z, s in ((-2.06, -0.02), (-2.04, 0.0), (-1.98, 0.0), (-1.96, -0.02))], 18), SMALL @ Matrix.Translation((-0.35, -0.02, 0)))
    return piece


RIGID = {"visitor-hood": hood, "visitor-torso": torso, "visitor-arms": arms, "visitor-leg-left": leg, "visitor-leg-right": lambda: leg().mirror("visitor-leg-right")}

# What the engine will show, near enough to judge by: the cloak's blue and the tunic's grey blue.
PAINT = {"Tunic": (0.24, 0.36, 0.50), "Carpet": (0.035, 0.14, 0.34)}


def main():
    asked = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    if "all" in asked:
        options = dict(a.split("=", 1) for a in asked if "=" in a)
        icelib.reset()
        shown = draw_cloth()
        for name, make in RIGID.items():
            if "bare" in asked and name == "visitor-hood":
                continue
            made = make().objects()
            for obj in made:
                if name != "visitor-hood" and obj.name.endswith("Carpet"):
                    obj.data.materials[0] = icelib.material("Tunic")
            shown += made
        for look, colour in PAINT.items():
            node = next(n for n in icelib.material(look).node_tree.nodes if n.type == "BSDF_PRINCIPLED")
            node.inputs["Base Color"].default_value = (*colour, 1)
            node.inputs["Roughness"].default_value = 0.9
        if "open" in asked:
            for obj in shown[:3]:
                bpy.data.objects.remove(obj)
            shown = shown[3:]
        views = [tuple(float(x) for x in v.split(",")) for v in options.get("views", "0,-1,0.35;0.8,1,0.15").split(";")]
        lib.show("visitor" + options.get("tag", ""), shown, views, int(options.get("size", 640)), int(options.get("samples", 32)))
        return
    names = [a for a in asked if a.startswith("visitor-")]
    if "dry" not in asked and (not names or {"visitor-cloak", "visitor-skirt"} & set(names)):
        write_cloth()
    if not names or set(names) & set(RIGID):
        lib.run(RIGID)


main()
