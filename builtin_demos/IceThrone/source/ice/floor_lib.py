"""Flat carved work for the floors: bands swept along a path, chamfered plates, snowflakes, interlace.

Everything is built from outlines in metres seen from above. A closed outline runs anticlockwise and a hole
clockwise, so the material is always on the left of the way it runs.
"""
import math
import random

import bpy
from mathutils import Vector
from mathutils.geometry import tessellate_polygon

import icelib

TAU = math.tau


# --- outlines ----------------------------------------------------------------


def circle(radius, count=96, middle=(0, 0), phase=0.0):
    return [(middle[0] + radius * math.cos(phase + TAU * k / count), middle[1] + radius * math.sin(phase + TAU * k / count)) for k in range(count)]


def arc(radius, start, end, count=24, middle=(0, 0)):
    return [(middle[0] + radius * math.cos(start + (end - start) * k / count), middle[1] + radius * math.sin(start + (end - start) * k / count)) for k in range(count + 1)]


def rectangle(wide, deep, middle=(0, 0)):
    x, y = wide / 2, deep / 2
    return [(middle[0] + a, middle[1] + b) for a, b in ((-x, -y), (x, -y), (x, y), (-x, y))]


def turned(points, angle, move=(0, 0), scale=1.0):
    c, s = math.cos(angle) * scale, math.sin(angle) * scale
    return [(x * c - y * s + move[0], x * s + y * c + move[1]) for x, y in points]


def mirrored(points):
    """Over the X axis, still anticlockwise."""
    return [(x, -y) for x, y in reversed(points)]


def smooth(points, count=8, closed=False):
    """A Catmull-Rom curve through the points."""
    out, n = [], len(points)
    last = n if closed else n - 1
    for k in range(last):
        p = [points[(k + d) % n] if closed else points[min(max(k + d, 0), n - 1)] for d in (-1, 0, 1, 2)]
        for step in range(count):
            t = step / count
            out.append(tuple(0.5 * (2 * p[1][a] + (p[2][a] - p[0][a]) * t + (2 * p[0][a] - 5 * p[1][a] + 4 * p[2][a] - p[3][a]) * t * t
                                    + (3 * p[1][a] - p[0][a] - 3 * p[2][a] + p[3][a]) * t**3) for a in (0, 1)))
    if not closed:
        out.append(tuple(points[-1]))
    return out


def lens(length, wide, count=14, power=1.0):
    """A pointed petal from (0, 0) to (length, 0)."""
    side = [(length * k / count, wide / 2 * math.sin(math.pi * (k / count) ** power)) for k in range(count + 1)]
    return [(x, -y) for x, y in side] + [(x, y) for x, y in reversed(side[1:-1])]


def flake(radius, arm=0.05, branches=((0.42, 0.24), (0.66, 0.26)), thin=0.75, tip=0.10):
    """A six-armed snowflake. `branches` are (place on the arm, length), all as shares of the radius."""
    c, s = math.cos(math.pi / 3), math.sin(math.pi / 3)
    half = [(arm * math.sqrt(3), arm)]  # the left side of the arm along +X, from the heart to the tip
    for at, reach in branches:
        w = arm * thin
        foot = w / s
        half += [(at - foot, arm), (at - foot + reach * c, arm + reach * s), (at + (reach + 1.8 * w) * c, arm + (reach + 1.8 * w) * s),
                 (at + foot + reach * c, arm + reach * s), (at + foot, arm)]
    half += [(1 - tip * 1.9, arm), (1 - tip, arm + tip * 0.55), (1, 0)]
    out = []
    for k in range(6):
        out += turned([(x, -y) for x, y in half[1:]] + half[-2::-1], k * math.pi / 3, scale=radius)
    return out


def offset(points, by, closed=True):
    """The outline moved `by` to its left, mitred."""
    return [(x + nx * by, y + ny * by) for (x, y), (nx, ny) in zip(points, _mitres(points, closed))]


def inset(points, by):
    """A closed outline moved in, without the crossed ends an offset has at sharp tips."""
    def near(p):
        best = 1e9
        for (ax, ay), (bx, by_) in zip(points, points[1:] + points[:1]):
            dx, dy = bx - ax, by_ - ay
            t = min(max(((p[0] - ax) * dx + (p[1] - ay) * dy) / (dx * dx + dy * dy or 1e-12), 0), 1)
            best = min(best, math.hypot(p[0] - ax - dx * t, p[1] - ay - dy * t))
        return best
    return [p for p in offset(points, by) if near(p) > by * 0.93]


def _mitres(points, closed):
    n, out = len(points), []
    for k in range(n):
        before = points[k - 1] if k or closed else None
        after = points[(k + 1) % n] if k < n - 1 or closed else None
        here, normals = points[k], []
        for a, b in ((before, here), (here, after)):
            if a and b:
                dx, dy = b[0] - a[0], b[1] - a[1]
                size = math.hypot(dx, dy) or 1e-9
                normals.append((-dy / size, dx / size))
        nx, ny = sum(p[0] for p in normals), sum(p[1] for p in normals)
        size = math.hypot(nx, ny)
        if size < 1e-6:
            out.append(normals[0])
            continue
        nx, ny = nx / size, ny / size
        reach = 1 / max(nx * normals[0][0] + ny * normals[0][1], 0.4)
        out.append((nx * reach, ny * reach))
    return out


