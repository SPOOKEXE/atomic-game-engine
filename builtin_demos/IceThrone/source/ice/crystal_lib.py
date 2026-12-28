"""Crystals as solids cut by planes, for the crystal_*.py scripts.

A real crystal is a convex body whose faces lie at uneven distances from its axis. So each one here starts as a box and
is cut plane by plane, and each edge gets a narrow cut of its own that catches the light. No boolean, no bevel tool.
"""
import math
import os
import random
import sys

import bpy
from mathutils import Matrix, Quaternion, Vector

import icelib

SHOTS = os.path.expanduser("~/.cache/ice-throne-demo/shots/crystal")
UP = Vector((0, 0, 1))
# {look: function(material)} for looks whose preview needs more than one colour. Painted after the export.
PAINTERS = {}
# The pale half of a cut stone has a look in the engine but none in the preview of icelib.
icelib.LOOKS.setdefault("GemPale", ((0.44, 0.76, 1.0), 0.03, 0.25, 0.35, 0.0))


class Solid:
    """A convex body: polygons that turn outward, each with a tag ('side', 'tip', 'edge', 'cut', ...)."""

    def __init__(self, faces):
        self.faces = faces

    @staticmethod
    def box(low, high):
        (a, b, c), (d, e, f) = low, high
        p = [Vector(v) for v in ((a, b, c), (d, b, c), (d, e, c), (a, e, c), (a, b, f), (d, b, f), (d, e, f), (a, e, f))]
        order = ((0, 3, 2, 1), (4, 5, 6, 7), (0, 1, 5, 4), (1, 2, 6, 5), (2, 3, 7, 6), (3, 0, 4, 7))
        return Solid([([p[i] for i in quad], "box") for quad in order])

    def clip(self, normal, distance, tag):
        """Keeps what lies below the plane and closes the cut with a face of that tag. Returns that face or None."""
        kept, rim = [], []
        for points, name in self.faces:
            heights = [normal.dot(p) - distance for p in points]
            if max(heights) <= 1e-7:
                kept.append((points, name))
                continue
            if min(heights) >= -1e-7:
                continue
            out = []
            for i, p in enumerate(points):
                q, h, k = points[i - 1], heights[i], heights[i - 1]
                if (h > 0) != (k > 0):
                    cross = q.lerp(p, k / (k - h))
                    out.append(cross)
                    rim.append(cross)
                if h <= 0:
                    out.append(p)
            if len(out) > 2:
                kept.append((out, name))
        self.faces = kept
        cap = _ordered(rim, normal)
        if cap:
            kept.append((cap, tag))
        return cap

    def moved(self, matrix):
        return Solid([([matrix @ p for p in points], tag) for points, tag in self.faces])

    def planes(self):
        """The (normal, distance) of every face; a point below all of them is inside."""
        out = []
        for points, _ in self.faces:
            normal = _normal(points)
            out.append((normal, normal.dot(points[0])))
        return out

    def copy(self):
        return Solid(list(self.faces))

    def chamfer(self, width, least=math.radians(16), tag="edge", skip=("base", "cut")):
        """A narrow cut along each edge that turns by more than `least`."""
        edges = {}
        for points, name in self.faces:
            if name in skip:
                continue
            normal = _normal(points)
            for i, p in enumerate(points):
                q = points[i - 1]
                if (p - q).length > width * 0.6:
                    edges.setdefault(frozenset((_key(p), _key(q))), []).append((normal, p))
        for shared in edges.values():
            if len(shared) != 2:
                continue
            (n, p), (m, _) = shared
            turn = n.angle(m, 0)
            if turn < least:
                continue
            middle = (n + m).normalized()
            self.clip(middle, middle.dot(p) - width / 2 * math.tan(turn / 2), tag)
        return self


def _key(p):
    return (round(p.x, 5), round(p.y, 5), round(p.z, 5))


def _normal(points):
    total = Vector()
    for i, p in enumerate(points):
        total += points[i - 1].cross(p)
    return total.normalized()


def _ordered(points, normal):
    """The corners of a convex cut face, turned to look along the normal."""
    seen = {}
    for p in points:
        seen.setdefault(_key(p), p)
    points = list(seen.values())
    if len(points) < 3:
        return None
    middle = sum(points, Vector()) / len(points)
    right = normal.orthogonal().normalized()
    ahead = normal.cross(right)
    points.sort(key=lambda p: math.atan2((p - middle).dot(ahead), (p - middle).dot(right)))
    return points


