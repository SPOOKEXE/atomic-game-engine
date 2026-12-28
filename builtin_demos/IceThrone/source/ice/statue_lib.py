"""Sculpting by distance fields for the statue scripts.

A field takes points (n, 3) and gives distances, negative inside. `Sculpt` blends and cuts fields, `carve` turns one into a
mesh by dual contouring, which keeps the creases of plates and folds sharp, then thins it to a budget. Sheets, locks, lathes
and shards are made as plain meshes. Shapes are built with the front at -Y, left at +X and up at +Z.
"""
import math
import os

os.environ.setdefault("OPENBLAS_NUM_THREADS", "1")  # the products here are small; threads only wait for each other

import bmesh
import bpy
import numpy as np

import icelib

BLOCK = 8
CHUNK = 4000
REACH = 0.16  # beyond this from its box a field answers with the distance to the box


def vec(*values):
    return np.array(values, dtype=np.float64)


def unit(v):
    v = np.asarray(v, dtype=np.float64)
    return v / max(np.linalg.norm(v), 1e-12)


def dot(a, b):
    """Row by row products of two (n, 3) arrays."""
    return a[:, 0] * b[:, 0] + a[:, 1] * b[:, 1] + a[:, 2] * b[:, 2]


_seen = [None, None, None]


def extent(p):
    """The box of the points, kept for the last array asked about: every shape of a sculpt asks for the same one."""
    if _seen[0] is not p:
        flat = np.ascontiguousarray(p.T)
        _seen[:] = p, flat.min(1), flat.max(1)
    return _seen[1], _seen[2]


def spin(axis, degrees):
    """The rotation matrix about an axis."""
    x, y, z = unit(axis)
    c, s = math.cos(math.radians(degrees)), math.sin(math.radians(degrees))
    k = np.array([[0, -z, y], [z, 0, -x], [-y, x, 0]])
    return np.eye(3) + s * k + (1 - c) * k @ k


class Frame:
    """A place and turn. `at` maps local points to the world, `into` maps world points to local ones."""

    def __init__(self, origin=(0, 0, 0), turn=None):
        self.origin = np.asarray(origin, dtype=np.float64)
        self.turn = np.eye(3) if turn is None else np.asarray(turn, dtype=np.float64)

    def at(self, p):
        return np.asarray(p, dtype=np.float64) @ self.turn.T + self.origin

    def way(self, v):
        return self.turn @ np.asarray(v, dtype=np.float64)

    def into(self, p):
        return (p - self.origin) @ self.turn


def aim(origin, along, side=(1, 0, 0)):
    """A frame whose +Z runs along a direction and whose +X stays near `side`."""
    z = unit(along)
    x = unit(np.asarray(side, dtype=np.float64) - z * np.dot(side, z))
    return Frame(origin, np.stack([x, np.cross(z, x), z], axis=1))


class Field:
    """A distance function with the box it lives in, so far points cost nothing."""

    def __init__(self, fn, low, high):
        self.fn, self.low, self.high = fn, np.asarray(low, dtype=np.float64), np.asarray(high, dtype=np.float64)

    def __call__(self, p):
        low, high = extent(p)
        gap = np.maximum(np.maximum(self.low - high, low - self.high), 0)
        apart = math.sqrt(gap @ gap)
        if apart > REACH:
            return np.full(len(p), apart)
        away = np.maximum(np.maximum(self.low - p, p - self.high), 0)
        far = np.sqrt(dot(away, away))
        near = far < REACH
        if near.all():
            return self.fn(p)
        out = far + 0.0
        if near.any():
            out[near] = self.fn(p[near])
        return out


def smin(a, b, k):
    if k <= 0:
        return np.minimum(a, b)
    h = np.maximum(k - np.abs(a - b), 0) / k
    return np.minimum(a, b) - h * h * k * 0.25


class Sculpt:
    """Fields joined in order: `add` melts one on with a fillet of size k, `cut` carves it away, `keep` clips to it."""

    def __init__(self):
        self.ops = []
        self.low, self.high = np.full(3, 1e9), np.full(3, -1e9)

    def add(self, field, k=0.03):
        self.ops.append(("add", field, k))
        self.low, self.high = np.minimum(self.low, field.low), np.maximum(self.high, field.high)
        return self

    def cut(self, field, k=0.0):
        self.ops.append(("cut", field, k))
        return self

    def keep(self, field, k=0.0):
        self.ops.append(("keep", field, k))
        return self

    def __call__(self, p):
        d = np.full(len(p), 1e3)
        for op, field, k in self.ops:
            if op == "add":
                d = smin(d, field(p), k)
            elif op == "cut":
                d = -smin(-d, field(p), k)
            else:
                d = -smin(-d, -field(p), k)
        return d


