"""Carving tools for the architecture of the ice palace, used by the arch_*.py scripts beside this file.

Work is drawn on a flat sheet: x to the right, y up the sheet, z out of it towards the viewer. `Carver.at` lays the
sheet somewhere: `at(FRONT)` stands it up facing the visitor, so sheet y becomes height. Outlines run anticlockwise.
Nothing is cut with booleans: a wall face is filled round its holes and the holes get their own stepped sides, so
every mesh is clean and light.
"""
import math
import random
import sys
from contextlib import contextmanager

import bpy
from mathutils import Matrix, Vector
from mathutils.geometry import delaunay_2d_cdt

import icelib

FRONT = Matrix.Rotation(math.pi / 2, 4, "X")
SHOTS = "/home/declan/.cache/ice-throne-demo/shots/arch/"


def move(x=0.0, y=0.0, z=0.0):
    return Matrix.Translation((x, y, z))


def turn(degrees, axis="Z"):
    return Matrix.Rotation(math.radians(degrees), 4, axis)


def grow(x, y=None, z=None):
    return Matrix.Diagonal((x, x if y is None else y, x if z is None else z, 1))


# Outlines and paths -------------------------------------------------------------------------------------------------

def polar(radius, degrees):
    a = math.radians(degrees)
    return (radius * math.cos(a), radius * math.sin(a))


def ngon(radius, sides=6, start=0.0, centre=(0, 0)):
    return [(centre[0] + p[0], centre[1] + p[1]) for p in (polar(radius, start + 360 * k / sides) for k in range(sides))]


def rect(x0, y0, x1, y1):
    return [(x0, y0), (x1, y0), (x1, y1), (x0, y1)]


def arc(radius, a0, a1, steps, centre=(0, 0)):
    return [(centre[0] + p[0], centre[1] + p[1]) for p in (polar(radius, a0 + (a1 - a0) * k / steps) for k in range(steps + 1))]


def pointed(half, spring, top, steps=8, base=0.0, x=0.0):
    """A pointed arch from its right foot over the point to its left foot; as a closed outline it is anticlockwise."""
    rise = top - spring
    radius = (half * half + rise * rise) / (2 * half)
    last = math.atan2(rise, radius - half)
    right = [(half - radius + radius * math.cos(last * k / steps), spring + radius * math.sin(last * k / steps)) for k in range(steps + 1)]
    right[-1] = (0.0, top)
    if base < spring - 1e-6:
        right.insert(0, (half, base))
    return [(x + px, py) for px, py in right] + [(x - px, py) for px, py in reversed(right[:-1])]


def chamfered(outline, cut):
    """The outline with every corner cut off."""
    made = []
    for k, p in enumerate(outline):
        for q in (outline[k - 1], outline[(k + 1) % len(outline)]):
            d = Vector(q) - Vector(p)
            made.append(tuple(Vector(p) + d.normalized() * min(cut, d.length * 0.45)))
    return made


def _mitres(path, closed):
    points = [Vector(p) for p in path]
    count = len(points)
    made = []
    for k in range(count):
        before = points[k] - points[k - 1] if closed or k > 0 else None
        after = points[(k + 1) % count] - points[k] if closed or k < count - 1 else None
        before, after = before or after, after or before
        a, b = before.normalized(), after.normalized()
        a, b = Vector((-a.y, a.x)), Vector((-b.y, b.x))
        made.append((a + b) / max(1 + a.dot(b), 0.2))
    return points, made


def inset(outline, by):
    """The outline moved inwards (outwards when negative) with its corners kept sharp."""
    points, mitres = _mitres(outline, True)
    return [tuple(p + m * by) for p, m in zip(points, mitres)]


def beside(path, by):
    """An open path moved to its left."""
    points, mitres = _mitres(path, False)
    return [tuple(p + m * by) for p, m in zip(points, mitres)]


def dense(path, step, closed=False):
    """The path with extra points so no stretch is longer than `step`; needed before a bend."""
    made = []
    for p, q in zip(path, [*path[1:], *([path[0]] if closed else [])]):
        cuts = max(1, math.ceil(math.dist(p, q) / step - 1e-6))
        made += [tuple(a + (b - a) * k / cuts for a, b in zip(p, q)) for k in range(cuts)]
    return made if closed else [*made, path[-1]]