def aim(direction, spin=0.0, at=(0, 0, 0)):
    """The matrix that lays +Z along the direction, turned by `spin` round it."""
    turn = UP.rotation_difference(Vector(direction).normalized()) @ Quaternion(UP, spin)
    return Matrix.Translation(Vector(at)) @ turn.to_matrix().to_4x4()


def crystal(rng, length, radius, sharp=0.42, taper=0.05, chips=2, sink=0.0, shear=0.35, sides=6):
    """A six-sided prism along +Z with uneven sides, a sheared point at `length` and chipped edges.

    `sharp` is the half angle of the point in radians, `taper` how much the sides lean in, `shear` how far the point sits
    off the axis in radii.
    """
    solid = Solid.box((-3 * radius, -3 * radius, -sink), (3 * radius, 3 * radius, length * 1.2))
    solid.faces[0] = (solid.faces[0][0], "base")
    turn = rng.uniform(0, math.tau)
    angles, reach = [], []
    for k in range(sides):
        angle = k * math.tau / sides + rng.uniform(-0.13, 0.13)
        lean = taper * rng.uniform(0.4, 1.6)
        normal = Vector((math.cos(angle), math.sin(angle), lean)).normalized()
        distance = radius * rng.uniform(0.72, 1.02)
        solid.clip(normal, distance, "side")
        angles.append(angle)
        reach.append(distance)
    off, way = radius * shear * rng.uniform(0.4, 1.0), rng.uniform(0, math.tau)
    apex = Vector((math.cos(way) * off, math.sin(way) * off, length))
    # Three faces of the point rule and three stay small, as in quartz.
    first = rng.randrange(2)
    for k, angle in enumerate(angles):
        small = (k + first) % 2
        half = sharp * rng.uniform(0.85, 1.2) * (1.0 if small else 1.15)
        normal = Vector((math.cos(angle) * math.cos(half), math.sin(angle) * math.cos(half), math.sin(half)))
        solid.clip(normal, normal.dot(apex) + radius * (rng.uniform(0.05, 0.22) if small else rng.uniform(0, 0.05)), "tip")
    for k in range(chips):
        # A plane cuts a convex body to its end, so a chip is either almost upright or steep and close to the point.
        angle = angles[rng.randrange(sides)] + math.pi / sides
        upright = k % 3 != 2
        tilt = rng.uniform(-0.05, 0.05) if upright else rng.uniform(0.35, 0.7)
        height = length * (0.5 if upright else rng.uniform(0.7, 0.85))
        normal = Vector((math.cos(angle) * math.cos(tilt), math.sin(angle) * math.cos(tilt), math.sin(tilt)))
        corner = Vector((math.cos(angle) * radius, math.sin(angle) * radius, height))
        solid.clip(normal, normal.dot(corner) - radius * rng.uniform(0.02, 0.12), "chip")
    return solid.moved(Matrix.Rotation(turn, 4, "Z"))


def shard(rng, length, radius, ends=0.30, sides=6, flat=0.62):
    """A crystal with a point at both ends and an uneven belt, middle at the origin."""
    solid = Solid.box((-2 * radius, -2 * radius, -length), (2 * radius, 2 * radius, length))
    belt = rng.uniform(-0.05, 0.16) * length
    angles = [k * math.tau / sides + rng.uniform(-0.2, 0.2) for k in range(sides)]
    for angle in angles:
        lean = rng.uniform(-0.07, 0.07)
        normal = Vector((math.cos(angle), math.sin(angle), lean)).normalized()
        solid.clip(normal, radius * rng.uniform(0.74, 1.0) + normal.z * belt, "side")
    for sign in (1, -1):
        apex = Vector((rng.uniform(-0.3, 0.3) * radius, rng.uniform(-0.3, 0.3) * radius, sign * length / 2))
        for k, angle in enumerate(angles):
            half = ends * rng.uniform(0.75, 1.3)
            normal = Vector((math.cos(angle) * math.cos(half), math.sin(angle) * math.cos(half), sign * math.sin(half)))
            solid.clip(normal, normal.dot(apex) + radius * (rng.uniform(0.0, 0.16) if k % 2 else 0.0), "tip")
    return solid.moved(Matrix.Diagonal((1, flat, 1, 1)))


