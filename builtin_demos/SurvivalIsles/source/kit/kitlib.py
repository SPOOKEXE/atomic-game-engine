"""What the pieces of IsleKit are made with: boards, beams, tubes, stones and sheets, and the file they end in.

Axes are the engine's: Y up, X along a wall, and the outside of a wall looks to +Z. One unit is a metre.
One glb holds one mesh of one material, `<asset>__<Material>.glb`, because an engine part wears one material.

UVs are in metres divided by the tile of the material, with the grain of wood along V. A mesh has no colours, so the
UVs carry two more numbers, which repeat to nothing in the pictures and which `Surface.luau` reads:
  U + 16 * tone   one of 16 shades, so that boards and stones side by side differ
  V + 16 * kind   BARE where no paint ever was, DARK for what lies in the dark, such as a gap
"""
import json
import math
import random
import struct
import sys
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "shared/tools"))
import roundglb

DEMO = Path(__file__).resolve().parents[2]
MESHES = DEMO / "assets/mesh"

# Metres a picture covers.
TILE = {
    "Wood": 1.5, "Paint": 1.5, "Plank": 2.4, "Shake": 1.2, "Bark": 1.2, "Endgrain": 1.0, "Rust": 2.0, "Stone": 1.6, "Rubble": 2.4,
    "Mortar": 2.4, "Rope": 0.5, "RopeTarred": 0.5, "Net": 1.0, "Cloth": 1.0, "Hay": 1.2, "Rock": 3.0, "Glass": 1.0, "Glow": 1.0,
    "Drift": 1.5, "Shingle": 0.9, "Kelp": 0.6, "Halo": 1.0,
    # Seen in the hand, so their pictures are drawn smaller.
    "Haft": 0.55, "Iron": 0.5, "Steel": 0.5, "Paper": 0.5, "Label": 0.5, "Cord": 0.2, "Sacking": 0.4, "Bottle": 1.0,
}
KEPT, BARE, DARK = 0, 1, 2
TAU = 2 * math.pi


def vec(*p):
    return np.array(p, float)


def unit(v):
    return v / max(np.linalg.norm(v), 1e-12)


def turn(axis, degrees):
    """A turn about the X, Y or Z axis as a 4 by 4 matrix."""
    c, s = math.cos(math.radians(degrees)), math.sin(math.radians(degrees))
    m = np.eye(4)
    a, b = {"X": (1, 2), "Y": (2, 0), "Z": (0, 1)}[axis]
    m[a, a], m[a, b], m[b, a], m[b, b] = c, -s, s, c
    return m


def move(x, y=0.0, z=0.0):
    m = np.eye(4)
    m[:3, 3] = (x, y, z)
    return m


def scale(x, y=None, z=None):
    return np.diag([x, x if y is None else y, x if z is None else z, 1.0])


def lattice(p, seed):
    """Smooth noise from -1 to 1 in space. `p` is an array of points."""
    p = np.asarray(p, float)
    cell = np.floor(p).astype(np.int64)
    f = p - cell
    f = f * f * (3 - 2 * f)
    total = 0
    for dx in (0, 1):
        for dy in (0, 1):
            for dz in (0, 1):
                q = cell + (dx, dy, dz)
                h = (q[..., 0] * 374761393 + q[..., 1] * 668265263 + q[..., 2] * 2147483647 + seed * 1274126177) & 0xFFFFFFFF
                h = ((h ^ (h >> 13)) * 1274126177) & 0xFFFFFFFF
                value = ((h ^ (h >> 16)) & 0xFFFF) / 32767.5 - 1
                share = np.abs(1 - dx - f[..., 0]) * np.abs(1 - dy - f[..., 1]) * np.abs(1 - dz - f[..., 2])
                total = total + value * share
    return total


def octaves(p, seed, count=4, gain=0.5):
    p = np.asarray(p, float)
    return sum(lattice(p * 2.03**k + 7.7 * k, seed + k) * gain**k for k in range(count))