# --- meshes ------------------------------------------------------------------


def mesh(name, vertices, faces, look, sharp=32):
    data = bpy.data.meshes.new(name)
    data.from_pydata(vertices, [], faces)
    data.materials.append(icelib.material(look))
    data.validate()
    data.polygons.foreach_set("use_smooth", [True] * len(data.polygons))
    data.set_sharp_from_angle(angle=math.radians(sharp))
    obj = bpy.data.objects.new(name, data)
    bpy.context.scene.collection.objects.link(obj)
    return obj


def sweep(path, profile, look, closed=False, wide=None, lift=None, sharp=32):
    """A band along `path`. `profile` is [(across, z), ...] from its right side to its left, so its faces look up.
    `wide(t)` scales it across and `lift(t)` raises it, with t from 0 to 1 along the path."""
    normals = _mitres(path, closed)
    n, m = len(path), len(profile)
    vertices, faces = [], []
    for k, ((x, y), (nx, ny)) in enumerate(zip(path, normals)):
        t = k / (n if closed else n - 1)
        scale, up = wide(t) if wide else 1.0, lift(t) if lift else 0.0
        vertices += [(x + nx * a * scale, y + ny * a * scale, z + up) for a, z in profile]
    for k in range(n if closed else n - 1):
        for j in range(m - 1):
            a, b = k * m + j, ((k + 1) % n) * m + j
            faces.append((a, b, b + 1, a + 1))
    return mesh("band", vertices, faces, look, sharp)


def plate(outline, look, top=0.0, deep=0.05, chamfer=0.008, holes=(), sharp=32):
    """A flat piece with a chamfered edge. Holes are given anticlockwise too."""
    rims = [list(outline)] + [list(reversed(h)) for h in holes]
    vertices, faces, caps = [], [], []
    for rim in rims:
        inner, n, base = offset(rim, chamfer), len(rim), len(vertices)
        rows = ([(x, y, top - deep) for x, y in rim], [(x, y, top - chamfer) for x, y in rim], [(x, y, top) for x, y in inner])
        rows = rows if deep > chamfer else rows[1:]
        for row in rows:
            vertices += row
        for r in range(len(rows) - 1):
            for k in range(n):
                a, b = base + r * n + k, base + r * n + (k + 1) % n
                faces.append((a, b, b + n, a + n))
        caps.append(([Vector(p) for p in rows[-1]], base + (len(rows) - 1) * n))
    index = [start + k for points, start in caps for k in range(len(points))]
    for tri in tessellate_polygon([points for points, _ in caps]):
        a, b, c = (index[k] for k in tri)
        p, q, r = (vertices[k] for k in (a, b, c))
        area = (q[0] - p[0]) * (r[1] - p[1]) - (q[1] - p[1]) * (r[0] - p[0])
        if abs(area) > 1e-10:
            faces.append((a, b, c) if area > 0 else (a, c, b))
    return mesh("plate", vertices, faces, look, sharp)


def facet(outline, look, base=0.0, high=0.02, middle=None, shoulder=0.0):
    """A cut stone: flat faces from the outline up to one point or, with a `shoulder`, a smaller flat top."""
    n = len(outline)
    mx, my = middle or (sum(p[0] for p in outline) / n, sum(p[1] for p in outline) / n)
    vertices = [(x, y, base) for x, y in outline]
    faces = []
    if shoulder:
        vertices += [(mx + (x - mx) * shoulder, my + (y - my) * shoulder, base + high) for x, y in outline]
        faces = [(k, (k + 1) % n, n + (k + 1) % n, n + k) for k in range(n)] + [tuple(range(n, 2 * n))]
    else:
        vertices.append((mx, my, base + high))
        faces = [(k, (k + 1) % n, n) for k in range(n)]
    return mesh("facet", vertices, faces, look, 5)


def rounded(wide, high, rise=0.35, edge=0.12, foot=0.0):
    """The profile of a carved band: foot, chamfer, a shallow crown."""
    w = wide / 2
    e = wide * edge
    return [(-w, foot), (-w, high * rise), (-w + e, high), (0, high * 1.12), (w - e, high), (w, high * rise), (w, foot)]


def moulding(steps):
    """A profile from (width, z) runs: each run is flat, joined by a 45 degree cut."""
    total, out = sum(w for w, _ in steps), []
    x = -total / 2
    for k, (w, z) in enumerate(steps):
        left = abs(z - steps[k - 1][1]) / 2 if k else 0
        right = abs(z - steps[k + 1][1]) / 2 if k < len(steps) - 1 else 0
        out += [(x + min(left, w * 0.3), z), (x + w - min(right, w * 0.3), z)]
        x += w
    return out


