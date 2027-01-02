"""Shapes for the queen's regalia: cut gems, ice blades, silver sweeps, beads, snowflakes and runes.

Every shape is made in its own frame, +Z along its length and -Y toward the viewer, then moved by `frame(...)`.
A `Piece` gathers the shapes of one asset by material; `Piece.objects()` gives the meshes `icelib.export` wants.
"""
import math
import os
import random
import sys

import bmesh
import bpy
from mathutils import Matrix, Vector

import icelib

TAU = math.tau
SHARP = math.radians(34)
# The light half of a cut stone.
icelib.LOOKS.setdefault("GemPale", ((0.42, 0.78, 1.0), 0.03, 0.2, 0.25, 0.0))
PALE = "GemPale"


def frame(at=(0, 0, 0), up=(0, 0, 1), front=(0, -1, 0), scale=1.0):
    """The place of a shape: its +Z goes to `up`, its -Y as near to `front` as that allows."""
    z = Vector(up).normalized()
    y = -Vector(front)
    y = y - z * y.dot(z)
    if y.length < 1e-6:
        y = Vector((0, 1, 0)) if abs(z.y) < 0.9 else Vector((1, 0, 0))
        y = y - z * y.dot(z)
    y.normalize()
    x = y.cross(z)
    return Matrix.Translation(Vector(at)) @ Matrix((x, y, z)).transposed().to_4x4() @ Matrix.Scale(scale, 4)


def polar(radius, degrees, y=0.0):
    """A point on a circle that faces the viewer; 0 degrees is up and the angle grows toward +X."""
    a = math.radians(degrees)
    return Vector((radius * math.sin(a), y, radius * math.cos(a)))


class Piece:
    """The shapes of one asset, one mesh for each material."""

    def __init__(self, name):
        self.name = name
        self.parts = {}

    def add(self, look, shape, place=None, smooth=False, bevel=0.0):
        """Adds (vertices, faces). `look` is a material name, or a function from a face normal in the shape's frame to one."""
        vertices, faces = shape
        build = bmesh.new()
        made = [build.verts.new(v) for v in vertices]
        for face in faces:
            build.faces.new([made[i] for i in face])
        bmesh.ops.remove_doubles(build, verts=build.verts[:], dist=1e-6)
        bmesh.ops.dissolve_degenerate(build, dist=1e-6, edges=build.edges[:])
        bmesh.ops.recalc_face_normals(build, faces=build.faces[:])
        if not smooth:
            bmesh.ops.dissolve_limit(build, angle_limit=math.radians(1.0), verts=build.verts[:], edges=build.edges[:])
        looks = {}
        layer = build.faces.layers.int.new("look")
        build.normal_update()
        for face in build.faces:
            name = look(face.normal) if callable(look) else look
            face[layer] = looks.setdefault(name, len(looks))
        if bevel:
            edges = [e for e in build.edges if len(e.link_faces) == 2 and e.calc_face_angle(0) > math.radians(18)]
            bmesh.ops.bevel(build, geom=edges, offset=bevel, offset_type="OFFSET", segments=1, profile=0.5,
                            affect="EDGES", clamp_overlap=True)
            bmesh.ops.dissolve_degenerate(build, dist=2e-6, edges=build.edges[:])
        if place is not None:
            build.transform(place)
            if place.determinant() < 0:
                bmesh.ops.reverse_faces(build, faces=build.faces[:])
        build.normal_update()
        for name, index in looks.items():
            points, seen, polygons = [], {}, []
            for face in build.faces:
                if face[layer] == index:
                    for v in face.verts:
                        if v not in seen:
                            seen[v] = len(points)
                            points.append(v.co.copy())
                    polygons.append(([seen[v] for v in face.verts], smooth))
            store = self.parts.setdefault(name, ([], []))
            start = len(store[0])
            store[0].extend(points)
            store[1].extend(([start + i for i in p], s) for p, s in polygons)
        build.free()

    def mirror(self, name):
        """A copy seen in a mirror, left for right."""
        other = Piece(name)
        for look, (points, polygons) in self.parts.items():
            other.parts[look] = ([Vector((-p.x, p.y, p.z)) for p in points], [(list(reversed(q)), s) for q, s in polygons])
        return other

    def objects(self):
        """One object for each material, smooth where the shape asked for it and sharp where it turns."""
        made = []
        for look, (points, polygons) in sorted(self.parts.items()):
            mesh = bpy.data.meshes.new(f"{self.name}_{look}")
            mesh.from_pydata(points, [], [p for p, _ in polygons])
            mesh.polygons.foreach_set("use_smooth", [s for _, s in polygons])
            mesh.update()
            mesh.set_sharp_from_angle(angle=SHARP)
            mesh.materials.append(icelib.material(look))
            obj = bpy.data.objects.new(mesh.name, mesh)
            bpy.context.scene.collection.objects.link(obj)
            bpy.context.view_layer.update()
            icelib.box_uv(obj)
            made.append(obj)
        return made