def rock(rng, radii, cuts=15, rough=0.2):
    """A hewn lump inside an ellipsoid, middle at the origin."""
    a, b, c = radii
    solid = Solid.box((-2 * a, -2 * b, -2 * c), (2 * a, 2 * b, 2 * c))
    golden = math.pi * (3 - math.sqrt(5))
    start = rng.uniform(0, math.tau)
    for k in range(cuts):
        z = 1 - 2 * (k + 0.5) / cuts
        ring = math.sqrt(1 - z * z)
        normal = Vector((math.cos(start + golden * k) * ring, math.sin(start + golden * k) * ring, z))
        normal = (normal + Vector([rng.uniform(-0.32, 0.32) for _ in range(3)])).normalized()
        support = math.sqrt((a * normal.x) ** 2 + (b * normal.y) ** 2 + (c * normal.z) ** 2)
        solid.clip(normal, support * rng.uniform(0.92 - rough, 0.94), "side")
    return solid


def hewn(rng, dark=0.3, frost=0.8):
    """Looks for a hewn block: snow lies on what faces up, some facets are deep ice."""
    def look(normal, tag):
        if normal.z > frost:
            return "Frost"
        return "Ice" if tag == "edge" or rng.random() > dark else "IceDark"
    return look


def facets(rng, body):
    """Looks for one crystal: a side or two of deep ice and a pale face at the point, so its form reads in flat light."""
    if body != "Ice":
        return body
    sides = [0]

    def look(_, tag):
        sides[0] += 1
        if tag == "tip":
            return "Frost" if rng.random() < 0.22 else "Ice"
        return "IceDark" if tag in ("side", "chip") and sides[0] % 3 == 0 and rng.random() < 0.8 else "Ice"
    return look


class Build:
    """Gathers faces by material and makes one mesh each for the flat and the smooth ones."""

    def __init__(self):
        self.parts = {}
        # A pale bevel thinner than a pixel breaks into dots. This is the least width in metres that wears its own look;
        # what hangs far away asks for more. Below half of it a crystal has no bevel at all.
        self.least_edge = 0.009

    def face(self, name, points, uvs, smooth=False):
        self.parts.setdefault((name, smooth), []).append((points, uvs))

    def solid(self, solid, body="Ice", edge=None, axis=UP, metres=1.0, drop=("base", "cut")):
        """Adds a solid. UVs run along the axis of the crystal, in metres. `body` may be a function (normal, tag) -> look."""
        axis = Vector(axis).normalized()
        for points, tag in solid.faces:
            if tag in drop:
                continue
            normal = _normal(points)
            along = axis - normal * axis.dot(normal)
            along = along.normalized() if along.length > 0.05 else normal.orthogonal().normalized()
            across = along.cross(normal)
            uvs = [(p.dot(across) / metres, p.dot(along) / metres) for p in points]
            look = body(normal, tag) if callable(body) else body
            self.face(edge if edge and tag == "edge" else look, points, uvs)

    def plate(self, solid, normal, distance, name="Frost", shrink=0.86):
        """A fracture plane inside a clear solid, seen from both sides."""
        cap = solid.copy().clip(normal, distance, "plate")
        if not cap:
            return
        middle = sum(cap, Vector()) / len(cap)
        points = [middle + (p - middle) * shrink for p in cap]
        uvs = [(p.x, p.z) for p in points]
        self.face(name, points, uvs)
        # The far side lies a little deeper, so the two never share corners.
        self.face(name, [p - normal * 0.003 for p in points[::-1]], uvs[::-1])

    def objects(self, smooth_angle=38):
        made = []
        for (name, smooth), faces in self.parts.items():
            points, index, polygons, uvs, known = [], {}, [], [], set()
            for corners, uv in faces:
                ring, ring_uv = [], []
                for p, t in zip(corners, uv):
                    at = index.setdefault(_key(p), len(points))
                    if at == len(points):
                        points.append(p)
                    if at not in ring:
                        ring.append(at)
                        ring_uv.append(t)
                # Two slivers of one bevel can close on the same corners.
                if len(ring) > 2 and frozenset(ring) not in known:
                    known.add(frozenset(ring))
                    polygons.append(ring)
                    uvs.extend(ring_uv)
            mesh = bpy.data.meshes.new(name)
            mesh.from_pydata(points, [], polygons)
            layer = mesh.uv_layers.new(name="UVMap")
            layer.data.foreach_set("uv", [c for uv in uvs for c in uv])
            mesh.polygons.foreach_set("use_smooth", [smooth] * len(mesh.polygons))
            if smooth:
                mesh.set_sharp_from_angle(angle=math.radians(smooth_angle))
            mesh.materials.append(icelib.material(name))
            if mesh.validate():
                print(f"REPAIRED {name}: the mesh had faces Blender does not accept")
            obj = bpy.data.objects.new(name + ("Smooth" if smooth else ""), mesh)
            bpy.context.scene.collection.objects.link(obj)
            made.append(obj)
        return made