# --- interlace ---------------------------------------------------------------


def _cross(a, b, c, d):
    """Where segment ab meets cd, as shares along both, or None."""
    r, s = (b[0] - a[0], b[1] - a[1]), (d[0] - c[0], d[1] - c[1])
    det = r[0] * s[1] - r[1] * s[0]
    if abs(det) < 1e-12:
        return None
    q = (c[0] - a[0], c[1] - a[1])
    t, u = (q[0] * s[1] - q[1] * s[0]) / det, (q[0] * r[1] - q[1] * r[0]) / det
    return (t, u) if 0 <= t < 1 and 0 <= u < 1 else None


def interlace(paths, high):
    """For closed paths that cross each other, how far each point is lifted so that every band goes over and
    under by turns. Answers one `lift(t)` for each path."""
    meets = [[] for _ in paths]
    for i, a in enumerate(paths):
        for j in range(i, len(paths)):
            b = paths[j]
            for k in range(len(a)):
                for m in range(k + 2 if i == j else 0, len(b)):
                    hit = _cross(a[k], a[(k + 1) % len(a)], b[m], b[(m + 1) % len(b)])
                    if hit:
                        mine, other = [(k + hit[0]) / len(a), None, None], [(m + hit[1]) / len(b), None, None]
                        mine[1], other[1] = (j, other), (i, mine)
                        meets[i].append(mine)
                        meets[j].append(other)
    for row in meets:
        row.sort(key=lambda m: m[0])
    waiting = [(row[0], 1) for row in meets if row]
    while waiting:
        start, sign = waiting.pop(0)
        if start[2] is not None:
            continue
        row = next(r for r in meets if any(m is start for m in r))
        first = next(k for k, m in enumerate(row) if m is start)
        for step in range(len(row)):
            meet = row[(first + step) % len(row)]
            meet[2] = sign * (-1) ** step
            other = meet[1][1]
            if other[2] is None:
                waiting.insert(0, (other, -meet[2]))

    def lift_of(row):
        def lift(t):
            if not row:
                return 0.0
            after = next((k for k, m in enumerate(row) if m[0] > t), 0)
            a, b = row[after - 1], row[after]
            span = (b[0] - a[0]) % 1 or 1
            s = ((t - a[0]) % 1) / span
            s = s * s * (3 - 2 * s)
            return high * (a[2] + (b[2] - a[2]) * s)

        return lift

    return [lift_of(row) for row in meets]


# --- runes -------------------------------------------------------------------

# Our own signs: strokes on a 2 by 3 lattice.
SIGNS = (
    (((0, 0), (0, 3)), ((0, 3), (2, 2)), ((0, 1.6), (2, 0.6))),
    (((1, 0), (1, 3)), ((1, 3), (0, 2)), ((1, 3), (2, 2)), ((0, 0.8), (2, 0.8))),
    (((0, 0), (0, 3)), ((2, 0), (2, 3)), ((0, 2), (2, 1))),
    (((0, 0), (1, 1.5)), ((2, 0), (1, 1.5)), ((1, 1.5), (1, 3))),
    (((1, 0), (1, 3)), ((0, 1), (1, 0)), ((2, 1), (1, 0)), ((0, 2.4), (2, 2.4))),
    (((0, 0), (0, 3)), ((0, 3), (2, 1.5)), ((2, 1.5), (0, 0))),
    (((0, 0), (2, 3)), ((2, 0), (0, 3)), ((1, 0), (1, 0.8)), ((1, 2.2), (1, 3))),
    (((0, 3), (0, 1.5)), ((0, 1.5), (2, 1.5)), ((2, 1.5), (2, 0)), ((1, 2.6), (1, 0.4))),
)


def rune(index, high, middle, angle, look="Rune", top=-0.004, stroke=0.10):
    """One sign, `high` metres tall, its foot towards -Y before `angle`."""
    made, unit = [], high / 3
    for a, b in SIGNS[index % len(SIGNS)]:
        ax, ay, bx, by = (a[0] - 1) * unit, (a[1] - 1.5) * unit, (b[0] - 1) * unit, (b[1] - 1.5) * unit
        length = math.hypot(bx - ax, by - ay)
        w, turn = high * stroke / 2, math.atan2(by - ay, bx - ax)
        shape = [(-w * 0.6, 0), (0, -w), (length, -w), (length + w * 0.6, 0), (length, w), (0, w)]
        shape = turned(turned(shape, turn, (ax, ay)), angle, middle)
        made.append(plate(shape, look, top, 0.004, 0.0015))
    return made


def finish(asset, objects, budget=None):
    """UVs in metres, then the files."""
    bpy.context.view_layer.update()
    for obj in objects:
        if not obj.get("own_uv"):
            icelib.box_uv(obj)
    return icelib.export(asset, objects, "ice", budget)


def clear():
    icelib.reset()
    random.seed(7)