# ---- cut stones -------------------------------------------------------------------------------------------------

def hull(points):
    """The convex skin of a cloud of points."""
    build = bmesh.new()
    for p in points:
        build.verts.new(p)
    out = bmesh.ops.convex_hull(build, input=build.verts[:])
    inside = {g for g in out["geom_interior"] + out["geom_unused"] if isinstance(g, bmesh.types.BMVert)}
    bmesh.ops.delete(build, geom=list(inside), context="VERTS")
    build.verts.index_update()
    shape = ([v.co.copy() for v in build.verts], [[v.index for v in f.verts] for f in build.faces])
    build.free()
    return shape


def brilliant(outline, front, back, table=0.5, girdle=0.12, middle=None, crown=0.72):
    """A step cut stone: `outline` in (x, z), one clean facet from each edge to the table, the table a low peak.

    `crown` is how much of the depth is reached at the table's rim; 1 leaves the table flat.
    """
    count = len(outline)
    points = [Vector((x, 0, z)) for x, z in outline]
    middle = Vector((middle[0], 0, middle[1])) if middle else sum(points, Vector()) / count
    vertices, faces = [], []
    for side, depth in ((-1, front), (1, back)):
        start = len(vertices)
        vertices += [p + Vector((0, side * depth * girdle, 0)) for p in points]
        vertices += [middle + (p - middle) * table + Vector((0, side * depth * crown, 0)) for p in points]
        vertices.append(middle + Vector((0, side * depth, 0)))
        for i in range(count):
            j = (i + 1) % count
            faces += [[start + i, start + j, start + count + j, start + count + i], [start + count + i, start + count + j, start + 2 * count]]
    back_ring = 2 * count + 1
    for i in range(count):
        j = (i + 1) % count
        faces.append([i, j, back_ring + j, back_ring + i])
    return vertices, faces


def folded(normal):
    """A blade in two blues that part on its ridge: pale toward the light on its left, deep on its right."""
    return PALE if normal.x * (1 if normal.y < 0 else -1) < 0.02 else "Gem"


def lit(normal):
    """The other way round, for the blade on the far side of a pair."""
    return "Gem" if folded(normal) == PALE else PALE


def peak(outline, front, back, top=None, girdle=0.14):
    """A stone cut to one point on each side: one clean facet for each edge of its outline."""
    count = len(outline)
    points = [Vector((x, 0, z)) for x, z in outline]
    top = Vector((top[0], 0, top[1])) if top else sum(points, Vector()) / count
    vertices = [p + Vector((0, -front * girdle, 0)) for p in points] + [p + Vector((0, back * girdle, 0)) for p in points]
    vertices += [top + Vector((0, -front, 0)), top + Vector((0, back, 0))]
    faces = []
    for i in range(count):
        j = (i + 1) % count
        faces += [[i, j, 2 * count], [count + j, count + i, 2 * count + 1], [i, j, count + j, count + i]]
    return vertices, faces


