"""Shapes shared by the throne, the dais, the gothic wall and the galleries.

A Pile gathers plain vertex and face lists by material and becomes one object per material at the end,
so thousands of small carved pieces stay fast. Wall pieces are drawn in the XZ plane and face -Y.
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
SHOTS = "/home/declan/.cache/ice-throne-demo/shots/throne"


def at(x=0, y=0, z=0):
    return Matrix.Translation((x, y, z))


def turn(degrees, axis="Z"):
    return Matrix.Rotation(math.radians(degrees), 4, axis)


def grow(x, y=None, z=None):
    return Matrix.Diagonal((x, x if y is None else y, x if z is None else z, 1))


# Draws XY plans upright: plan x stays x, plan y becomes z, plan z comes toward the viewer (-Y).
UPRIGHT = turn(90, "X")
# Lays a wall piece on the ground: plan x stays x, plan z becomes y, what stood proud points up.
FLOOR = turn(-90, "X")


class Pile:
    """Vertices and faces by material. `space` is applied to everything added while it is set."""

    def __init__(self, seed=1):
        self.parts = {}
        self.rng = random.Random(seed)
        self.space = Matrix.Identity(4)

    def add(self, look, verts, faces, place=None, facing=None):
        """Adds a piece. Closed pieces turn outward by themselves; an open sheet needs `facing`, the way it looks."""
        verts = [Vector(v) for v in verts]
        faces = [tuple(f) for f in faces]
        middle = sum(verts, Vector()) / len(verts)
        total = 0.0
        for f in faces:
            a = verts[f[0]]
            for i in range(1, len(f) - 1):
                n = (verts[f[i]] - a).cross(verts[f[i + 1]] - a)
                total += n.dot(Vector(facing)) if facing is not None else n.dot(a - middle)
        m = self.space @ place if place is not None else self.space
        if (total < 0) != (m.determinant() < 0):
            faces = [f[::-1] for f in faces]
        store = self.parts.setdefault(look, ([], []))
        base = len(store[0])
        store[0].extend(m @ v for v in verts)
        store[1].extend(tuple(i + base for i in f) for f in faces)

    def merge(self, other, place=None, bend=None):
        """Takes in another pile, moved by a matrix or bent by a function of the point."""
        flip = place is not None and place.determinant() < 0
        for look, (verts, faces) in other.parts.items():
            store = self.parts.setdefault(look, ([], []))
            base = len(store[0])
            for v in verts:
                p = place @ v if place is not None else v
                store[0].append(Vector(bend(p)) if bend else p.copy())
            store[1].extend(tuple(i + base for i in (f[::-1] if flip else f)) for f in faces)

    def objects(self, name, sharp=17):
        """One object per material, edges sharper than `sharp` degrees marked, UVs in metres. Cloth stays soft."""
        made = []
        for look, (verts, faces) in self.parts.items():
            mesh = bpy.data.meshes.new(f"{name}_{look}")
            # Round numbers pack to two thirds of the size in git; an eighth of a millimetre is not seen.
            mesh.from_pydata([[round(c * 8192) / 8192 for c in v] for v in verts], [], faces)
            mesh.validate()
            mesh.materials.append(icelib.material(look))
            mesh.polygons.foreach_set("use_smooth", [True] * len(mesh.polygons))
            mesh.set_sharp_from_angle(angle=math.radians(70 if look == "Carpet" else sharp))
            obj = bpy.data.objects.new(mesh.name, mesh)
            bpy.context.scene.collection.objects.link(obj)
            icelib.box_uv(obj)
            made.append(obj)
        return made


# Solids


def loft(rings, close=True, caps=(True, True)):
    """Skins equal rings of points. A ring of one point is a tip."""
    verts, faces, starts = [], [], []
    for ring in rings:
        starts.append(len(verts))
        verts.extend(ring)
    for (a, ra), (b, rb) in zip(zip(starts, rings), zip(starts[1:], rings[1:])):
        n = max(len(ra), len(rb))
        for i in range(n if close else n - 1):
            j = (i + 1) % n
            if len(ra) == 1:
                faces.append((a, b + i, b + j))
            elif len(rb) == 1:
                faces.append((a + i, b, a + j))
            else:
                faces.append((a + i, b + i, b + j, a + j))
    if caps[0] and len(rings[0]) > 2:
        faces.append(tuple(range(starts[0], starts[0] + len(rings[0]))))
    if caps[1] and len(rings[-1]) > 2:
        faces.append(tuple(range(starts[-1] + len(rings[-1]) - 1, starts[-1] - 1, -1)))
    return verts, faces


def box(pile, look, low, high, cut=0.02, place=None):
    """A box between two corners with every edge cut."""
    low, high = Vector(low), Vector(high)
    size = high - low
    cut = min(cut, min(size) * 0.4)
    build = bmesh.new()
    bmesh.ops.create_cube(build, size=1)
    for v in build.verts:
        v.co = Vector((v.co[k] + 0.5) * size[k] + low[k] for k in range(3))
    bmesh.ops.bevel(build, geom=build.edges[:], offset=cut, segments=1, affect="EDGES")
    build.verts.index_update()
    pile.add(look, [v.co.copy() for v in build.verts], [[v.index for v in f.verts] for f in build.faces], place)
    build.free()


def lathe(pile, look, profile, sides=6, place=None, twist=0.0, caps=(True, True), phase=0.0):
    """Turns (radius, height) pairs; six sides make the hexagonal shafts. `twist` is degrees over the whole height."""
    low, high = profile[0][1], profile[-1][1]
    rings = []
    for r, z in profile:
        if r < 1e-5:
            rings.append([Vector((0, 0, z))])
            continue
        spin = math.radians(phase + twist * (z - low) / max(high - low, 1e-6))
        rings.append([Vector((r * math.cos(spin + TAU * i / sides), r * math.sin(spin + TAU * i / sides), z)) for i in range(sides)])
    pile.add(look, *loft(rings, caps=caps), place)


def aim(start, end, roll=0.0):
    """A matrix that carries +Z from start toward end."""
    start, end = Vector(start), Vector(end)
    return at(*start) @ (end - start).to_track_quat("Z", "Y").to_matrix().to_4x4() @ turn(roll)


def crystal(pile, look, start, end, radius, sides=6, tip=0.28, foot=0.72, rough=0.12, edge=0.0, place=None):
    """An ice crystal: a tapered prism that swells to its shoulder and ends in an off-centre cut point.

    `edge` above 0 cuts the long edges, that share of a side, so they catch light on pieces seen close.
    """
    rng = pile.rng
    length = (Vector(end) - Vector(start)).length
    spin = rng.uniform(0, 360)
    angles = []
    for i in range(sides):
        a = TAU * (i + rng.uniform(-rough, rough)) / sides
        angles.extend([a - edge * TAU / sides / 2, a + edge * TAU / sides / 2] if edge else [a])
    reach = [1 + rng.uniform(-rough, rough) for _ in range(sides)]
    n = len(angles)
    per = 2 if edge else 1
    lean = Vector((rng.uniform(-0.35, 0.35), rng.uniform(-0.35, 0.35), 0)) * radius

    def ring(r, z, slant=0.0):
        return [Vector((r * reach[i // per] * math.cos(a), r * reach[i // per] * math.sin(a), z + slant * math.cos(a - spin))) for i, a in enumerate(angles)]

    shoulder = length * (1 - tip)
    rings = [ring(radius * foot, 0), ring(radius, shoulder * 0.62), ring(radius * 0.93, shoulder, radius * 0.55), [lean + Vector((0, 0, length))]]
    pile.add(look, *loft(rings), (place or Matrix.Identity(4)) @ aim(start, end, spin))


def blade_width(t, belly=0.66, foot=0.42):
    """Half width share of a blade at t of its length."""
    return foot + (1 - foot) * t / belly if t < belly else (1 - t) / (1 - belly)


def blade(pile, look, length, width, depth, place, belly=0.66, foot=0.42, tip=0.0, flat=0.42, skew=0.05):
    """A long cut crystal blade up +Z, facing -Y: a flat middle face, two slopes to thin cut edges, a chisel point.

    Its two shoulders stand at different heights (`skew`), as ice breaks.
    """
    rings = []
    for t in (0.0, belly):
        w = blade_width(t, belly, foot)
        half, thick = width / 2 * w, depth / 2 * (0.55 + 0.45 * w)
        lip, inner = min(0.010, half * 0.2), half * flat
        low = skew * length if t else 0
        plan = [(-half, -lip, -low), (-inner, -thick, -low * 0.3), (inner, -thick, low * 0.3), (half, -lip, low), (half, lip, low), (inner, thick, low * 0.3), (-inner, thick, -low * 0.3), (-half, lip, -low)]
        rings.append([Vector((x, y, t * length + z)) for x, y, z in plan])
    rings.append([Vector((tip * width, 0, length))])
    pile.add(look, *loft(rings), place)


def tube(pile, look, path, radii, sides=6, place=None):
    """A bent round bar with its own radius at each point: claws, scrolls, handles. A last radius of 0 is a tip."""
    path = [Vector(p) for p in path]
    rings, side = [], None
    for i, p in enumerate(path):
        t = (path[min(i + 1, len(path) - 1)] - path[max(i - 1, 0)]).normalized()
        side = t.orthogonal().normalized() if side is None else (side - t * side.dot(t)).normalized()
        other = t.cross(side)
        r = radii[i]
        rings.append([p] if r < 1e-5 else [p + (side * math.cos(TAU * k / sides) + other * math.sin(TAU * k / sides)) * r for k in range(sides)])
    pile.add(look, *loft(rings), place)


# Mouldings


def sweep(pile, look, path, profile, up=(0, -1, 0), closed=False, solid=False, place=None, caps=True):
    """Runs a moulding along a path. A profile point (a, b) is `a` to the left of the path seen from `up`, `b` along `up`.

    With up = -Y (walls) an arch drawn from its left foot over to its right foot has its outside at positive a.
    `solid` closes the profile. An open profile is drawn from low `a` to high `a` and shows its face to `up`.
    """
    path, up = [Vector(p) for p in path], Vector(up).normalized()
    # A foot that starts where the arch springs repeats a point, and a span without length has no direction.
    path = [p for i, p in enumerate(path) if not i or (p - path[i - 1]).length > 1e-5]
    n = len(path)
    rows = []
    for i, p in enumerate(path):
        before = path[i - 1] if (i or closed) else None
        after = path[(i + 1) % n] if (i < n - 1 or closed) else None
        ways = [flat_way(b - a, up) for a, b in ((before, p), (p, after)) if a is not None and b is not None]
        normals = [up.cross(w).normalized() for w in ways]
        out = sum(normals, Vector()).normalized()
        miter = 1 / max(out.dot(normals[0]), 0.35)
        rows.append([p + out * a * miter + up * b for a, b in profile])
    m = len(profile)
    verts = [v for row in rows for v in row]
    faces = []
    for i in range(n if closed else n - 1):
        a, b = i * m, ((i + 1) % n) * m
        for k in range(m if solid else m - 1):
            q = (k + 1) % m
            faces.append((a + k, b + k, b + q, a + q))
    if solid and caps and not closed:
        faces.append(tuple(range(m)))
        faces.append(tuple(range((n - 1) * m + m - 1, (n - 1) * m - 1, -1)))
    if solid:
        pile.add(look, verts, faces, place)
    else:
        pile.add(look, verts, faces, place, facing=sheet_normal(verts, faces))


def flat_way(v, up):
    v = v - up * v.dot(up)
    return v.normalized() if v.length > 1e-9 else Vector((1, 0, 0))


def sheet_normal(verts, faces):
    total = Vector()
    for f in faces:
        a = verts[f[0]]
        for i in range(1, len(f) - 1):
            total += (verts[f[i]] - a).cross(verts[f[i + 1]] - a)
    return total if total.length > 1e-9 else Vector((0, -1, 0))


def bar(w, d, cut=None, back=False):
    """The profile of a carved bar: w wide, d proud, front edges cut. Solid when `back`, else open behind."""
    c = cut if cut is not None else min(w, d) * 0.35
    h = w / 2
    return [(-h, 0), (-h, d - c), (-h + c, d), (h - c, d), (h, d - c), (h, 0)]


def vee(w, d):
    """The profile of a carved ridge."""
    return [(-w / 2, 0), (0, d), (w / 2, 0)]


# Plans


def arch(half, spring, rise, foot=None, grow_by=0.0, steps=10):
    """A pointed arch in XZ from the left foot over the point to the right foot. `grow_by` keeps the centres, so orders nest."""
    radius = (half * half + rise * rise) / (2 * half)
    centre = radius - half
    big = radius + grow_by
    top = math.sqrt(max(big * big - centre * centre, 0))
    sweep_to = math.atan2(top, centre)
    right = []
    for i in range(steps + 1):
        a = sweep_to * i / steps
        right.append(Vector((big * math.cos(a) - centre, 0, spring + big * math.sin(a))))
    right[-1].x = 0
    left = [Vector((-p.x, 0, p.z)) for p in right]
    points = left + right[-2::-1]
    if foot is not None:
        points = [Vector((-half - grow_by, 0, foot))] + points + [Vector((half + grow_by, 0, foot))]
    return points


def inside(points, x, z):
    """Whether (x, z) lies in the closed plan."""
    hit = False
    j = len(points) - 1
    for i, p in enumerate(points):
        q = points[j]
        if (p.z > z) != (q.z > z) and x < (q.x - p.x) * (z - p.z) / (q.z - p.z) + p.x:
            hit = not hit
        j = i
    return hit


def clip(path, keep, step=0.04):
    """The runs of a path where keep(x, z) holds."""
    fine = []
    for a, b in zip(path, path[1:]):
        k = max(1, int((b - a).length / step))
        fine.extend(a.lerp(b, i / k) for i in range(k))
    fine.append(path[-1])
    runs, run = [], []
    for p in fine:
        if keep(p.x, p.z):
            run.append(p)
        else:
            if len(run) > 3:
                runs.append(run)
            run = []
    if len(run) > 3:
        runs.append(run)
    return runs


def thin(path, count):
    """The same path with `count` spans."""
    ends = [path[round(i * (len(path) - 1) / count)] for i in range(count + 1)]
    return ends if len(path) > count else path


def ring(radius, steps=48, x=0.0, z=0.0, start=0.0):
    """A circle in XZ, clockwise seen from the front, so its outside is a positive offset."""
    return [Vector((x + radius * math.sin(start - 0 + TAU * i / steps), 0, z + radius * math.cos(start + TAU * i / steps))) for i in range(steps)]


def plate(pile, look, outlines, front, depth, cut=0.02, place=None, back=False):
    """A slab cut to outlines in XZ (the first is the edge, the rest are holes), its face at y = front, going back by depth."""
    curve = bpy.data.curves.new("plate", "CURVE")
    curve.dimensions, curve.fill_mode = "2D", "BOTH"
    curve.bevel_depth, curve.bevel_resolution, curve.offset = cut, 0, -cut
    curve.extrude = max(depth / 2 - cut, 0)
    for line in outlines:
        spline = curve.splines.new("POLY")
        spline.points.add(len(line) - 1)
        for point, p in zip(spline.points, line):
            point.co = (p.x, p.z, 0, 1)
        spline.use_cyclic_u = True
    obj = bpy.data.objects.new("plate", curve)
    mesh = bpy.data.meshes.new_from_object(obj)
    build = bmesh.new()
    build.from_mesh(mesh)
    bmesh.ops.remove_doubles(build, verts=build.verts[:], dist=0.0002)
    bmesh.ops.dissolve_degenerate(build, dist=0.0002, edges=build.edges[:])
    if not back:
        gone = [f for f in build.faces if all(v.co.z < -depth / 2 + 1e-4 for v in f.verts)]
        bmesh.ops.delete(build, geom=gone, context="FACES")
    build.verts.index_update()
    verts = [Vector((v.co.x, front + depth / 2 - v.co.z, v.co.y)) for v in build.verts]
    faces = [[v.index for v in f.verts] for f in build.faces]
    build.free()
    bpy.data.objects.remove(obj)
    bpy.data.curves.remove(curve)
    bpy.data.meshes.remove(mesh)
    fronts = [f for f in faces if all(abs(verts[i].y - front) < 1e-3 for i in f)]
    # Sheets are judged by their front face alone.
    if fronts and sheet_normal(verts, fronts).y > 0:
        faces = [f[::-1] for f in faces]
    store = Pile()
    store.parts[look] = (verts, faces)
    whole = pile.space @ place if place is not None else pile.space
    pile.merge(store, whole)


# Ornament, all drawn on a wall at y = 0 facing -Y


def stroke(pile, look, a, b, width, height, place=None):
    """A carved ridge from a to b (x, z pairs) with pointed ends, for snowflakes and runes."""
    a, b = Vector((a[0], 0, a[1])), Vector((b[0], 0, b[1]))
    way = (b - a).normalized()
    side = Vector((-way.z, 0, way.x)) * width / 2
    pull = way * min(width * 0.6, (b - a).length * 0.4)
    lift = Vector((0, -height, 0))
    verts = [a, a + pull + side, b - pull + side, b, b - pull - side, a + pull - side, a + pull + lift, b - pull + lift]
    faces = [(0, 1, 6), (1, 2, 7, 6), (2, 3, 7), (3, 4, 7), (4, 5, 6, 7), (5, 0, 6)]
    pile.add(look, verts, faces, place, facing=(0, -1, 0))


FLAKES = {
    # Where the side branches leave each arm, and how long they are, as shares of the arm.
    "fern": [(0.34, 0.24), (0.52, 0.34), (0.70, 0.26), (0.85, 0.14)],
    "star": [(0.45, 0.42), (0.74, 0.22)],
    "plate": [(0.60, 0.30), (0.80, 0.18)],
}


def flake(pile, look, radius, kind="fern", width=0.03, height=0.02, place=None, arms=range(6), core=True):
    """A six-armed snowflake of carved ridges."""
    for arm in arms:
        t = math.radians(90 - 60 * arm)
        way, tilt = (math.cos(t), math.sin(t)), math.radians(60)
        stroke(pile, look, (0, 0), (way[0] * radius, way[1] * radius), width, height, place)
        for where, reach in FLAKES[kind]:
            root = (way[0] * radius * where, way[1] * radius * where)
            for s in (-1, 1):
                a = t + s * tilt
                stroke(pile, look, root, (root[0] + math.cos(a) * radius * reach, root[1] + math.sin(a) * radius * reach), width * 0.8, height * 0.85, place)
    if core:
        lathe(pile, look, [(radius * 0.13, 0), (radius * 0.10, height * 1.3), (radius * 0.04, height * 1.7)], 6, (place or Matrix.Identity(4)) @ UPRIGHT, caps=(False, True), phase=30)


def hung_flake(pile, look, radius, kind, width, height, place):
    """A flake that hangs free, carved on both sides."""
    flake(pile, look, radius, kind, width, height, place)
    flake(pile, look, radius, kind, width, height, place @ turn(180))


# Invented signs cut like broken snowflakes, on a grid 2 wide and 4 high: lists of strokes.
RUNES = [
    [((1, 0), (1, 4)), ((1, 0.6), (0, 1.6)), ((1, 0.6), (2, 1.6)), ((1, 2.0), (0, 3.0)), ((1, 2.0), (2, 3.0))],
    [((0.3, 0), (0.3, 4)), ((0.3, 0.4), (1.8, 1.5)), ((0.3, 1.6), (1.8, 2.7)), ((0.3, 2.8), (1.8, 3.9))],
    [((0, 2.5), (1, 3.7)), ((1, 3.7), (2, 2.5)), ((0, 1.1), (1, 2.3)), ((1, 2.3), (2, 1.1)), ((1, 0), (1, 1.1))],
    [((1, 4), (2, 3)), ((2, 3), (2, 1)), ((2, 1), (1, 0)), ((1, 0), (0, 1)), ((0, 1), (0, 2.2)), ((1, 1.2), (1, 2.8))],
    [((0, 0), (0, 4)), ((2, 0), (2, 4)), ((0, 1.0), (1, 2.2)), ((1, 2.2), (2, 1.0)), ((1, 2.8), (1, 4))],
    [((0, 0.2), (2, 2.8)), ((2, 0.2), (0, 2.8)), ((0, 3.8), (2, 3.8))],
    [((0, 1.8), (1, 3.8)), ((1, 3.8), (2, 1.8)), ((2, 1.8), (0, 1.8)), ((0.5, 0), (0.5, 1.2)), ((1.5, 0), (1.5, 1.2))],
    [((0, 4), (2, 4)), ((0, 4), (2, 0)), ((2, 4), (0, 0)), ((0, 0), (2, 0))],
    [((1, 0), (1, 4)), ((1, 2.8), (2, 3.9)), ((1, 2.8), (2, 1.7)), ((1, 1.2), (0, 0.1)), ((1, 1.2), (0, 2.3))],
    [((0, 4), (1, 2.6)), ((2, 4), (1, 2.6)), ((1, 2.6), (1, 1.4)), ((1, 1.4), (0, 0)), ((1, 1.4), (2, 0)), ((0.2, 2), (1.8, 2))],
]


def rune(pile, which, height, place, look="Rune", width=None, lift=0.006):
    """One rune, its middle at the origin of `place`."""
    k = height / 4
    for a, b in RUNES[which % len(RUNES)]:
        stroke(pile, look, ((a[0] - 1) * k, (a[1] - 2) * k), ((b[0] - 1) * k, (b[1] - 2) * k), width or height * 0.105, lift, place)


def runes(pile, count, height, step, place, first=0, look="Rune"):
    """A line of runes centred on the origin of `place`."""
    for i in range(count):
        rune(pile, first + i * 3 + i // 3, height, place @ at(x=(i - (count - 1) / 2) * step), look)


def rime(pile, path, spread, size, count, up=(0, 0, 1), look="Frost", place=None):
    """Hoarfrost: many small spikes that stand along a path."""
    rng = pile.rng
    path = [Vector(p) for p in path]
    lengths = [(b - a).length for a, b in zip(path, path[1:])]
    whole = sum(lengths)
    for _ in range(count):
        d = rng.uniform(0, whole)
        for (a, b), l in zip(zip(path, path[1:]), lengths):
            if d <= l or l == lengths[-1]:
                p = a.lerp(b, min(d / l, 1) if l else 0)
                break
            d -= l
        p = p + Vector(rng.uniform(-spread, spread) for _ in range(3))
        way = (Vector(up) + Vector(rng.gauss(0, 0.45) for _ in range(3))).normalized()
        s = size * rng.uniform(0.45, 1.0) ** 1.5
        lathe(pile, look, [(s * 0.2, 0), (s * 0.13, s * 0.6), (0, s)], 4, (place or Matrix.Identity(4)) @ aim(p, p + way), caps=(False, False))


def icicles(pile, a, b, count, longest, look="Ice", radius=None, place=None):
    """Icicles that hang from the line a to b."""
    a, b, rng = Vector(a), Vector(b), pile.rng
    for i in range(count):
        p = a.lerp(b, (i + rng.uniform(0.15, 0.85)) / count)
        l = longest * rng.uniform(0.25, 1) ** 1.4
        r = radius or 0.02 + l * 0.055
        lathe(pile, look, [(0, -l), (r * 0.4, -l * 0.55), (r, 0.0)], 5, (place or Matrix.Identity(4)) @ at(*p), caps=(False, False))


def cluster(pile, look, middle, spread, height, count, radius, lean=0.5, place=None, edge=0.0, away=(0, 0, 0)):
    """Crystals that grow from one root: the tallest in the middle, the outer ones shorter and leaning out."""
    rng, middle = pile.rng, Vector(middle)
    for i in range(count):
        share = (i / max(count - 1, 1)) ** 0.7
        a = i * 2.39996 + rng.uniform(-0.3, 0.3)
        out = Vector((math.cos(a), math.sin(a), 0))
        foot = middle + out * spread * share * 0.6
        tall = height * (1 - 0.62 * share) * rng.uniform(0.85, 1.1)
        way = (Vector((0, 0, 1)) + out * lean * share + Vector(away)).normalized()
        crystal(pile, look, foot - way * 0.03, foot + way * tall, radius * (1 - 0.45 * share), tip=rng.uniform(0.2, 0.4), place=place, edge=edge)


# Showing


def person(x=0, y=0, z=0, height=1.8, look="Skin"):
    """A stand-in for scale. Never exported."""
    pile = Pile()
    k = height / 1.8
    lathe(pile, look, [(0.10, 0), (0.17, 0.5), (0.16, 0.95), (0.22, 1.42), (0.07, 1.5), (0.11, 1.62), (0.10, 1.74), (0, 1.8)], 12, at(x, y, z) @ grow(k))
    return pile.objects("person")


def look(out, eye, target, lens=35, size=(640, 640), samples=40, lamps=(), haze=(0.003, 0.008, 0.02)):
    """A picture from a real eye point. Lamps are (place, watts, colour, size)."""
    scene = bpy.context.scene
    scene.render.engine = "CYCLES"
    scene.cycles.device = "CPU"
    scene.cycles.samples = samples
    scene.cycles.use_denoising = True
    scene.render.threads_mode, scene.render.threads = "FIXED", 6
    scene.render.resolution_x, scene.render.resolution_y = size
    scene.view_settings.view_transform = "AgX"
    world = bpy.data.worlds.new("Look")
    world.use_nodes = True
    back = next(n for n in world.node_tree.nodes if n.type == "BACKGROUND")
    back.inputs[0].default_value = (*haze, 1)
    scene.world = world
    made = []
    for place, watts, colour, wide in lamps:
        light = bpy.data.lights.new("Look", "AREA")
        light.energy, light.color, light.size = watts, colour, wide
        lamp = bpy.data.objects.new("Look", light)
        lamp.location = place
        lamp.rotation_euler = (Vector(target) - Vector(place)).to_track_quat("-Z", "Y").to_euler()
        scene.collection.objects.link(lamp)
        made.append(lamp)
    camera = bpy.data.objects.new("Look", bpy.data.cameras.new("Look"))
    camera.data.lens, camera.data.clip_end = lens, 500
    camera.location = eye
    camera.rotation_euler = (Vector(target) - Vector(eye)).to_track_quat("-Z", "Y").to_euler()
    scene.collection.objects.link(camera)
    scene.camera = camera
    made.append(camera)
    os.makedirs(SHOTS, exist_ok=True)
    scene.render.filepath = os.path.join(SHOTS, out + ".png")
    bpy.ops.render.render(write_still=True)
    print("PREVIEW", scene.render.filepath)
    for obj in made:
        bpy.data.objects.remove(obj)


def wants(name):
    """Whether the word stands after -- on the command line. No words at all means export only."""
    return name in sys.argv[sys.argv.index("--") + 1 :] if "--" in sys.argv else False