def ball(centre, radii, turn=None):
    """An ellipsoid."""
    centre, radii = np.asarray(centre, dtype=np.float64), np.broadcast_to(np.asarray(radii, dtype=np.float64), 3)
    turn = np.eye(3) if turn is None else turn
    reach = np.sqrt(((turn * radii) ** 2).sum(1))

    def fn(p):
        q = (p - centre) @ turn
        a = q / radii
        b = a / radii
        k0, k1 = np.sqrt(dot(a, a)), np.sqrt(dot(b, b))
        return np.where(k0 < 0.05, -radii.min(), k0 * (k0 - 1) / np.maximum(k1, 1e-9))

    return Field(fn, centre - reach, centre + reach)


def halfspace(point, normal):
    """Everything behind a plane whose normal points out."""
    point, normal = np.asarray(point, dtype=np.float64), unit(normal)
    return Field(lambda p: (p - point) @ normal, np.full(3, -1e9), np.full(3, 1e9))


def box(frame, half, soft=0.0):
    """A box in a frame."""
    half = np.asarray(half, dtype=np.float64)
    reach = np.abs(frame.turn) @ half

    def fn(p):
        q = np.abs(frame.into(p)) - (half - soft)
        out = np.maximum(q, 0)
        return np.sqrt(dot(out, out)) + np.minimum(np.maximum(np.maximum(q[:, 0], q[:, 1]), q[:, 2]), 0) - soft

    return Field(fn, frame.origin - reach, frame.origin + reach)


def polygon(points):
    """The signed distance to a closed outline in 2D, as a function of two arrays."""
    pts = np.asarray(points, dtype=np.float64)

    def fn(x, y):
        d = np.full(len(x), 1e9)
        sign = np.ones(len(x))
        for i in range(len(pts)):
            a, b = pts[i], pts[i - 1]
            ex, ey = b - a
            wx, wy = x - a[0], y - a[1]
            t = np.clip((wx * ex + wy * ey) / max(ex * ex + ey * ey, 1e-12), 0, 1)
            d = np.minimum(d, (wx - ex * t) ** 2 + (wy - ey * t) ** 2)
            c0, c1, c2 = y >= a[1], y < b[1], ex * wy > ey * wx
            sign = np.where((c0 & c1 & c2) | (~c0 & ~c1 & ~c2), -sign, sign)
        return sign * np.sqrt(d)

    fn.low, fn.high = pts.min(0), pts.max(0)
    return fn


def prism(frame, points, half):
    """An outline in a frame's XY plane, `half` thick each way along its Z."""
    outline = polygon(points)
    corners = np.array([[x, y, z] for x in (outline.low[0], outline.high[0]) for y in (outline.low[1], outline.high[1]) for z in (-half, half)])
    world = frame.at(corners)

    def fn(p):
        q = frame.into(p)
        return np.maximum(outline(q[:, 0], q[:, 1]), np.abs(q[:, 2]) - half)

    return Field(fn, world.min(0), world.max(0))


def turned(frame, points):
    """An outline of (radius, height) points turned about a frame's Z."""
    outline = polygon(points)
    r = outline.high[0]
    corners = np.array([[x, y, z] for x in (-r, r) for y in (-r, r) for z in (outline.low[1], outline.high[1])])
    world = frame.at(corners)

    def fn(p):
        q = frame.into(p)
        return outline(np.hypot(q[:, 0], q[:, 1]), q[:, 2])

    return Field(fn, world.min(0), world.max(0))


def spline(points, count):
    """Rows of numbers sampled evenly along a Catmull-Rom curve through the given rows."""
    rows = np.asarray(points, dtype=np.float64)
    if len(rows) == 2:
        t = np.linspace(0, 1, count)[:, None]
        return rows[0] * (1 - t) + rows[1] * t
    padded = np.vstack([2 * rows[0] - rows[1], rows, 2 * rows[-1] - rows[-2]])
    s = np.linspace(0, len(rows) - 1, count)
    i = np.minimum(s.astype(int), len(rows) - 2)
    t = (s - i)[:, None]
    a, b, c, d = padded[i], padded[i + 1], padded[i + 2], padded[i + 3]
    return 0.5 * (2 * b + (c - a) * t + (2 * a - 5 * b + 4 * c - d) * t**2 + (3 * b - a - 3 * c + d) * t**3)