def kite(height, width, shoulder=0.42, cut=0.1):
    """The outline of a tall kite stone standing on its lower tip, with its two shoulders cut."""
    half, at = width / 2, height * shoulder
    return [(0, 0), (half, at - height * cut / 2), (half, at + height * cut / 2), (0, height), (-half, at + height * cut / 2), (-half, at - height * cut / 2)]


def ngon(radius, count, turn=0.0):
    """A regular outline, a corner up when `turn` is 0."""
    return [(p.x, p.z) for p in (polar(radius, turn + 360 * i / count) for i in range(count))]


def crystal(length, radius, seed, sides=6, low=0.3, high=0.35, flat=0.6, lean=0.25):
    """A natural crystal, point to point along Z about its middle, a little uneven."""
    rng = random.Random(seed)
    points = [Vector((0, 0, -length / 2)), Vector((radius * lean * rng.uniform(-1, 1), 0, length / 2))]
    turn = rng.uniform(0, TAU)
    for level, size in ((-0.5 + low, rng.uniform(0.86, 1.0)), (0.5 - high, 1.0)):
        for i in range(sides):
            a = turn + TAU * i / sides
            r = radius * size * rng.uniform(0.88, 1.06)
            z = length * (level + rng.uniform(-0.06, 0.06))
            points.append(Vector((math.cos(a) * r, math.sin(a) * r * flat, z)))
    return hull(points)


def blade(length, width, thick, seed=0, belly=0.36, base=0.35, table=0.3, wander=0.12, bend=0.0, sweep=0.0, steps=5, tip=1.0):
    """A feather of ice from its root at the origin to its tip at +Z: thin sharp sides, a wandering table down each face.

    `bend` leans the tip toward the viewer and `sweep` toward +X, both as a part of the length.
    """
    rng = random.Random(seed)
    levels = [0.0] + [belly * (i + 1) / 2 for i in range(2)] + [belly + (1 - belly) * (i + 1) / (steps - 1) for i in range(steps - 2)]
    rings = []
    for t in levels:
        full = base + (1 - base) * math.sin(min(t / belly, 1) * math.pi / 2) if t < belly else (1 - ((t - belly) / (1 - belly)) ** 1.35 * tip)
        w, h = width / 2 * full, thick / 2 * (0.35 + 0.65 * full)
        shift = Vector((sweep * length * t * t, -bend * length * t * t, length * t))
        drift = rng.uniform(-wander, wander)
        other = rng.uniform(-wander, wander)
        ring = [(-w, 0), (w * (drift - table), -h), (w * (drift + table), -h * rng.uniform(0.8, 1)), (w, 0),
                (w * (other + table), h), (w * (other - table), h * rng.uniform(0.8, 1))]
        rings.append([shift + Vector((x, y, 0)) for x, y in ring])
    end = Vector((sweep * length, -bend * length, length))
    vertices = [v for ring in rings for v in ring] + [end, Vector((0, 0, -width * 0.18))]
    faces, count = [], 6
    for r in range(len(rings) - 1):
        for i in range(count):
            a, b = r * count + i, r * count + (i + 1) % count
            c, d = b + count, a + count
            # The cut of each quad alternates, so neighbouring facets catch the light apart.
            faces += [[a, b, c], [a, c, d]] if (r + i) % 2 else [[a, b, d], [b, c, d]]
    top = (len(rings) - 1) * count
    faces += [[top + i, top + (i + 1) % count, len(vertices) - 2] for i in range(count)]
    faces += [[(i + 1) % count, i, len(vertices) - 1] for i in range(count)]
    return vertices, faces