def walk(path, spacing, margin=0.0):
    """Evenly spaced (point, direction in degrees) along a path."""
    lengths = [math.dist(p, q) for p, q in zip(path, path[1:])]
    whole = sum(lengths) - 2 * margin
    count = max(1, round(whole / spacing))
    made = []
    for k in range(count):
        at = margin + whole * (k + 0.5) / count
        for p, q, length in zip(path, path[1:], lengths):
            if at <= length:
                made.append(((p[0] + (q[0] - p[0]) * at / length, p[1] + (q[1] - p[1]) * at / length), math.degrees(math.atan2(q[1] - p[1], q[0] - p[0]))))
                break
            at -= length
    return made


def sway(x, y0, y1, by, steps=8):
    """An upright path that leans one way and then the other."""
    return [(x + by * math.sin(math.tau * k / steps * 0.9) * (0.4 + 0.6 * k / steps), y0 + (y1 - y0) * k / steps) for k in range(steps + 1)]


def inside(point, outline):
    x, y = point
    hit = False
    for (x0, y0), (x1, y1) in zip(outline, [*outline[1:], outline[0]]):
        if (y0 > y) != (y1 > y) and x < (x1 - x0) * (y - y0) / (y1 - y0) + x0:
            hit = not hit
    return hit


def clip(p, q, outline, holes=()):
    """The stretches of the line p to q that lie in the outline and outside the holes."""
    cuts = {0.0, 1.0}
    dx, dy = q[0] - p[0], q[1] - p[1]
    for shape in (outline, *holes):
        for a, b in zip(shape, [*shape[1:], shape[0]]):
            ex, ey = b[0] - a[0], b[1] - a[1]
            cross = dx * ey - dy * ex
            if abs(cross) < 1e-12:
                continue
            t = ((a[0] - p[0]) * ey - (a[1] - p[1]) * ex) / cross
            u = ((a[0] - p[0]) * dy - (a[1] - p[1]) * dx) / cross
            if 0 < t < 1 and 0 <= u <= 1:
                cuts.add(t)
    cuts = sorted(cuts)
    made = []
    for t0, t1 in zip(cuts, cuts[1:]):
        middle = (p[0] + dx * (t0 + t1) / 2, p[1] + dy * (t0 + t1) / 2)
        if (t1 - t0) * math.hypot(dx, dy) > 0.02 and inside(middle, outline) and not any(inside(middle, h) for h in holes):
            made.append(((p[0] + dx * t0, p[1] + dy * t0), (p[0] + dx * t1, p[1] + dy * t1)))
    return made


# Moulding sections: (across the path to its left, out of the sheet). The line from the last point to the first lies on
# the wall and is not made.

def roll(width, out):
    return [(-width / 2, 0), (-width / 2, out * 0.45), (-width * 0.28, out * 0.9), (0, out), (width * 0.28, out * 0.9), (width / 2, out * 0.45), (width / 2, 0)]


def swell(width, out):
    """A broad soft bead without hairlines: for what is seen from across a room."""
    w, o = width, out
    return [(-w / 2, 0), (-w * 0.3, o * 0.7), (-w * 0.07, o), (w * 0.07, o), (w * 0.3, o * 0.7), (w / 2, 0)]


def ridge(width, out):
    return [(-width / 2, 0), (-width / 2, out * 0.3), (0, out), (width / 2, out * 0.3), (width / 2, 0)]


def band(width, out, cut=0.012):
    return [(-width / 2, 0), (-width / 2, out - cut), (-width / 2 + cut, out), (width / 2 - cut, out), (width / 2, out - cut), (width / 2, 0)]


def cornice_section(height, out):
    """A crown: a hollow under a fillet, a drip and a sloping top. The path runs along its foot."""
    h, o = height, out
    return [(0, 0), (0, o * 0.18), (h * 0.12, o * 0.22), (h * 0.18, o * 0.34), (h * 0.38, o * 0.42), (h * 0.52, o * 0.62), (h * 0.58, o * 0.9),
            (h * 0.62, o), (h * 0.84, o), (h * 0.9, o * 0.94), (h, o * 0.55), (h, 0)]


def base_section(height, out):
    """The same turned over, for plinths: widest at the foot."""
    h, o = height, out
    return [(0, 0), (0, o), (h * 0.5, o), (h * 0.56, o * 0.93), (h * 0.62, o * 0.7), (h * 0.76, o * 0.62), (h * 0.84, o * 0.42), (h * 0.94, o * 0.34), (h, o * 0.12), (h, 0)]