def loft(stations, frame=None, side=(1, 0, 0), samples=0, caps=(None, None), n=2.0, egg=0.0, bulge=None):
    """A limb through stations of (x, y, z, half width, half height above, half height below[, roundness power[, egg]]).

    Above is the side cross(direction, side) points to: the back of a level body, the front of a hanging leg.
    An egg above 0 makes the lower half wider than the upper one. `bulge(u, v, s)` adds to the surface; s runs 0 to 1.
    """
    frame = frame or Frame()
    rows = [list(s) + [n, egg][len(s) - 6 :] if len(s) < 8 else list(s) for s in stations]
    count = samples or max(6, 7 * (len(rows) - 1) + 1)
    fine = spline(rows, count)
    fine[:, 3:6] = np.maximum(fine[:, 3:6], 0.002)
    centre = frame.at(fine[:, :3])
    along = np.gradient(centre, axis=0)
    along /= np.linalg.norm(along, axis=1, keepdims=True)
    across = frame.way(side) - along * (along @ frame.way(side))[:, None]
    across /= np.linalg.norm(across, axis=1, keepdims=True)
    above = np.cross(along, across)
    size = fine[:, 3:8]
    cap = [caps[0] or min(size[0, 0], size[0, 1]), caps[1] or min(size[-1, 0], size[-1, 1])]
    table = np.hstack([centre, across, above, along, size])
    start, step = centre[:-1], np.diff(centre, axis=0)
    plain = np.all(size[:, 3] == 2.0)
    long2 = np.maximum((step * step).sum(1), 1e-12)
    reach = size[:, :3].max() * 1.02 + max(0, max(cap) - size[:, :3].max())

    def fn(p):
        best, where = np.full(len(p), 1e9), np.zeros(len(p))
        # only the segments that can be nearest to some point of this neighbourhood
        low, high = extent(p)
        eye = (low + high) / 2
        q = eye - start
        near = np.sqrt(((q - np.clip((q * step).sum(1) / long2, 0, 1)[:, None] * step) ** 2).sum(1))
        x, y, z = p[:, 0], p[:, 1], p[:, 2]
        for i in np.flatnonzero(near <= near.min() + np.linalg.norm(high - low) + 1e-9):
            (sx, sy, sz), (dx, dy, dz) = start[i], step[i]
            qx, qy, qz = x - sx, y - sy, z - sz
            t = np.minimum(np.maximum((qx * dx + qy * dy + qz * dz) / long2[i], 0), 1)
            gap = (qx - t * dx) ** 2 + (qy - t * dy) ** 2 + (qz - t * dz) ** 2
            closer = gap < best
            best = np.where(closer, gap, best)
            where = np.where(closer, i + t, where)
        i = np.minimum(where.astype(int), count - 2)
        t = (where - i)[:, None]
        row = table[i] * (1 - t) + table[i + 1] * t
        q = p - row[:, :3]
        u, v, e = dot(q, row[:, 3:6]), dot(q, row[:, 6:9]), dot(q, row[:, 9:12])
        w, h = row[:, 12], np.where(v > 0, row[:, 13], row[:, 14])
        w = w * (1 - row[:, 16] * np.clip(v / h, -1, 1))
        power = row[:, 15]
        c = np.where(where <= 0, cap[0], cap[1])
        beyond = np.where(where <= 0, np.maximum(-e, 0), np.where(where >= count - 1, np.maximum(e, 0), 0))
        x, y, z = np.abs(u) / w, np.abs(v) / h, beyond / c
        if plain:
            k = np.maximum(np.sqrt(x * x + y * y + z * z), 1e-6)
            slope = np.sqrt((x / w) ** 2 + (y / h) ** 2 + (z / c) ** 2) / k
        else:
            k = np.maximum((x**power + y**power + z**power) ** (1 / power), 1e-6)
            slope = k ** (1 - power) * np.sqrt((x ** (power - 1) / w) ** 2 + (y ** (power - 1) / h) ** 2 + (z ** (power - 1) / c) ** 2)
        d = np.where(k < 0.35, -(1 - k) * np.minimum(w, h), (k - 1) / np.maximum(slope, 1e-6))
        return d - bulge(u, v, where / (count - 1)) if bulge else d

    return Field(fn, centre.min(0) - reach, centre.max(0) + reach)


def limb(a, b, ra, rb=None, k=1.0):
    """A straight rounded bar from a to b."""
    rb = ra if rb is None else rb
    return loft([(*a, ra, ra * k, ra * k), (*b, rb, rb * k, rb * k)], side=unit(np.cross(np.asarray(b) - np.asarray(a), (0.31, 0.2, 0.9))), samples=4)


def flake(x, y, radius, width):
    """Negative inside a six-armed snowflake with one pair of barbs on each arm."""
    turn = np.arctan2(y, x) - math.pi / 6
    turn -= math.pi / 3 * np.round(turn / (math.pi / 3))
    far = np.hypot(x, y)
    along, off = far * np.cos(turn), np.abs(far * np.sin(turn))
    arm = np.maximum(off - width, along - radius)
    barb = np.maximum(np.abs(along - radius * 0.46 - off * 0.7) - width * 1.15, off - radius * 0.34)
    return np.minimum(np.minimum(arm, barb), along - radius * 0.2)