class Build:
    """One asset in the making: corners, faces, and where each face lies on its picture."""

    def __init__(self, seed):
        self.r = random.Random(seed)
        self.points, self.faces, self.uvs, self.looks, self.sharp = [], [], [], [], []
        self.frames = [np.eye(4)]

    # Places. ---------------------------------------------------------------------------------------

    def at(self, *matrices):
        """`with b.at(move(...), turn(...)):` places what is made inside."""
        frame = self.frames[-1]
        for matrix in matrices:
            frame = frame @ matrix
        return _Frame(self, frame)

    def point(self, p):
        self.points.append((self.frames[-1] @ np.append(np.asarray(p, float), 1.0))[:3])
        return len(self.points) - 1

    def face(self, look, ids, uvs, tone=0, kind=KEPT, crease=50.0):
        """One face, its corners counter-clockwise seen from outside. `uvs` in metres."""
        if np.linalg.det(self.frames[-1][:3, :3]) < 0:
            ids, uvs = list(ids)[::-1], list(uvs)[::-1]
        metres = TILE[look]
        low_u, low_v = math.floor(min(u for u, _ in uvs) / metres), math.floor(min(v for _, v in uvs) / metres)
        self.faces.append(list(ids))
        self.uvs.append([(u / metres - low_u + 16 * tone, v / metres - low_v + 16 * kind) for u, v in uvs])
        self.looks.append(look)
        self.sharp.append(math.cos(math.radians(crease)))

    def tone(self):
        return self.r.randrange(16)

    def near(self, value, share=0.1):
        return value * self.r.uniform(1 - share, 1 + share)

    # Shapes. ---------------------------------------------------------------------------------------

    def flat(self, look, corners, along=None, tone=None, kind=KEPT, shift=None):
        """A flat face. `along` is the way of the grain; else the longest side is."""
        corners = [np.asarray(c, float) for c in corners]
        normal = unit(sum((np.cross(corners[k] - corners[0], corners[k + 1] - corners[0]) for k in range(1, len(corners) - 1)), vec(0, 0, 0)))
        way = unit(np.asarray(along, float)) if along is not None else unit(max((corners[k] - corners[k - 1] for k in range(len(corners))), key=np.linalg.norm))
        way = unit(way - normal * way.dot(normal))
        side = np.cross(way, normal)
        du, dv = shift or (self.r.uniform(0, 1), self.r.uniform(0, 1))
        self.face(look, [self.point(c) for c in corners], [(c.dot(side) + du, c.dot(way) + dv) for c in corners], self.tone() if tone is None else tone, kind)

    def loft(self, look, rings, closed=True, tone=None, kind=KEPT, caps=(True, True), cap_look=None, crease=50.0, around=None, shift=None, cap_kind=None):
        """A skin over rings of points of equal count. Rings turn counter-clockwise seen against the way they go."""
        tone = self.tone() if tone is None else tone
        rings = [[np.asarray(p, float) for p in ring] for ring in rings]
        ids = [[self.point(p) for p in ring] for ring in rings]
        count = len(rings[0])
        steps = count if closed else count - 1
        widest = max(rings, key=lambda ring: np.linalg.norm(ring[0] - ring[count // 2]))
        u = [0.0]
        for k in range(steps):
            u.append(u[-1] + np.linalg.norm(widest[(k + 1) % count] - widest[k]))
        if around:
            u = [value * around / u[-1] for value in u]
        middles = [sum(ring, vec(0, 0, 0)) / count for ring in rings]
        v = [0.0]
        for a, b in zip(middles, middles[1:]):
            v.append(v[-1] + np.linalg.norm(b - a))
        if v[-1] < 1e-6:
            v = [k * 0.1 for k in range(len(rings))]
        du, dv = shift or (self.r.uniform(0, 1), self.r.uniform(0, 1))
        for n in range(len(rings) - 1):
            for k in range(steps):
                j = (k + 1) % count
                self.face(
                    look, [ids[n][k], ids[n][j], ids[n + 1][j], ids[n + 1][k]],
                    [(u[k] + du, v[n] + dv), (u[k + 1] + du, v[n] + dv), (u[k + 1] + du, v[n + 1] + dv), (u[k] + du, v[n + 1] + dv)], tone, kind, crease,
                )
        for n, wanted in ((0, caps[0]), (len(rings) - 1, caps[1])):
            if not (wanted and closed):
                continue
            ring = rings[n] if n else rings[n][::-1]
            middle = middles[n]
            normal = unit(sum((np.cross(ring[k] - middle, ring[(k + 1) % count] - middle) for k in range(count)), vec(0, 0, 0)))
            side = unit(np.cross(vec(0, 1, 0) if abs(normal[1]) < 0.9 else vec(1, 0, 0), normal))
            up = np.cross(normal, side)
            if cap_look == "Endgrain":
                # The picture holds four by four sawn ends.
                size = max(np.linalg.norm(p - middle) for p in ring)
                cu, cv = (self.r.randrange(4) + 0.5) / 4, (self.r.randrange(4) + 0.5) / 4
                uvs = [(cu + (p - middle).dot(side) / size * 0.118, cv + (p - middle).dot(up) / size * 0.118) for p in ring]
            else:
                uvs = [((p - middle).dot(side) + du, (p - middle).dot(up) + dv) for p in ring]
            self.face(cap_look or look, [self.point(p) for p in ring], uvs, tone, kind if cap_kind is None else cap_kind)

    def board(self, look, start, end, out, wide, thick, tone=None, chamfer=0.005, wander=0.0, bow=0.0, broken=(False, False), back=True, kind=KEPT, steps=1, taper=1.0):
        """A board from `start` to `end`, the middle of its back; its front looks along `out`.

        `wander` lets its edges waver, `bow` lifts its ends, and a broken end runs out in splinters.
        """
        start, end = np.asarray(start, float), np.asarray(end, float)
        way = unit(end - start)
        long = np.linalg.norm(end - start)
        out = unit(np.asarray(out, float) - way * way.dot(np.asarray(out, float)))
        side = np.cross(way, out) * -1.0
        tone = self.tone() if tone is None else tone
        chamfer = min(chamfer, wide * 0.3, thick * 0.6)
        steps = max(steps, 2 if bow else 1)
        rings = []
        for n in range(steps + 1):
            t = n / steps
            w = wide * (1 + (taper - 1) * t) * (1 + self.r.uniform(-wander, wander)) / 2
            lift = bow * (2 * t - 1) ** 2
            shift = self.r.uniform(-wander, wander) * wide * 0.4
            section = ((-w, 0), (-w, thick - chamfer), (-w + chamfer, thick), (w - chamfer, thick), (w, thick - chamfer), (w, 0))
            rings.append([start + way * long * t + side * (x + shift) + out * (y + lift) for x, y in section])
        # Seen against `way` with `out` up, `side` runs to the left, so this order turns the right way.
        rings = [ring[::-1] for ring in rings]
        self.loft(look, rings, closed=back, tone=tone, kind=kind, caps=(not broken[0], not broken[1]) if back else (False, False), cap_kind=BARE if look == "Paint" else None)
        if not back:
            for n, wanted in ((0, not broken[0]), (steps, not broken[1])):
                if wanted:
                    ring = rings[n][::-1] if n == 0 else rings[n]
                    self.flat(look, ring, along=side, tone=tone, kind=BARE)
        for n, wanted in enumerate(broken):
            if wanted:
                foot, off = (start, -way) if n == 0 else (end, way)
                self.splinters(look, foot + out * (bow + thick * 0.5), off, side, out, wide, thick, tone)

    def splinters(self, look, foot, way, side, out, wide, thick, tone):
        """The torn end of a board: long teeth of unlike length."""
        count = max(2, min(5, round(wide / 0.035)))
        edges = [-wide / 2] + sorted(self.r.uniform(-wide / 2, wide / 2) for _ in range(count - 1)) + [wide / 2]
        for a, b in zip(edges, edges[1:]):
            if b - a < 0.006:
                continue
            long = self.r.uniform(0.03, 0.24) * (0.6 + (b - a) / wide)
            tip = foot + way * long + side * self.r.uniform(a, b) + out * self.r.uniform(-0.3, 0.3) * thick
            ring = [foot + side * a - out * thick / 2, foot + side * b - out * thick / 2, foot + side * b + out * thick / 2, foot + side * a + out * thick / 2]
            if np.dot(np.cross(ring[1] - ring[0], ring[2] - ring[0]), way) < 0:
                ring = ring[::-1]
            for k in range(4):
                self.flat(look, [ring[k], ring[(k + 1) % 4], tip], along=way, tone=tone, kind=BARE)

    def beam(self, look, start, end, wide, high, up=(0, 1, 0), chamfer=0.01, tone=None, wander=0.0, kind=KEPT, steps=1, caps=(True, True), cap_look=None, taper=1.0, sag=0.0):
        """A squared timber between the middles of its ends, with all four edges broken."""
        start, end = np.asarray(start, float), np.asarray(end, float)
        way = unit(end - start)
        up = np.asarray(up, float)
        if abs(way.dot(unit(up))) > 0.98:
            up = vec(0, 0, 1) if abs(way[2]) < 0.9 else vec(1, 0, 0)
        up = unit(up - way * way.dot(up))
        side = np.cross(up, way)
        c = min(chamfer, wide * 0.3, high * 0.3)
        steps = max(steps, 4 if sag else 1)
        rings = []
        for n in range(steps + 1):
            t = n / steps
            grow = 1 + (taper - 1) * t
            w, h = wide / 2 * grow * (1 + self.r.uniform(-wander, wander)), high / 2 * grow * (1 + self.r.uniform(-wander, wander))
            section = ((-w + c, -h), (w - c, -h), (w, -h + c), (w, h - c), (w - c, h), (-w + c, h), (-w, h - c), (-w, -h + c))
            drop = -sag * (1 - (2 * t - 1) ** 2)
            rings.append([start + (end - start) * t + side * x + up * (y + drop) for x, y in section])
        self.loft(look, rings, tone=tone, kind=kind, caps=caps, cap_look=cap_look, cap_kind=BARE if look == "Paint" and not cap_look else None)

    def tube(self, look, path, radius, sides=8, tone=None, caps=(True, True), cap_look=None, wander=0.0, kind=KEPT, squash=1.0, around=None, crease=60.0, closed=False):
        """A round thing along a path. `radius` is a number, or one for each point of the path."""
        path = [np.asarray(p, float) for p in path]
        radii = [radius] * len(path) if isinstance(radius, (int, float)) else list(radius)
        rings, up = [], None
        turned = self.r.uniform(0, TAU)
        for n, p in enumerate(path):
            if closed:
                way = unit(path[(n + 1) % (len(path) - 1)] - path[(n - 1) % (len(path) - 1)])
            else:
                way = unit(path[min(n + 1, len(path) - 1)] - path[max(n - 1, 0)])
            if up is None:
                up = vec(0, 1, 0) if abs(way[1]) < 0.9 else vec(1, 0, 0)
            up = unit(up - way * way.dot(up))
            side = np.cross(up, way)
            rings.append([
                p + (side * math.cos(TAU * k / sides + turned) + up * math.sin(TAU * k / sides + turned) * squash) * radii[n] * (1 + self.r.uniform(-wander, wander))
                for k in range(sides)
            ])
        if closed:
            rings[-1] = rings[0]
        self.loft(look, rings, tone=tone, kind=kind, caps=(False, False) if closed else caps, cap_look=cap_look, crease=crease, around=around)

    def log(self, start, end, radius, look="Bark", taper=0.85, sides=9, steps=3, bend=0.02, caps=(True, True)):
        """A round timber, thinner at its end, a little bent, with sawn ends."""
        start, end = np.asarray(start, float), np.asarray(end, float)
        long = np.linalg.norm(end - start)
        path = [start + (end - start) * n / steps for n in range(steps + 1)]
        for n in range(1, steps):
            path[n] = path[n] + vec(*(self.r.uniform(-bend, bend) * long for _ in range(3)))
        self.tube(look, path, [radius * (1 + (taper - 1) * n / steps) for n in range(steps + 1)], sides, caps=caps, cap_look="Endgrain", wander=0.05)

    def lathe(self, look, profile, sides=16, tone=None, wander=0.0, crease=50.0, closed_top=False, around=None, arc=1.0, kind=KEPT):
        """Turned about Y. `profile` is (radius, height) from the foot upwards for a surface that looks outwards."""
        count = sides if arc >= 1 else sides + 1
        rings = [
            [vec(math.sin(TAU * arc * k / sides) * r * (1 + (self.r.uniform(-wander, wander) if wander else 0)), y, math.cos(TAU * arc * k / sides) * r * 1.0) for k in range(count)]
            for r, y in profile
        ]
        first = len(self.faces)
        self.loft(look, rings, closed=arc >= 1, tone=tone, caps=(False, closed_top), crease=crease, around=around, kind=kind)
        # Round a flat ring the picture would run together in the middle.
        self.project(first, 0.94)

    def block(self, look, middle, size, chamfer=0.01, tone=None, wander=0.0, kind=KEPT, cap_look=None):
        """A box by its middle and size, its grain along the longest side."""
        middle, size = np.asarray(middle, float), np.asarray(size, float)
        axis = int(np.argmax(size))
        way = vec(0, 0, 0)
        way[axis] = size[axis] / 2
        if axis == 1:
            self.beam(look, middle - way, middle + way, size[0], size[2], up=(0, 0, 1), chamfer=chamfer, tone=tone, wander=wander, kind=kind, cap_look=cap_look)
        elif axis == 0:
            self.beam(look, middle - way, middle + way, size[2], size[1], chamfer=chamfer, tone=tone, wander=wander, kind=kind, cap_look=cap_look)
        else:
            self.beam(look, middle - way, middle + way, size[0], size[1], chamfer=chamfer, tone=tone, wander=wander, kind=kind, cap_look=cap_look)

    def stone(self, look, middle, out, up, wide, high, proud, rough=0.10, rich=True, tone=None):
        """The face of one laid stone: worn corners, a belly, and no back."""
        middle, out = np.asarray(middle, float), unit(np.asarray(out, float))
        up = unit(np.asarray(up, float) - out * out.dot(np.asarray(up, float)))
        side = np.cross(up, out)
        tone = self.tone() if tone is None else tone
        shape = []
        # A box whose corners are broken off, each by its own amount.
        w, h, least = wide / 2, high / 2, min(wide, high)
        for sx, sy, first in ((1, 1, 0), (-1, 1, 1), (-1, -1, 0), (1, -1, 1)):
            cut_x, cut_y = least * self.r.uniform(0.08, 0.34), least * self.r.uniform(0.08, 0.30)
            pair = [(sx * w * self.r.uniform(1 - rough, 1), sy * (h - cut_y)), (sx * (w - cut_x), sy * h * self.r.uniform(1 - rough, 1))]
            shape += pair[::-1] if first else pair
        corners = len(shape)
        lean = (self.r.uniform(-0.35, 0.35), self.r.uniform(-0.35, 0.35))
        rings = []
        for grow, height in (((1.0, 0.0), (0.97, 0.55), (0.72, 1.0)) if rich else ((1.0, 0.0), (0.8, 1.0))):
            rings.append([middle + side * x * grow + up * y * grow + out * proud * (height + (lean[0] * x / wide + lean[1] * y / high) * height) for x, y in shape])
        ids = [[self.point(p) for p in ring] for ring in rings]
        du, dv = self.r.uniform(0, 2), self.r.uniform(0, 2)
        # Laid out flat from the middle, so the sides of the stone are not smeared.
        uvs = []
        for ring in rings:
            spread = []
            for p in ring:
                x, y = (p - middle).dot(side), (p - middle).dot(up)
                far = 1 + (proud - (p - middle).dot(out)) / max(math.hypot(x, y), 1e-6)
                spread.append((x * far + du, y * far + dv))
            uvs.append(spread)
        for n in range(len(rings) - 1):
            for k in range(corners):
                j = (k + 1) % corners
                self.face(look, [ids[n][k], ids[n][j], ids[n + 1][j], ids[n + 1][k]], [uvs[n][k], uvs[n][j], uvs[n + 1][j], uvs[n + 1][k]], tone, KEPT, 75)
        self.face(look, ids[-1], uvs[-1], tone, KEPT, 75)

    def lump(self, look, middle, size, seed=None, rough=0.18, rings=5, sides=9, flat_foot=0.0, tone=None, square=0.35, kind=KEPT):
        """A whole loose stone, sack or clod."""
        seed = self.r.randrange(1 << 20) if seed is None else seed
        middle, size = np.asarray(middle, float), np.asarray(size, float)
        skin = []
        for n in range(rings + 1):
            b = math.pi * n / rings
            ring = []
            for k in range(sides):
                a = -TAU * k / sides
                d = vec(math.sin(b) * math.cos(a), -math.cos(b), math.sin(b) * math.sin(a))
                boxy = 1 / max(abs(d[0]), abs(d[1]), abs(d[2]))
                d = d * (1 - square + square * boxy * 0.82)
                d = d * (1 + rough * octaves(d * 1.7 + 11, seed, 2))
                if flat_foot and d[1] < -flat_foot:
                    d[1] = -flat_foot
                ring.append(middle + d * size / 2)
            skin.append(ring)
        first = len(self.faces)
        self.loft(look, skin, tone=tone, caps=(False, False), crease=60, kind=kind)
        self.project(first)

    def project(self, first, flat=0.0):
        """Gives the faces made since `first` their picture from the side each looks to, where wrapping would pinch it.
        With `flat`, only those that look up or down by more than that."""
        for index in range(first, len(self.faces)):
            p = [self.points[k] for k in self.faces[index]]
            normal = unit(sum(np.cross(p[k] - p[0], p[k + 1] - p[0]) for k in range(1, len(p) - 1)))
            if flat and abs(normal[1]) < flat:
                continue
            axis = 1 if flat else int(np.argmax(np.abs(normal)))
            u, v = [(2, 1), (0, 2), (0, 1)][axis]
            metres = TILE[self.looks[index]]
            old = self.uvs[index]
            tone, kind = math.floor(old[0][0] / 16), math.floor(old[0][1] / 16)
            made = [(q[u] / metres, q[v] / metres) for q in p]
            low = [math.floor(min(c[k] for c in made)) for k in (0, 1)]
            self.uvs[index] = [(a - low[0] + 16 * tone, c - low[1] + 16 * kind) for a, c in made]

    # The file. -------------------------------------------------------------------------------------

    def triangles(self):
        return sum(len(face) - 2 for face in self.faces)

    def meshes(self):
        """For each material: places, normals, UVs and triangles, ready for a file.

        A corner's normal is that of the faces round it that lean the same way, weighed by their size, so a flat face
        stays flat and the light runs over its broken edge.
        """
        points = np.array(self.points)
        # Corners made by different shapes at one place stay apart on purpose: boards do not shade into each other.
        normals, areas = [], []
        for face in self.faces:
            p = points[face]
            cross = np.cross(p, np.roll(p, -1, axis=0)).sum(0)
            size = np.linalg.norm(cross)
            normals.append(cross / size if size > 1e-12 else vec(0, 1, 0))
            areas.append(size)
        round_ = {}
        for index, face in enumerate(self.faces):
            for corner in face:
                round_.setdefault(corner, []).append(index)
        out = {}
        for index, face in enumerate(self.faces):
            if areas[index] < 1e-9:
                continue
            mesh = out.setdefault(self.looks[index], {"known": {}, "p": [], "n": [], "t": [], "i": []})
            ids = []
            for corner, uv in zip(face, self.uvs[index]):
                around = round_[corner]
                n = normals[index]
                if len(around) > 1:
                    n = sum((normals[k] * areas[k] for k in around if normals[k].dot(normals[index]) > self.sharp[index]), vec(0, 0, 0))
                    n = unit(n)
                key = (*np.round(points[corner] * 16384), *np.round(n * 512), *np.round(np.array(uv) * 8192))
                at = mesh["known"].get(key)
                if at is None:
                    at = mesh["known"][key] = len(mesh["p"])
                    mesh["p"].append(points[corner])
                    mesh["n"].append(n)
                    # A picture's first row is at the top in the file.
                    mesh["t"].append((uv[0], -uv[1]))
                ids.append(at)
            mesh["i"] += [
                corner for a, b, c in _triangles(range(len(ids)), points[face], normals[index])
                if np.linalg.norm(np.cross(points[face[b]] - points[face[a]], points[face[c]] - points[face[a]])) > 1e-8
                for corner in (ids[a], ids[b], ids[c])
            ]
        return out

    def write(self, asset):
        """Writes the files of the asset, takes away old ones, and answers its triangles."""
        path = MESHES / asset
        path.parent.mkdir(parents=True, exist_ok=True)
        meshes = self.meshes()
        for old in path.parent.glob(path.name + "__*.glb"):
            if old.stem.split("__")[1] not in meshes:
                old.unlink()
        for look, mesh in meshes.items():
            _write(path.parent / f"{path.name}__{look}.glb", mesh)
        return sum(len(mesh["i"]) // 3 for mesh in meshes.values())


class _Frame:
    def __init__(self, build, frame):
        self.build, self.frame = build, frame

    def __enter__(self):
        self.build.frames.append(self.frame)

    def __exit__(self, *_):
        self.build.frames.pop()


def _triangles(ids, points, normal):
    """Fat triangles for one face: the shortest cut that stays inside, ear by ear."""
    left, out = list(range(len(ids))), []
    while len(left) > 3:
        best = None
        for k in range(len(left)):
            a, b, c = left[k - 1], left[k], left[(k + 1) % len(left)]
            if np.cross(points[b] - points[a], points[c] - points[b]).dot(normal) <= 0:
                continue
            cut = np.linalg.norm(points[c] - points[a])
            if best is None or cut < best[0]:
                best = (cut, k, (a, b, c))
        if best is None:
            best = (0, 1, (left[0], left[1], left[2]))
        out.append(tuple(ids[k] for k in best[2]))
        left.pop(best[1])
    return [*out, tuple(ids[k] for k in left)]


def _write(path, mesh):
    p, n = np.array(mesh["p"], "<f4"), np.array(mesh["n"], "<f4")
    t, i = np.array(mesh["t"], "<f4"), np.array(mesh["i"], "<u4")
    # Vertices in the order they are drawn pack better.
    wide = len(p) > 65535
    index = i.astype("<u4" if wide else "<u2").tobytes()
    index += b"\0" * (-len(index) % 4)
    chunks, views, at = [p.tobytes(), n.tobytes(), t.tobytes(), index], [], 0
    for k, chunk in enumerate(chunks):
        views.append({"buffer": 0, "byteOffset": at, "byteLength": len(chunk), "target": 34963 if k == 3 else 34962})
        at += len(chunk)
    tree = {
        "asset": {"version": "2.0", "generator": "kitlib"}, "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"mesh": 0}],
        "meshes": [{"primitives": [{"attributes": {"POSITION": 0, "NORMAL": 1, "TEXCOORD_0": 2}, "indices": 3}]}],
        "accessors": [
            {"bufferView": 0, "componentType": 5126, "count": len(p), "type": "VEC3", "min": p.min(0).tolist(), "max": p.max(0).tolist()},
            {"bufferView": 1, "componentType": 5126, "count": len(n), "type": "VEC3"},
            {"bufferView": 2, "componentType": 5126, "count": len(t), "type": "VEC2"},
            {"bufferView": 3, "componentType": 5125 if wide else 5123, "count": len(i), "type": "SCALAR"},
        ],
        "bufferViews": views, "buffers": [{"byteLength": at}],
    }
    head = json.dumps(tree, separators=(",", ":")).encode()
    head += b" " * (-len(head) % 4)
    body = b"".join(chunks)
    old = path.read_bytes() if path.exists() else b""
    path.write_bytes(struct.pack("<IIIII", 0x46546C67, 2, 28 + len(head) + len(body), len(head), 0x4E4F534A) + head + struct.pack("<II", len(body), 0x004E4942) + body)
    roundglb.settle(path)
    return path.read_bytes() != old


PIECES = {}


def piece(name, seed=None, **more):
    """Files a function as the maker of an asset. `more` is handed on to it."""

    def keep(make):
        PIECES[name] = (make, sum(ord(c) * 31**k for k, c in enumerate(name)) % (1 << 30) if seed is None else seed, more)
        return make

    return keep