def spike(length, radius, sides=4, back=0.16, seat=0.22, flat=1.0):
    """A needle from the origin to +Z, widest near its root, with its lower tip behind the origin."""
    ring = [Vector((math.sin(TAU * i / sides) * radius, -math.cos(TAU * i / sides) * radius * flat, length * seat)) for i in range(sides)]
    vertices = [Vector((0, 0, -length * back)), Vector((0, 0, length))] + ring
    faces = []
    for i in range(sides):
        j = (i + 1) % sides
        faces += [[0, 2 + j, 2 + i], [1, 2 + i, 2 + j]]
    return vertices, faces


# ---- silver -----------------------------------------------------------------------------------------------------

def sweep(path, profile, closed=False, up=None, sizes=None):
    """A profile of (side, up) points carried along a path. `up` fixes one direction for flat bands."""
    path = [Vector(p) for p in path]
    count, sides = len(path), len(profile)
    vertices, faces, last = [], [], None
    for i, at in enumerate(path):
        ahead = path[(i + 1) % count] if closed or i + 1 < count else at
        behind = path[i - 1] if closed or i else at
        along = (ahead - behind).normalized()
        if up is not None:
            normal = Vector(up(i) if callable(up) else up)
        else:
            normal = last or (Vector((0, 0, 1)) if abs(along.z) < 0.9 else Vector((1, 0, 0)))
        normal = (normal - along * normal.dot(along)).normalized()
        last = normal
        side = along.cross(normal)
        size = sizes[i] if sizes else 1.0
        vertices += [at + side * (a * size) + normal * (b * size) for a, b in profile]
    for i in range(count if closed else count - 1):
        for j in range(sides):
            a, b = i * sides + j, i * sides + (j + 1) % sides
            c, d = (b + sides) % len(vertices), (a + sides) % len(vertices)
            faces.append([a, b, c, d])
    if not closed:
        faces += [list(range(sides))[::-1], [(count - 1) * sides + j for j in range(sides)]]
    return vertices, faces


def wire(radius, sides=6):
    """A round profile."""
    return [(math.cos(TAU * i / sides) * radius, math.sin(TAU * i / sides) * radius) for i in range(sides)]


def bead(radius, around=8, rings=5, stretch=1.0):
    """A small ball."""
    vertices, faces = [Vector((0, 0, -radius * stretch))], []
    for r in range(1, rings):
        a = math.pi * r / rings - math.pi / 2
        vertices += [Vector((math.cos(TAU * i / around) * math.cos(a), math.sin(TAU * i / around) * math.cos(a), math.sin(a) * stretch)) * radius for i in range(around)]
    vertices.append(Vector((0, 0, radius * stretch)))
    for i in range(around):
        j = (i + 1) % around
        faces += [[0, 1 + j, 1 + i], [len(vertices) - 1, 1 + (rings - 2) * around + i, 1 + (rings - 2) * around + j]]
        for r in range(rings - 2):
            a = 1 + r * around
            faces.append([a + i, a + j, a + around + j, a + around + i])
    return vertices, faces


def lathe(profile, around=16, turn=0.0):
    """A turned part about Z from (radius, z) points, bottom to top, closed at both ends."""
    vertices, faces = [], []
    for radius, z in profile:
        vertices += [Vector((math.cos(turn + TAU * i / around) * radius, math.sin(turn + TAU * i / around) * radius, z)) for i in range(around)]
    for r in range(len(profile) - 1):
        for i in range(around):
            j = (i + 1) % around
            faces.append([r * around + i, r * around + j, (r + 1) * around + j, (r + 1) * around + i])
    faces += [list(range(around))[::-1], [(len(profile) - 1) * around + i for i in range(around)]]
    return vertices, faces