def plate(base, region, thick=0.02, lip=0.012, lip_width=0.026, steps=None):
    """Armour that follows a body: `base` grown by `thick` where `region` is negative, flaring out by `lip` at its edge.

    `steps(p)` returns extra thickness, such as the saw edge of overlapping lames.
    """

    def fn(p):
        r = region(p)
        grow = thick + lip * np.clip((r + lip_width) / lip_width, 0, 1)
        if steps:
            grow = grow + steps(p)
        return np.maximum(base(p) - grow, r)

    low = np.maximum(base.low - thick - 0.04, getattr(region, "low", np.full(3, -1e9)))
    high = np.minimum(base.high + thick + 0.04, getattr(region, "high", np.full(3, 1e9)))
    return Field(fn, low, high)


def saw(value, period, depth, drop=0.09):
    """Overlapping lames: rises by `depth` over each period, then falls back within its last `drop` part."""
    t = value / period - np.floor(value / period)
    return depth * np.minimum(t / (1 - drop), (1 - t) / drop)


def where(*tests):
    """A region from functions of points, negative where all of them are."""
    return lambda p: np.max([t(p) for t in tests], axis=0)


def _evaluate(field, points):
    """The field at points, taken in small neighbourhoods so that each one meets only the shapes near it."""
    out = np.zeros(len(points))
    cell = np.floor(points / 0.11).astype(np.int64)
    order = np.lexsort((cell[:, 2], cell[:, 1], cell[:, 0]))
    for i in range(0, len(points), CHUNK):
        some = order[i : i + CHUNK]
        out[some] = field(points[some])
    return out


def drape(points, field, gap):
    """Pushes points out of a field until they lie `gap` above it."""
    points = np.array(points)
    for _ in range(4):
        short = np.maximum(gap - _evaluate(field, points), 0)
        points += slope(field, points, 0.004) * short[:, None]
    return points


def settle(field, point, toward):
    """Where a point that moves `toward` a field meets its skin, and the skin's normal there."""
    way = unit(toward)
    for _ in range(6):
        point = point + way * float(field(point[None])[0]) * 0.8
    return point, slope(field, point[None], 0.01)[0]


def slope(field, points, eps):
    """The outward normal of a field at points."""
    total = np.zeros_like(points)
    for corner in ((1, -1, -1), (-1, -1, 1), (-1, 1, -1), (1, 1, 1)):
        corner = np.array(corner, dtype=np.float64)
        total += corner * _evaluate(field, points + corner * eps)[:, None]
    return total / np.maximum(np.linalg.norm(total, axis=1, keepdims=True), 1e-12)