# Glyphs of our own: strokes on a sheet 1 wide and 2 high, every slope at 60 or 30 degrees.
_S = 0.5 / math.sqrt(3)
RUNES = [
    [((0, -1), (0, 1)), ((0, 1), (0.5, 1 - _S)), ((0, 0.3), (0.5, 0.3 - _S))],
    [((-0.4, -1), (-0.4, 1)), ((0.4, -1), (0.4, 1)), ((-0.4, 0.45), (0.4, -0.05))],
    [((0, -1), (0, 1)), ((0, 0.1), (0.5, 0.1 + _S)), ((0, 0.1), (-0.5, 0.1 + _S))],
    [((0, -1), (0, 1)), ((-0.5, _S), (0.5, -_S)), ((-0.5, -_S), (0.5, _S))],
    [((-0.4, -1), (-0.4, 1)), ((-0.4, 1), (0.4, 0.5)), ((0.4, 0.5), (-0.4, 0)), ((-0.4, 0), (0.4, -1))],
    [((0, 1), (0.5, 0.3)), ((0.5, 0.3), (0, -0.4)), ((0, -0.4), (-0.5, 0.3)), ((-0.5, 0.3), (0, 1)), ((0, -0.4), (0, -1))],
    [((0.4, 1), (-0.4, 0.4)), ((-0.4, 0.4), (0.4, -0.2)), ((0.4, -0.2), (-0.4, -1))],
    [((0, -1), (0, 1)), ((0, 1), (0.5, 0.6)), ((0, 1), (-0.5, 0.6)), ((0, -1), (0.5, -0.6)), ((0, -1), (-0.5, -0.6))],
    [((-0.4, -1), (-0.4, 0.5)), ((-0.4, 0.5), (0, 1)), ((0, 1), (0.4, 0.5)), ((0.4, 0.5), (0.4, -1)), ((-0.4, -0.1), (0.4, -0.1))],
    [((0, -1), (0, 1)), ((0, 0.6), (-0.5, 0.6 - _S)), ((0, -0.2), (0.5, -0.2 - _S)), ((0, 0.2), (0.5, 0.2 + _S))],
    [((-0.5, 1), (0.5, -1)), ((0.5, 1), (-0.5, -1)), ((-0.25, 0.5), (0.25, 0.5))],
    [((-0.4, -1), (-0.4, 1)), ((-0.4, 0.6), (0.4, 0.1)), ((0.4, 0.1), (-0.4, -0.4))],
]