def standing(rng, build, at, direction, length, radius, body="Ice", edge=None, keep=None, bevel=0.05, plates=0, twin=0.0, **shape):
    """One crystal that grows from `at` along `direction`. `keep` is a (normal, distance) plane that trims its foot."""
    direction = Vector(direction).normalized()
    place = aim(direction, rng.uniform(0, math.tau), at)
    shape.setdefault("sink", length * 0.12)
    solid = crystal(rng, length, radius, **shape)
    width = radius * bevel
    if width > build.least_edge / 2:
        solid.chamfer(width)
    if width < build.least_edge:
        edge = None
    solid = solid.moved(place)
    if keep:
        solid.clip(keep[0], keep[1], "cut")
    build.solid(solid, facets(rng, body), edge, direction)
    for k in range(plates):
        tilt = (direction + Vector([rng.uniform(-0.9, 0.9) for _ in range(3)])).normalized()
        point = Vector(at) + direction * length * (0.22 + 0.6 * (k + rng.random()) / plates)
        build.plate(solid, tilt, tilt.dot(point))
    if rng.random() < twin:
        # A shorter twin grown into the side, almost in line.
        way = place.to_3x3() @ Vector((1, 0, 0))
        way.rotate(Quaternion(direction, rng.uniform(0, math.tau)))
        shape["sink"] = length * 0.05
        standing(rng, build, Vector(at) + way * radius * 0.72, direction + way * rng.uniform(0.0, 0.05),
                 length * rng.uniform(0.45, 0.78), radius * rng.uniform(0.45, 0.7), body, edge, keep, bevel, **shape)
    return solid


def finish(name, build, views=("three_quarter",), budget=None, size=760, stage=None):
    """Exports the asset. With `--preview` it is drawn as well, on a dark "floor" or before a "wall"."""
    objects = build.objects()
    icelib.export(name, objects, budget=budget)
    if "--preview" not in arguments():
        return
    if stage:
        plane = bpy.data.meshes.new("Stage")
        far = 40
        corners = [(-far, -far, -0.002), (far, -far, -0.002), (far, far, -0.002), (-far, far, -0.002)]
        plane.from_pydata([c if stage == "floor" else (c[0], 0.002, c[1]) for c in corners], [], [(0, 1, 2, 3)])
        plane.materials.append(icelib.material("IceDark"))
        bpy.context.scene.collection.objects.link(bpy.data.objects.new("Stage", plane))
    # The frame of icelib fits a ball round the asset; the border cuts the empty rim away.
    render = bpy.context.scene.render
    render.use_border = render.use_crop_to_border = True
    render.border_min_x = render.border_min_y = 0.13
    render.border_max_x = render.border_max_y = 0.87
    for material in bpy.data.materials:
        if material.name in PAINTERS:
            PAINTERS[material.name](material)
    icelib.preview(os.path.join(SHOTS, name), views, objects, size=size, samples=24)


def arguments():
    return sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []


# Another roll of the dice for assets whose first one was poor, or made a shape the engine's convex hull hangs on.
ROLLS = {"boulder-c": 2, "ceiling-b": 2, "cluster-b": 2, "cluster-c": 2, "frost-spikes": 3}


def run(table):
    """Makes each asset of the table {name: function(rng, build) -> finish options}, or only those named on the line."""
    wanted = [a for a in arguments() if not a.startswith("--")]
    for name, make in table.items():
        if wanted and name not in wanted:
            continue
        icelib.reset()
        build = Build()
        options = make(random.Random(f"{name} {ROLLS[name]}" if name in ROLLS else name), build) or {}
        finish(name, build, **options)