def _contour(field, voxel, low, high):
    """Dual contouring: vertices and quads of the zero surface inside the box."""
    cells = (np.ceil((high - low) / voxel / BLOCK).astype(int)) * BLOCK
    shape = cells + 1
    grid = [np.arange(c // BLOCK) for c in cells]
    blocks = np.stack(np.meshgrid(*grid, indexing="ij"), -1).reshape(-1, 3)
    middle = low + (blocks + 0.5) * BLOCK * voxel
    reach = BLOCK * voxel * 0.8661
    blocks = blocks[np.abs(_evaluate(field, middle)) < reach * 2.0 + 0.02]
    known = np.zeros(shape, dtype=bool)
    for bx, by, bz in blocks * BLOCK:
        known[bx : bx + BLOCK + 1, by : by + BLOCK + 1, bz : bz + BLOCK + 1] = True
    at = np.argwhere(known)
    value = np.zeros(shape, dtype=np.float32)
    value[known] = _evaluate(field, low + at * voxel)
    value[value == 0] = 1e-6
    inside = value < 0
    points, rings, signs, starts = [], [], [], []
    turn = {0: ((0, 0, 0), (0, -1, 0), (0, -1, -1), (0, 0, -1)), 1: ((0, 0, 0), (0, 0, -1), (-1, 0, -1), (-1, 0, 0)), 2: ((0, 0, 0), (-1, 0, 0), (-1, -1, 0), (0, -1, 0))}
    strides = np.array([cells[1] * cells[2], cells[2], 1])
    for axis in range(3):
        a = tuple(slice(0, -1) if k == axis else slice(1, -1) for k in range(3))
        b = tuple(slice(1, None) if k == axis else slice(1, -1) for k in range(3))
        hit = np.argwhere((inside[a] != inside[b]) & known[a] & known[b])
        hit += np.array([0 if k == axis else 1 for k in range(3)])
        other = hit.copy()
        other[:, axis] += 1
        va, vb = value[tuple(hit.T)], value[tuple(other.T)]
        p = low + hit * voxel
        starts.append(p[:, axis].copy())
        signs.append(va > 0)
        p[:, axis] += voxel * va / (va - vb)
        ring = np.stack([(hit + np.array(o)) @ strides for o in turn[axis]], 1)
        flip = va > 0
        ring[flip] = ring[flip][:, ::-1]
        points.append(p)
        rings.append(ring)
    p, ring = np.vstack(points), np.vstack(rings)
    # one more step along each edge: the first guess is only right where the field is straight
    edge = np.concatenate([np.full(len(one), axis) for axis, one in enumerate(points)])
    row = np.arange(len(p))
    miss = _evaluate(field, p)
    near = np.clip(p[row, edge] + np.where(np.concatenate(signs), miss, -miss), np.concatenate(starts), np.concatenate(starts) + voxel)
    trial = p.copy()
    trial[row, edge] = near
    better = np.abs(_evaluate(field, trial)) < np.abs(miss)
    p[better] = trial[better]
    normal = slope(field, p, voxel * 0.15)
    names, index = np.unique(ring, return_inverse=True)
    index = index.reshape(ring.shape)
    owner, rowp, rown = index.ravel(), np.repeat(p, 4, 0), np.repeat(normal, 4, 0)
    total = len(names)
    count = np.bincount(owner, minlength=total).astype(np.float64)
    sums = lambda w: np.bincount(owner, weights=w, minlength=total)
    mean = np.stack([sums(rowp[:, k]) for k in range(3)], 1) / count[:, None]
    push = ((rowp - mean[owner]) * rown).sum(1)
    ata = np.zeros((total, 3, 3))
    atb = np.zeros((total, 3))
    for i in range(3):
        atb[:, i] = sums(rown[:, i] * push)
        for j in range(i, 3):
            ata[:, i, j] = ata[:, j, i] = sums(rown[:, i] * rown[:, j])
    ata[:, range(3), range(3)] += 0.012 * count[:, None]
    move = np.linalg.solve(ata, atb[:, :, None])[:, :, 0]
    cell = low + np.stack([names // strides[0], names // strides[1] % cells[1], names % cells[2]], 1) * voxel
    return np.clip(mean + move, cell - 0.35 * voxel, cell + 1.35 * voxel), index


def solid(name, verts, faces, material, angle=32.0):
    """A mesh object, smooth but for edges sharper than `angle`."""
    mesh = bpy.data.meshes.new(name)
    mesh.from_pydata(np.asarray(verts).tolist(), [], [list(map(int, f)) for f in faces])
    mesh.update()
    obj = bpy.data.objects.new(name, mesh)
    bpy.context.scene.collection.objects.link(obj)
    mesh.materials.append(icelib.material(material))
    mesh.shade_smooth()
    mesh.set_sharp_from_angle(angle=math.radians(angle))
    return obj


def carve(name, field, voxel, budget, material, hidden=(), depth=0.03, low=None, high=None):
    """Meshes a field, drops the faces buried deeper than `depth` in the `hidden` fields, and thins it to `budget` triangles.

    The shading comes from the field itself, so planes stay flat and rounds stay round after thinning.
    """
    pad = voxel * 3
    low = field.low - pad if low is None else np.asarray(low, dtype=np.float64)
    high = field.high + pad if high is None else np.asarray(high, dtype=np.float64)
    verts, quads = _contour(field, voxel, low, high)
    for other in hidden:
        deep = _evaluate(other, verts) < -depth
        quads = quads[~deep[quads].all(1)]
    used, quads = np.unique(quads, return_inverse=True)
    verts, quads = verts[used], quads.reshape(-1, 4)
    obj = solid(name, verts, quads, material)
    _keep_big(obj, 40)
    have = sum(len(p.vertices) - 2 for p in obj.data.polygons)
    obj.modifiers.new("split", "TRIANGULATE")
    if have > budget:
        obj.modifiers.new("thin", "DECIMATE").ratio = budget / have
    graph = bpy.context.evaluated_depsgraph_get()
    mesh = bpy.data.meshes.new_from_object(obj.evaluated_get(graph), depsgraph=graph)
    obj.modifiers.clear()
    obj.data = mesh
    obj.data.validate()
    shade(obj, field, voxel * 0.4)
    print(f"CARVE {name}: {have} -> {len(obj.data.polygons)} triangles")
    return obj


def _keep_big(obj, least):
    """Removes crumbs: islands of fewer than `least` faces."""
    build = bmesh.new()
    build.from_mesh(obj.data)
    seen, drop = set(), []
    for face in build.faces:
        if face in seen:
            continue
        island, stack = [], [face]
        seen.add(face)
        while stack:
            one = stack.pop()
            island.append(one)
            for edge in one.edges:
                for near in edge.link_faces:
                    if near not in seen:
                        seen.add(near)
                        stack.append(near)
        if len(island) < least:
            drop += island
    bmesh.ops.delete(build, geom=drop, context="FACES")
    build.to_mesh(obj.data)
    build.free()


def shade(obj, field, eps):
    """Sets corner normals from the slope of the field, taken a little inside each face so a crease keeps its two sides."""
    mesh = obj.data
    count = len(mesh.vertices)
    co = np.empty(count * 3)
    mesh.vertices.foreach_get("co", co)
    co = co.reshape(-1, 3)
    corner = np.empty(len(mesh.loops), dtype=int)
    mesh.loops.foreach_get("vertex_index", corner)
    tri = corner.reshape(-1, 3)
    p = co[tri]
    flat = np.cross(p[:, 1] - p[:, 0], p[:, 2] - p[:, 0])
    flat /= np.maximum(np.linalg.norm(flat, axis=1, keepdims=True), 1e-12)
    inner = p * 0.75 + p.mean(1, keepdims=True) * 0.25
    normal = slope(field, inner.reshape(-1, 3), eps).reshape(-1, 3, 3)
    agree = (normal * flat[:, None]).sum(2) > 0.72
    normal = _share(corner, np.where(agree[:, :, None], normal, flat[:, None]).reshape(-1, 3))
    mesh.shade_smooth()
    mesh.normals_split_custom_set(normal.reshape(-1, 3).tolist())


def _share(owner, normal, angle=28.0):
    """Gives the corners round a vertex one normal wherever they nearly agree, so the exporter can join them."""
    order = np.argsort(owner, kind="stable")
    starts = np.flatnonzero(np.diff(owner[order], prepend=-1))
    limit = math.cos(math.radians(angle))
    out = normal.copy()
    for a, b in zip(starts, np.append(starts[1:], len(order))):
        left = order[a:b]
        while len(left):
            close = normal[left] @ normal[left[0]] > limit
            close[0] = True  # a sliver without a normal does not even agree with itself
            out[left[close]] = unit(normal[left[close]].sum(0))
            left = left[~close]
    return out


def lock(points, width, thick, up=(0, 0, 1), rows=9, grow=0.35, ridge=0.35):
    """A frozen lock of hair: a blade with a ridge that swells and runs out to a point. Gives vertices and faces.

    `up` is the side the ridge faces; `grow` is where along the lock it is widest.
    """
    line = spline(points, rows)
    along = np.gradient(line, axis=0)
    along /= np.linalg.norm(along, axis=1, keepdims=True)
    up = np.broadcast_to(np.asarray(up, dtype=np.float64), line.shape)
    side = np.cross(along, up)
    side /= np.maximum(np.linalg.norm(side, axis=1, keepdims=True), 1e-9)
    top = np.cross(side, along)
    s = np.linspace(0, 1, rows)
    swell = np.where(s < grow, 0.55 + 0.45 * np.sin(s / grow * math.pi / 2), np.cos((s - grow) / (1 - grow) * math.pi / 2) ** 0.8)
    swell[-1] = 0
    section = ((1, 0), (ridge, 0.62), (0, 1.0), (-ridge * 1.5, 0.35), (-1, 0), (0, -0.7))
    verts, faces = [], []
    for i in range(rows - 1):
        for u, v in section:
            verts.append(line[i] + side[i] * u * width * swell[i] + top[i] * v * thick * swell[i])
    verts.append(line[-1])
    k = len(section)
    for i in range(rows - 2):
        faces += [(i * k + j, i * k + (j + 1) % k, (i + 1) * k + (j + 1) % k, (i + 1) * k + j) for j in range(k)]
    faces += [((rows - 2) * k + j, (rows - 2) * k + (j + 1) % k, len(verts) - 1) for j in range(k)]
    faces.append(tuple(range(k))[::-1])
    return np.array(verts), faces


def feather(root, along, up, length, width, bend=0.06, thick=0.014):
    """A stiff vane with a raised quill and a cut tip."""
    along, side = unit(along), unit(np.cross(up, along))
    up = np.cross(along, side)
    rows = [(0.0, 0.40), (0.25, 0.85), (0.55, 1.0), (0.80, 0.86), (0.93, 0.52), (1.0, 0.0)]
    verts, faces = [], []
    for t, w in rows:
        mid = root + along * length * t - up * bend * length * t * t
        verts += [mid - side * width * w, mid + up * thick * 1.3 * (1 - 0.7 * t), mid + side * width * w * 0.8, mid - up * thick * 0.6]
    for i in range(len(rows) - 1):
        faces += [(i * 4 + j, i * 4 + (j + 1) % 4, (i + 1) * 4 + (j + 1) % 4, (i + 1) * 4 + j) for j in range(4)]
    faces.append((0, 1, 2, 3))
    return np.array(verts), faces


def shard(base, along, radius, sides=6, tip=0.35, turn=0.0, flat=1.0):
    """An ice crystal: a prism that widens a little and ends in an off-centre point."""
    frame = aim(base, along, (math.cos(turn), math.sin(turn), 0.11))
    long = float(np.linalg.norm(along))
    ring = [(math.cos(2 * math.pi * i / sides), flat * math.sin(2 * math.pi * i / sides)) for i in range(sides)]
    verts = [(x * radius * 0.72, y * radius * 0.72, 0) for x, y in ring]
    verts += [(x * radius, y * radius, long * (1 - tip) * (1 + 0.12 * math.sin(2.1 * i + turn))) for i, (x, y) in enumerate(ring)]
    verts.append((radius * 0.2 * math.cos(turn * 3), radius * 0.2 * math.sin(turn * 3), long))
    faces = [(i, (i + 1) % sides, sides + (i + 1) % sides, sides + i) for i in range(sides)]
    faces += [(sides + i, sides + (i + 1) % sides, 2 * sides) for i in range(sides)]
    return frame.at(verts), faces


def lathe(profile, sides, frame=None, start=0.0):
    """Turns (radius, height) points about Z. A radius of 0 at an end closes to a point."""
    frame = frame or Frame()
    verts, rows, faces = [], [], []
    for r, z in profile:
        if r < 1e-6:
            rows.append([len(verts)] * sides)
            verts.append((0, 0, z))
        else:
            rows.append(list(range(len(verts), len(verts) + sides)))
            verts += [(r * math.cos(start + 2 * math.pi * i / sides), r * math.sin(start + 2 * math.pi * i / sides), z) for i in range(sides)]
    for low, high in zip(rows, rows[1:]):
        for i in range(sides):
            j = (i + 1) % sides
            face = list(dict.fromkeys((low[i], low[j], high[j], high[i])))
            if len(face) > 2:
                faces.append(tuple(face))
    return frame.at(verts), faces


def cloth(surface, rows, columns, thick):
    """A closed sheet from `surface(u, v)`, both 0 to 1. Gives vertices and faces."""
    u, v = np.meshgrid(np.linspace(0, 1, rows), np.linspace(0, 1, columns), indexing="ij")
    p = np.asarray(surface(u.ravel(), v.ravel())).reshape(rows, columns, 3)
    du, dv = np.gradient(p, axis=0), np.gradient(p, axis=1)
    normal = np.cross(du, dv)
    normal /= np.maximum(np.linalg.norm(normal, axis=2, keepdims=True), 1e-9)
    half = np.asarray(thick(u, v) if callable(thick) else np.full(u.shape, thick))[:, :, None] / 2
    verts = np.vstack([(p + normal * half).reshape(-1, 3), (p - normal * half).reshape(-1, 3)])
    here = lambda i, j, s: s * rows * columns + i * columns + j
    faces = []
    for i in range(rows - 1):
        for j in range(columns - 1):
            faces.append((here(i, j, 0), here(i + 1, j, 0), here(i + 1, j + 1, 0), here(i, j + 1, 0)))
            faces.append((here(i, j, 1), here(i, j + 1, 1), here(i + 1, j + 1, 1), here(i + 1, j, 1)))
    for i in range(rows - 1):
        faces.append((here(i, 0, 0), here(i, 0, 1), here(i + 1, 0, 1), here(i + 1, 0, 0)))
        faces.append((here(i, columns - 1, 0), here(i + 1, columns - 1, 0), here(i + 1, columns - 1, 1), here(i, columns - 1, 1)))
    for j in range(columns - 1):
        faces.append((here(0, j, 0), here(0, j + 1, 0), here(0, j + 1, 1), here(0, j, 1)))
        faces.append((here(rows - 1, j, 0), here(rows - 1, j, 1), here(rows - 1, j + 1, 1), here(rows - 1, j + 1, 0)))
    return verts, faces


def bundle(name, parts, material, angle=32.0):
    """One object from many (vertices, faces) pairs, every face turned outward."""
    verts, faces, base = [], [], 0
    for v, f in parts:
        verts.append(np.asarray(v))
        faces += [tuple(base + i for i in one) for one in f]
        base += len(v)
    obj = solid(name, np.vstack(verts), faces, material, angle)
    build = bmesh.new()
    build.from_mesh(obj.data)
    bmesh.ops.recalc_face_normals(build, faces=build.faces)
    build.to_mesh(obj.data)
    build.free()
    obj.data.set_sharp_from_angle(angle=math.radians(angle))
    return obj


def place(objects, scale=1.0, move=(0, 0, 0), turn=0.0):
    """Scales, turns about Z and moves finished objects, written into the meshes with their shading."""
    from mathutils import Matrix, Vector

    whole = Matrix.Translation(Vector(move)) @ Matrix.Rotation(math.radians(turn), 4, "Z") @ Matrix.Scale(scale, 4)
    for obj in objects:
        obj.data.transform(whole)
        obj.data.update()
    return objects


def finish(asset, objects, budget, drop=0.0):
    """Unwraps in metres and exports. Faces that lie on the ground and look down are left out."""
    for obj in objects:
        build = bmesh.new()
        build.from_mesh(obj.data)
        under = [f for f in build.faces if f.normal.z < -0.9 and max(v.co.z for v in f.verts) < drop + 0.004]
        if under:
            bmesh.ops.delete(build, geom=under, context="FACES")
            build.to_mesh(obj.data)
        build.free()
        icelib.box_uv(obj)
    return icelib.export(asset, objects, budget=budget)


def sheet(out, objects, yaws=(0, 90, 180, 270), size=420, samples=10, black=False, clay=True, tilt=8.0, zoom=1.0, look=None):
    """One picture of the thing seen from several sides, for judging form: grey clay, or a black shape on white."""
    scene = bpy.context.scene
    scene.render.engine = "CYCLES"
    scene.cycles.device = "CPU"
    scene.cycles.samples = 1 if black else samples
    scene.cycles.use_denoising = not black
    scene.cycles.max_bounces = 3
    scene.render.threads_mode, scene.render.threads = "FIXED", 6
    scene.render.resolution_x, scene.render.resolution_y = size * len(yaws), size
    scene.view_settings.view_transform = "Standard"
    from mathutils import Matrix, Vector

    bpy.context.view_layer.update()
    corners = np.array([o.matrix_world @ v.co for o in objects for v in o.data.vertices])
    low, high = corners.min(0), corners.max(0)
    middle = (low + high) / 2 if look is None else np.asarray(look, dtype=np.float64)
    wide = max(high[2] - low[2], np.hypot(high[0] - low[0], high[1] - low[1]) * 0.86) * 1.10 / zoom
    clay_look = bpy.data.materials.new("Clay")
    clay_look.use_nodes = True
    node = next(n for n in clay_look.node_tree.nodes if n.type == "BSDF_PRINCIPLED")
    node.inputs["Base Color"].default_value = (0, 0, 0, 1) if black else (0.42, 0.5, 0.6, 1)
    node.inputs["Roughness"].default_value = 1.0 if black else 0.45
    node.inputs["Specular IOR Level"].default_value = 0.0 if black else 0.5
    world = bpy.data.worlds.new("Sheet")
    world.use_nodes = True
    back = next(n for n in world.node_tree.nodes if n.type == "BACKGROUND")
    back.inputs[0].default_value = (1, 1, 1, 1) if black else (0.10, 0.13, 0.18, 1)
    scene.world = world
    made = []
    for i, yaw in enumerate(yaws):
        shift = Vector(((i - (len(yaws) - 1) / 2) * wide, 0, 0))
        spun = Matrix.Translation(shift) @ Matrix.Rotation(math.radians(yaw), 4, "Z") @ Matrix.Translation(-Vector(middle))
        for obj in objects:
            copy = bpy.data.objects.new("Sheet", obj.data.copy() if clay or black else obj.data)
            if clay or black:
                copy.data.materials.clear()
                copy.data.materials.append(clay_look)
            copy.matrix_world = spun @ obj.matrix_world
            scene.collection.objects.link(copy)
            made.append(copy)
    hidden = [o for o in objects if not o.hide_render]
    for obj in hidden:
        obj.hide_render = True
    if not black:
        for turn, power, colour, soft in (((52, 0, -38), 3.2, (1, 0.97, 0.92), 0.06), ((70, 0, 130), 1.6, (0.5, 0.75, 1), 0.2)):
            lamp = bpy.data.objects.new("Sheet", bpy.data.lights.new("Sheet", "SUN"))
            lamp.data.energy, lamp.data.color, lamp.data.angle = power, colour, soft
            lamp.rotation_euler = [math.radians(t) for t in turn]
            scene.collection.objects.link(lamp)
            made.append(lamp)
    camera = bpy.data.objects.new("Sheet", bpy.data.cameras.new("Sheet"))
    camera.data.type, camera.data.ortho_scale, camera.data.clip_end = "ORTHO", wide * len(yaws), 500
    a = math.radians(tilt)
    camera.location = (0, -40 * math.cos(a), 40 * math.sin(a))
    camera.rotation_euler = (math.pi / 2 - a, 0, 0)
    scene.collection.objects.link(camera)
    made.append(camera)
    scene.camera = camera
    scene.render.filepath = out
    bpy.ops.render.render(write_still=True)
    for obj in made:
        bpy.data.objects.remove(obj)
    for obj in hidden:
        obj.hide_render = False
    print("SHEET", out)