class Carver:
    """Collects geometry by look. Every shape is written through the current sheet and the current bend."""

    def __init__(self, seed=1):
        self.random = random.Random(seed)
        self.frame = Matrix()
        self.bend = None
        self.mirrored = False
        self.store = {}

    @contextmanager
    def at(self, *frames):
        kept = self.frame
        for frame in frames:
            self.frame = self.frame @ frame
        try:
            yield self
        finally:
            self.frame = kept

    @contextmanager
    def bent(self, bend, mirrored=False):
        """Sends every point through `bend` after the sheets. `mirrored` when the bend turns the inside out."""
        self.bend, self.mirrored = bend, mirrored
        try:
            yield self
        finally:
            self.bend, self.mirrored = None, False

    def write(self, look, points, faces, closed, drop=()):
        """`closed` shapes are turned outwards by their volume, sheets by the handedness of the frame."""
        placed = [self.frame @ Vector((*p, 0)[:3]) for p in points]
        if self.bend:
            placed = [Vector(self.bend(p)) for p in placed]
        if closed:
            volume = sum(placed[f[0]].dot(placed[f[k]].cross(placed[f[k + 1]])) for f in faces for k in range(1, len(f) - 1))
            flip = volume < 0
        else:
            flip = (self.frame.to_3x3().determinant() < 0) != self.mirrored
        vertices, kept = self.store.setdefault(look, ([], []))
        index, seen = [], {}
        for p in placed:
            key = (round(p.x, 5), round(p.y, 5), round(p.z, 5))
            if key not in seen:
                seen[key] = len(vertices)
                vertices.append(p)
            index.append(seen[key])
        for number, face in enumerate(faces):
            if number in drop:
                continue
            made = [index[i] for i in face]
            made = [v for k, v in enumerate(made) if v != made[k - 1]]
            if len(set(made)) >= 3:
                kept.append(made[::-1] if flip else made)

    def loft(self, look, rings, ends=(True, True), loop=False):
        """A skin over rings of equal count. `loop` joins the last ring to the first."""
        count = len(rings[0])
        points = [p for ring in rings for p in ring]
        faces = []
        for r in range(len(rings) if loop else len(rings) - 1):
            a, b = r * count, ((r + 1) % len(rings)) * count
            faces += [(a + k, a + (k + 1) % count, b + (k + 1) % count, b + k) for k in range(count)]
        drop = set()
        if not loop:
            faces += [tuple(range(count))[::-1], tuple((len(rings) - 1) * count + k for k in range(count))]
            drop = {len(faces) - 2 + k for k in (0, 1) if not ends[k]}
        self.write(look, points, faces, True, drop)

    def sweep(self, look, path, section, closed=False, ends=True, lift=0.0, back=False):
        """Runs a moulding along a path on the sheet. `back` also makes the side that would lie on the wall."""
        points, mitres = _mitres(path, closed)
        rings = [[(p.x + m.x * a, p.y + m.y * a, b + lift) for a, b in section] for p, m in zip(points, mitres)]
        count = len(section)
        faces, drop = [], set()
        for r in range(len(rings) if closed else len(rings) - 1):
            a, b = r * count, ((r + 1) % len(rings)) * count
            for k in range(count):
                if k == count - 1 and not back:
                    drop.add(len(faces))
                faces.append((a + k, a + (k + 1) % count, b + (k + 1) % count, b + k))
        if not closed:
            faces += [tuple(range(count))[::-1], tuple((len(rings) - 1) * count + k for k in range(count))]
            if not ends:
                drop |= {len(faces) - 1, len(faces) - 2}
        self.write(look, [p for ring in rings for p in ring], faces, True, drop)

    def fill(self, look, outline, holes=(), z=0.0, rough=0.0, step=0.6, spike=0.0):
        """Fills an outline round its holes. `rough` hews the inside into facets that lie up to that far off the sheet;
        `spike` lifts the middle."""
        points, edges = [], []
        for shape in (outline, *holes):
            start = len(points)
            points += [Vector(p) for p in shape]
            edges += [(start + k, start + (k + 1) % len(shape)) for k in range(len(shape))]
        border = len(points)
        if rough or spike:
            xs, ys = [p[0] for p in outline], [p[1] for p in outline]
            shapes = (outline, *holes)
            for row in range(int((max(ys) - min(ys)) / (step * 0.87)) + 1):
                for column in range(int((max(xs) - min(xs)) / step) + 2):
                    p = (min(xs) + (column + 0.5 * (row % 2) + self.random.uniform(-0.33, 0.33)) * step,
                         min(ys) + (row + 0.5 + self.random.uniform(-0.33, 0.33)) * step * 0.87)
                    if inside(p, outline) and not any(inside(p, h) for h in holes) and all(self._clear(p, s, step * 0.3) for s in shapes):
                        points.append(Vector(p))
        made, _, faces, origin, _, _ = delaunay_2d_cdt(points, edges, [], 0, 1e-6)
        reach = max((Vector(p) - sum((Vector(q) for q in outline), Vector((0, 0))) / len(outline)).length for p in outline) or 1
        centre = sum((Vector(q) for q in outline), Vector((0, 0))) / len(outline)
        placed = []
        for p, source in zip(made, origin):
            free = source and min(source) >= border
            lift = self.random.uniform(-rough, rough) + spike * (1 - (p - centre).length / reach) if free else 0.0
            placed.append((p.x, p.y, z + lift))
        keep = []
        for face in faces:
            middle = sum((made[i] for i in face), Vector((0, 0))) / len(face)
            if inside(middle, outline) and not any(inside(middle, h) for h in holes):
                a, b, c = (made[i] for i in face[:3])
                keep.append(tuple(face) if (b - a).cross(c - a) > 0 else tuple(face)[::-1])
        self.write(look, placed, keep, False)

    @staticmethod
    def _clear(point, outline, gap):
        p = Vector(point)
        for a, b in zip(outline, [*outline[1:], outline[0]]):
            a, d = Vector(a), Vector(b) - Vector(a)
            t = max(0, min(1, (p - a).dot(d) / max(d.length_squared, 1e-12)))
            if (a + d * t - p).length < gap:
                return False
        return True

    def steps(self, look, outline, levels, cap=None, **facets):
        """Steps from an outline inwards through (inset, z) levels, up for a boss or down for a panel; `cap` fills the last."""
        rings = [[(*p, z) for p in (inset(outline, by) if by else outline)] for by, z in levels]
        count = len(outline)
        faces = [(r * count + k, r * count + (k + 1) % count, (r + 1) * count + (k + 1) % count, (r + 1) * count + k) for r in range(len(rings) - 1) for k in range(count)]
        self.write(look, [p for ring in rings for p in ring], faces, False)
        if cap:
            self.fill(cap, [p[:2] for p in rings[-1]], z=levels[-1][1], **facets)

    def boss(self, look, outline, height, cut=0.012, base=0.0):
        """A raised flat shape with a cut edge."""
        self.steps(look, outline, [(0, base), (0, base + height - cut), (cut, base + height)], look)

    def block(self, look, low, high, cut=0.02):
        """A box with cut edges between two corners."""
        (x0, y0, z0), (x1, y1, z1) = low, high
        outline = chamfered(rect(x0, y0, x1, y1), cut)
        self.loft(look, [[(*p, z) for p in inset(outline, by)] for by, z in ((cut, z0), (0, z0 + cut), (0, z1 - cut), (cut, z1))])

    def column(self, look, outline, levels, ends=(True, True)):
        """An upright: the outline at each (z, inset)."""
        self.loft(look, [[(*p, z) for p in (inset(outline, by) if by else outline)] for z, by in levels], ends)

    def turned(self, look, levels, sides=6, start=0.0, ends=(True, True)):
        """An upright of regular rings at each (z, radius)."""
        self.loft(look, [[(*p, z) for p in ngon(max(r, 1e-6), sides, start)] for z, r in levels], ends)

    def stroke(self, look, p, q, width, out, base=0.0, tip=0.0):
        """A flat raised bar; `tip` points its ends."""
        d = (Vector(q) - Vector(p)).normalized()
        n = Vector((-d.y, d.x)) * width / 2
        p, q = Vector(p), Vector(q)
        outline = [p - n + d * tip, q - n - d * tip, q, q + n - d * tip, p + n + d * tip, p] if tip else [p - n, q - n, q + n, p + n]
        self.steps(look, [tuple(v) for v in outline], [(0, base), (0, base + out * 0.6), (width * 0.18, base + out)], look)

    def blade(self, look, p, q, width, out, base=0.0, near=0.18, far=0.35, back=False):
        """A bar with a sharp ridge and pointed ends, the stroke every snowflake is cut from. `back` closes one that stands free."""
        p, q = Vector(p), Vector(q)
        d = q - p
        n = Vector((-d.y, d.x)).normalized() * width / 2
        a, b = p + d * near, q - d * far
        points = [(*p, base), (*(a - n), base), (*(b - n), base), (*q, base), (*(b + n), base), (*(a + n), base), (*a, base + out), (*b, base + out)]
        self.write(look, points, [(0, 1, 6), (1, 2, 7, 6), (2, 3, 7), (3, 4, 7), (4, 5, 6, 7), (5, 0, 6), *([(5, 4, 3, 2, 1, 0)] if back else [])], False)

    def flake(self, look, radius, out=0.04, style=0, base=0.0, start=0.0, only=None, core=None, back=False):
        """A six-armed snowflake. Styles: 0 branching, 1 plate with arrow heads, 2 fine fern. `only` picks arms by angle."""
        branches = (((0.42, 0.34), (0.66, 0.26)), ((0.55, 0.42), (0.82, 0.2)), ((0.3, 0.22), (0.46, 0.3), (0.62, 0.26), (0.78, 0.17)))[style]
        thick = radius * (0.1, 0.13, 0.075)[style]
        for k in range(6):
            angle = start + 60 * k
            if only and not only(angle % 360):
                continue
            with self.at(turn(angle)):
                self.blade(look, (radius * 0.1, 0), (radius, 0), thick, out, base, 0.05, 0.14, back)
                for along, length in branches:
                    for side in (1, -1):
                        tip = polar(radius * length, 60 * side)
                        foot = (radius * along, 0)
                        self.blade(look, foot, (foot[0] + tip[0], tip[1]), thick * 0.8, out * 0.8, base, 0.1, 0.3, back)
        if core is not False:
            self.steps(core or look, ngon(radius * 0.2, 6, start + 30), [(0, base), (0, base + out * 0.8), (radius * 0.07, base + out * 1.4)], core or look)

    def gem(self, look, outline, out, base=0.0, flat=0.0):
        """An outline cut to one point over its middle, or to a table `flat` times its size: a facet for every edge."""
        x, y = (sum(p[k] for p in outline) / len(outline) for k in (0, 1))
        count = len(outline)
        points = [(*p, base) for p in outline] + [(*p, base + out * 0.3) for p in outline]
        faces = [(k, (k + 1) % count, count + (k + 1) % count, count + k) for k in range(count)]
        if flat:
            points += [(x + (p[0] - x) * flat, y + (p[1] - y) * flat, base + out) for p in outline]
            faces += [(count + k, count + (k + 1) % count, 2 * count + (k + 1) % count, 2 * count + k) for k in range(count)]
            faces.append(tuple(range(2 * count, 3 * count)))
        else:
            points.append((x, y, base + out))
            faces += [(count + k, count + (k + 1) % count, 2 * count) for k in range(count)]
        self.write(look, points, faces, False)

    def star(self, look, radius, out=0.06, style=0, base=0.0, start=30.0, core=None):
        """A snowflake cut broad, so it still reads as one shape across a hall. Styles: 0 kites, 1 arrow heads on
        stout arms, 2 petals round a hexagon."""
        r = radius
        for k in range(6):
            with self.at(turn(start + 60 * k)):
                if style == 0:
                    self.gem(look, [(r * 0.14, 0), (r * 0.56, -r * 0.17), (r, 0), (r * 0.56, r * 0.17)], out, base)
                    with self.at(turn(30)):
                        self.gem(look, [(r * 0.2, 0), (r * 0.42, -r * 0.1), (r * 0.62, 0), (r * 0.42, r * 0.1)], out * 0.7, base)
                elif style == 1:
                    self.blade(look, (r * 0.15, 0), (r * 0.8, 0), r * 0.17, out * 0.8, base, 0.05, 0.2)
                    for side in (1, -1):
                        self.blade(look, (r * 0.86, -side * r * 0.04), (r * 0.52, side * r * 0.36), r * 0.18, out, base, 0.15, 0.3)
                else:
                    self.gem(look, [(r * 0.3, 0), (r * 0.5, -r * 0.2), (r * 0.76, -r * 0.2), (r, 0), (r * 0.76, r * 0.2), (r * 0.5, r * 0.2)], out, base, 0.35)
        self.gem(core or look, ngon(r * 0.24, 6, start + 30), out * 1.3, base, 0.5)

    def frond(self, look, path, reach, base=0.0, out=0.06, pairs=6):
        """A stout stem along a path with broad pointed leaves in pairs, shorter towards its tip."""
        self.sweep(look, path, ridge(reach * 0.24, out), lift=base)
        for k, ((x, y), angle) in enumerate(walk(path, sum(math.dist(p, q) for p, q in zip(path, path[1:])) / pairs)):
            size = reach * (1.45 - 0.75 * k / pairs)
            for side in (1, -1):
                dx, dy = polar(size, angle + 48 * side)
                self.blade(look, (x, y), (x + dx, y + dy), size * 0.42, out * 1.1, base, 0.3, 0.55)
        (x, y), (px, py) = path[-1], path[-2]
        dx, dy = polar(reach * 0.8, math.degrees(math.atan2(y - py, x - px)))
        self.blade(look, (x - dx * 0.4, y - dy * 0.4), (x + dx, y + dy), reach * 0.4, out * 1.1, base, 0.3, 0.6)

    def rune(self, number, size, out=0.02, look="Rune", base=0.0, weight=0.135):
        """A glyph `size` high about the sheet's origin."""
        h = size / 2
        for p, q in RUNES[number % len(RUNES)]:
            self.stroke(look, (p[0] * h, p[1] * h), (q[0] * h, q[1] * h), size * weight * 0.5, out, base)

    def runes(self, path, size, spacing, out=0.02, first=0, margin=0.0, base=0.0, flip=False):
        """Glyphs along a path, upright on it (or hanging from it when `flip`)."""
        for k, ((x, y), angle) in enumerate(walk(path, spacing, margin)):
            with self.at(move(x, y), turn(angle + (180 if flip else 0))):
                self.rune(first + k * 5 + k // 12, size, out, base=base)

    def fern(self, look, path, reach, base=0.0, width=0.075, out=0.045):
        """A frond of frost along a path: leaves in turn left and right, longest a third of the way up."""
        self.sweep(look, path, ridge(width, out * 0.9), lift=base)
        spots = walk(path, reach * 0.24)
        for k, ((x, y), angle) in enumerate(spots):
            t = (k + 0.5) / len(spots)
            size = reach * (0.5 + 1.8 * t if t < 0.3 else 1.04 * (1 - (t - 0.3) / 0.7) + 0.18) * self.random.uniform(0.85, 1.1)
            side = 1 if k % 2 else -1
            dx, dy = polar(size, angle + 54 * side)
            self.blade(look, (x, y), (x + dx, y + dy), width * 0.95, out, base, 0.12, 0.45)
            if size > reach * 0.7:
                # The long leaves carry one of their own.
                ex, ey = polar(size * 0.42, angle + 4 * side)
                self.blade(look, (x + dx * 0.45, y + dy * 0.45), (x + dx * 0.45 + ex, y + dy * 0.45 + ey), width * 0.7, out * 0.8, base, 0.12, 0.45)

    def crystal(self, look, foot, tip, radius, sides=6, neck=0.72, swell=1.12, flat=0.0):
        """A six-sided crystal from foot to tip with an uneven point."""
        foot, tip = Vector(foot), Vector(tip)
        axis = (tip - foot).normalized()
        side = axis.orthogonal().normalized()
        other = axis.cross(side)
        spin = self.random.uniform(0, math.tau)
        rings = []
        for t, r in ((0, 0.72), (neck * 0.45, swell), (neck, 1.0), (1, flat)):
            ring = []
            for k in range(sides):
                a = spin + math.tau * k / sides
                shift = 0.09 * math.sin(a + spin * 3) if t == neck else 0
                ring.append(tuple(foot + axis * ((tip - foot).length * (t + shift)) + (side * math.cos(a) + other * math.sin(a)) * radius * max(r, 1e-6)))
            rings.append(ring)
        self.loft(look, rings, (True, flat > 0))

    def cut(self, look, other, foot, tip, radius, sides=6):
        """An upright cut crystal: its facets lie in turn in two looks, so it reads as cut even where it glows."""
        (x, y, low), (tx, ty, high) = foot, tip
        rings = [[(x + (tx - x) * t + p[0], y + (ty - y) * t + p[1], low + (high - low) * t) for p in ngon(radius * r, sides, spin * 180 / sides)]
                 for t, r, spin in ((0, 0.62, 0), (0.28, 1.12, 1), (0.64, 0.98, 0))]
        points = [p for ring in rings for p in ring] + [tip]
        bright, plain = [], []
        for r in range(2):
            a, b, late = r * sides, (r + 1) * sides, r % 2
            for k in range(sides):
                n = (k + 1) % sides
                # Every second ring is turned by half a side, so a strip is triangles that point up and down by turns.
                bright.append((a + k, a + n, b + (n if late else k)))
                plain.append((a + k, b + n, b + k) if late else (a + n, b + n, b + k))
        for k in range(sides):
            (bright if k % 2 else plain).append((2 * sides + k, 2 * sides + (k + 1) % sides, 3 * sides))
        self.write(look, points, bright, False)
        self.write(other, points, plain, False)

    def cluster(self, look, centre, count, height, spread, lean=0.5, thick=0.13):
        """Crystals growing from one spot, the tallest in the middle."""
        for k in range(count):
            a = math.tau * k / count + self.random.uniform(-0.4, 0.4)
            far = 0 if k == 0 else self.random.uniform(0.35, 1)
            tall = height * (1 - 0.55 * far) * self.random.uniform(0.8, 1.05)
            foot = (centre[0] + math.cos(a) * far * spread, centre[1] + math.sin(a) * far * spread, centre[2])
            tip = (foot[0] + math.cos(a) * far * tall * lean, foot[1] + math.sin(a) * far * tall * lean, foot[2] + tall)
            self.crystal(look, foot, tip, tall * thick)

    def icicle(self, look, x, y, z, length, radius, sides=5):
        """Hangs down from (x, y, z), with ripples and a slight lean."""
        lean = (self.random.uniform(-0.04, 0.04) * length, self.random.uniform(-0.04, 0.04) * length)
        rings = []
        spin = self.random.uniform(0, 360)
        for t, r in ((0, 1.25), (0.1, 0.85), (0.32, 0.72), (0.42, 0.56), (0.72, 0.3), (1, 0)):
            rings.append([(x + lean[0] * t + p[0], y + lean[1] * t + p[1], z - length * t) for p in ngon(max(radius * r, 1e-6), sides, spin + 20 * t)])
        self.loft(look, rings, (False, False))

    def icicles(self, look, x0, x1, y, z, longest, spacing=0.16, radius=0.035):
        """A run of them along x whose lengths swell and shrink in groups."""
        beat = self.random.uniform(0, 9)
        x = x0
        while x < x1:
            swell = 0.25 + 0.75 * abs(math.sin(beat + x * 2.3) * math.sin(beat * 1.7 + x * 0.9))
            length = longest * swell * self.random.uniform(0.55, 1)
            self.icicle(look, x, y + self.random.uniform(-0.02, 0.02), z, length, radius * (0.6 + 0.6 * swell))
            x += spacing * self.random.uniform(0.6, 1.5)

    def drift(self, look, x0, x1, y, z, depth, height, step=0.22):
        """Snow lying on a ledge along x; its back is at y + depth and its lip hangs over y."""
        count = max(3, int((x1 - x0) / step))
        rings = []
        for k in range(count + 1):
            t = k / count
            full = math.sin(math.pi * t) ** 0.45 if 0 < t < 1 else 0
            h = height * full * self.random.uniform(0.55, 1.15)
            d = depth * (0.35 + 0.65 * full) * self.random.uniform(0.8, 1.1) if full else 0.01
            x = x0 + (x1 - x0) * t
            back = y + depth
            rings.append([(x, back, z), (x, back, z + h), (x, back - d * 0.45, z + h * 0.95), (x, back - d * 0.85, z + h * 0.6), (x, back - d * 1.04, z + h * 0.15), (x, back - d, z - h * 0.18)])
        self.loft(look, rings)

    def tube(self, look, path, radii, sides=6, ends=(True, True)):
        """A round bar along points in space."""
        points = [Vector(p) for p in path]
        radii = [radii] * len(points) if isinstance(radii, (int, float)) else radii
        side = None
        rings = []
        for k, p in enumerate(points):
            along = (points[min(k + 1, len(points) - 1)] - points[max(k - 1, 0)]).normalized()
            side = along.orthogonal().normalized() if side is None else (side - along * side.dot(along)).normalized()
            other = along.cross(side)
            rings.append([tuple(p + (side * math.cos(math.tau * j / sides) + other * math.sin(math.tau * j / sides)) * max(radii[k], 1e-6)) for j in range(sides)])
        self.loft(look, rings, ends)

    def objects(self, name, smooth=20.0):
        """The finished meshes, one for each look, with UVs in metres and sharp edges by angle. A bead keeps its facets:
        rounded off, its far side turns edge on to the eye somewhere and shows as a line of bright dashes."""
        made = []
        for look, (vertices, faces) in self.store.items():
            mesh = bpy.data.meshes.new(f"{name}_{look}")
            mesh.from_pydata(vertices, [], faces)
            mesh.validate()
            mesh.materials.append(icelib.material(look))
            mesh.shade_smooth()
            mesh.set_sharp_from_angle(angle=math.radians(smooth))
            obj = bpy.data.objects.new(mesh.name, mesh)
            bpy.context.scene.collection.objects.link(obj)
            icelib.box_uv(obj)
            made.append(obj)
        return made


def main(assets):
    """Runs the makers asked for: `<script> [names...] [--look view,view] [--size n]`. No names means all of them.
    A maker takes a Carver and draws one asset. With --look it is also rendered."""
    words = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    size, views, close = 640, None, None
    names = []
    while words:
        word = words.pop(0)
        if word == "--look":
            views = [v if v.isidentifier() else tuple(float(x) for x in v.split(":")) for v in words.pop(0).split(",")]
        elif word == "--size":
            size = int(words.pop(0))
        elif word == "--close":
            close = [float(x) for x in words.pop(0).split(",")]
        else:
            names.append(word)
    for name in names or assets:
        icelib.reset()
        carver = Carver(sum(map(ord, name)))
        assets[name](carver)
        objects = carver.objects(name)
        total = icelib.export(name, objects)
        corners = [Vector(c) for o in objects for c in o.bound_box]
        print(f"TOTAL {name}: {total} triangles, box", *(f"{min(c[k] for c in corners):.2f}..{max(c[k] for c in corners):.2f}" for k in range(3)))
        if close:
            # A close look frames a box of the given middle and half size instead of the whole.
            x, y, z, half = close
            frame = bpy.data.objects.new("Frame", bpy.data.meshes.new("Frame"))
            frame.data.from_pydata([(x - half, y - half, z - half), (x + half, y + half, z + half)], [], [])
            bpy.context.scene.collection.objects.link(frame)
            bpy.context.view_layer.update()
            icelib.preview(f"{SHOTS}{name}-close", views or ["front"], [frame], size)
        elif views:
            icelib.preview(f"{SHOTS}{name}", views, size=size)