def bar(start, end, width, height, point=0.5, taper=1.0, back=None):
    """A flat strip with a ridge along its middle and pointed ends, lying in the plane that faces the viewer."""
    start, end = Vector(start), Vector(end)
    along = end - start
    length = along.length
    along.normalize()
    side = along.cross(Vector((0, -1, 0))).normalized()
    back = height if back is None else back
    vertices, reach = [start, end], min(point * width, length * 0.45)
    for at, w in ((start + along * reach, width / 2), (end - along * min(reach * 1.6, length * 0.5), width / 2 * taper)):
        vertices += [at - side * w, at + Vector((0, -height, 0)), at + side * w, at + Vector((0, back, 0))]
    faces = [[2 + i, 2 + (i + 1) % 4, 6 + (i + 1) % 4, 6 + i] for i in range(4)]
    faces += [[0, 2 + (i + 1) % 4, 2 + i] for i in range(4)] + [[1, 6 + i, 6 + (i + 1) % 4] for i in range(4)]
    return vertices, faces


def flake(radius, width, height, inner=0.0, branches=((0.45, 0.3), (0.68, 0.22)), arms=6, turn=0.0, taper=0.7, skip=()):
    """The bars of a snowflake that faces the viewer; `branches` are (place on the arm, length), as parts of the radius."""
    bars = []
    for k in range(arms):
        if k in skip:
            continue
        a = turn + 360 * k / arms
        bars.append(bar(polar(inner, a), polar(radius, a), width, height, 0.9, taper))
        for at, long in branches:
            for side in (-60, 60):
                root = polar(radius * at, a)
                bars.append(bar(root, root + polar(radius * long, a + side), width * 0.8, height * 0.86, 0.9, taper))
    return bars


# ---- runes ------------------------------------------------------------------------------------------------------

# Strokes on a sixfold grid, x -1..1 and z -1..1: every slope is 60 degrees or upright.
GLYPHS = (
    (((0, -1), (0, 1)), ((0, 0.45), (0.8, 0.95)), ((0, -0.1), (-0.8, 0.4))),
    (((-0.6, -1), (-0.6, 1)), ((-0.6, 0.15), (0.7, 0.95)), ((-0.6, 0.15), (0.7, -0.65))),
    (((0, -1), (0, 1)), ((0, 1), (0.75, 0.5)), ((0, 1), (-0.75, 0.5)), ((0, -0.3), (0.6, -0.7)), ((0, -0.3), (-0.6, -0.7))),
    (((0, 1), (0.8, 0.45)), ((0.8, 0.45), (0, -0.1)), ((0, -0.1), (-0.8, 0.45)), ((-0.8, 0.45), (0, 1)), ((0, -0.1), (0, -1))),
    (((-0.55, -1), (-0.55, 1)), ((0.55, -1), (0.55, 1)), ((-0.55, 0.4), (0.55, -0.3))),
    (((0.6, 1), (-0.6, 0.25)), ((-0.6, 0.25), (0.6, -0.4)), ((0.6, -0.4), (-0.5, -1))),
    (((-0.7, -1), (-0.7, 1)), ((0.7, -1), (0.7, 1)), ((-0.7, 1), (0.7, 0.05)), ((0.7, 1), (-0.7, 0.05))),
    (((0, -1), (0, 1)), ((-0.8, 0.95), (0.8, 0.0)), ((0.8, 0.95), (-0.8, 0.0))),
    (((-0.5, -1), (-0.5, 1)), ((-0.5, 1), (0.6, 0.35)), ((0.6, 0.35), (0.6, -1))),
    (((0, 1), (0.75, 0.1)), ((0, 1), (-0.75, 0.1)), ((-0.75, 0.1), (0.6, -1)), ((0.75, 0.1), (-0.6, -1))),
)


def rune(index, height, width, thick):
    """The strokes of one glyph, facing the viewer about the origin."""
    half = height / 2
    return [bar(Vector((a[0] * half * 0.72, 0, a[1] * half)), Vector((b[0] * half * 0.72, 0, b[1] * half)), width, thick, 0.6)
            for a, b in GLYPHS[index % len(GLYPHS)]]


# ---- running ----------------------------------------------------------------------------------------------------

def softboxes(middle, radius):
    """Bright cards round the thing, so that facets and silver have something to mirror."""
    made = []
    for at, size, power, colour in (((-1.6, -2.4, 1.6), 1.3, 3.0, (0.75, 0.9, 1)), ((2.4, -1.2, 0.2), 0.7, 2.4, (0.4, 0.65, 1)),
                                    ((0.2, -1.8, -2.2), 0.8, 1.2, (0.3, 0.5, 1)), ((0.6, 2.4, 1.2), 1.4, 2.0, (0.5, 0.85, 1))):
        light = bpy.data.materials.new("Card")
        light.use_nodes = True
        node = next(n for n in light.node_tree.nodes if n.type == "BSDF_PRINCIPLED")
        node.inputs["Emission Color"].default_value = (*colour, 1)
        node.inputs["Emission Strength"].default_value = power
        away = Vector(at)
        bpy.ops.mesh.primitive_plane_add(size=size * radius * 2, location=Vector(middle) + away * radius * 1.7,
                                         rotation=(-away).to_track_quat("-Z", "Y").to_euler())
        card = bpy.context.object
        card.data.materials.append(light)
        card.visible_camera = False
        made.append(card)
    return made


def show(name, objects, views=("front", "three_quarter"), size=640, samples=40, lens=60, focus=None):
    """Preview pictures under the lane's shots folder. `focus` is (x, y, z, size) of the only part to look at."""
    if focus:
        bpy.ops.mesh.primitive_cube_add(size=focus[3], location=focus[:3])
        spot = bpy.context.object
        spot.visible_camera = spot.visible_shadow = spot.visible_diffuse = spot.visible_glossy = spot.visible_transmission = False
        bpy.context.view_layer.update()
        objects = [spot]
    corners = [o.matrix_world @ Vector(c) for o in objects for c in o.bound_box]
    low = Vector(min(c[k] for c in corners) for k in range(3))
    high = Vector(max(c[k] for c in corners) for k in range(3))
    cards = softboxes((low + high) / 2, (high - low).length / 2)
    bpy.context.scene.view_settings.look = "AgX - High Contrast"
    gem = bpy.data.materials.get("Gem")
    if gem:
        # The glow of the preview look hides the cut of the stones.
        next(n for n in gem.node_tree.nodes if n.type == "BSDF_PRINCIPLED").inputs["Emission Strength"].default_value = 0.05
    for look, power in (("Violet", 0.9), ("Rune", 2.0)):
        glow = bpy.data.materials.get(look)
        if glow:
            next(n for n in glow.node_tree.nodes if n.type == "BSDF_PRINCIPLED").inputs["Emission Strength"].default_value = power
    out = os.path.expanduser(f"~/.cache/ice-throne-demo/shots/regalia/{name}")
    icelib.preview(out, views, objects, size, samples, lens)
    for card in cards:
        bpy.data.objects.remove(card)


def run(makers):
    """Makes and exports the assets of a script. Arguments: names to limit it, `draw` for pictures, `dry` for no export."""
    asked = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    flags = {a for a in asked if a in {"draw", "dry"} or "=" in a}
    names = [a for a in asked if a not in flags]
    options = dict(f.split("=", 1) for f in flags if "=" in f)
    for name, make in makers.items():
        if names and name not in names:
            continue
        icelib.reset()
        piece = make()
        objects = piece.objects()
        if "dry" not in flags:
            icelib.export(name, objects, pack="queen")
        else:
            print(name, sum(len(p.vertices) - 2 for o in objects for p in o.data.polygons), "triangles")
        if "draw" in flags:
            views = [tuple(float(x) for x in v.split(",")) if "," in v else v for v in options.get("views", "front;three_quarter").split(";")]
            show(name, objects, views, int(options.get("size", 640)), int(options.get("samples", 40)), float(options.get("lens", 60)),
                 [float(x) for x in options["focus"].split(",")] if "focus" in options else None)
