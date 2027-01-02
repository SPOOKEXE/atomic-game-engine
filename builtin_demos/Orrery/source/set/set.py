# /// script
# dependencies = ["numpy"]
# ///
"""The observatory's meshes, made in numpy: pillars, the broken dome, the great orrery, rocks and the mountains.

    uv run builtin_demos/Orrery/source/set/set.py [name ...]    all of them if none is named

Engine axes: metres, Y up. Files are named <mesh>__<Look>.glb, and the looks are in libraries/OrreryKit/Looks.luau.
"""
import json
import struct
import sys
from pathlib import Path

import numpy as np

MESHES = Path(__file__).resolve().parents[2] / "assets/mesh/set"
TAU = 2 * np.pi


def write(name, places, normals, triangles, uvs=None):
    """One plain mesh. Triangles are wound the way their normals look."""
    places, normals = np.asarray(places, float).reshape(-1, 3), np.asarray(normals, float).reshape(-1, 3)
    triangles = np.asarray(triangles, np.int64).reshape(-1, 3)
    a, b, c = (places[triangles[:, k]] for k in range(3))
    face = np.cross(b - a, c - a)
    keep = np.linalg.norm(face, axis=1) > 1e-9
    triangles, face = triangles[keep], face[keep]
    wrong = (face * normals[triangles].sum(1)).sum(1) < 0
    triangles[wrong] = triangles[wrong][:, ::-1]
    places = (np.round(places * 4096) / 4096 + 0.0).astype("<f4")
    normals = (np.round(normals / np.maximum(np.linalg.norm(normals, axis=1, keepdims=True), 1e-9) * 512) / 512 + 0.0).astype("<f4")
    assert np.isfinite(places).all() and np.isfinite(normals).all(), name
    uvs = (np.zeros((len(places), 2)) if uvs is None else np.asarray(uvs).reshape(-1, 2)).astype("<f4")
    blobs = [places.tobytes(), normals.tobytes(), uvs.tobytes(), triangles.astype("<u4").tobytes()]
    views, at = [], 0
    for k, blob in enumerate(blobs):
        views.append({"buffer": 0, "byteOffset": at, "byteLength": len(blob), "target": 34963 if k == 3 else 34962})
        at += len(blob)
    accessor = lambda k, count, kind, width=5126: {"bufferView": k, "componentType": width, "count": count, "type": kind}
    scene = {
        "asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"name": name, "mesh": 0}],
        "meshes": [{"name": name, "primitives": [{"attributes": {"POSITION": 0, "NORMAL": 1, "TEXCOORD_0": 2}, "indices": 3}]}],
        "accessors": [accessor(0, len(places), "VEC3") | {"min": places.min(0).tolist(), "max": places.max(0).tolist()}, accessor(1, len(places), "VEC3"), accessor(2, len(places), "VEC2"), accessor(3, triangles.size, "SCALAR", 5125)],
        "bufferViews": views, "buffers": [{"byteLength": at}],
    }
    head = json.dumps(scene, separators=(",", ":")).encode()
    head += b" " * (-len(head) % 4)
    MESHES.mkdir(parents=True, exist_ok=True)
    (MESHES / f"{name}.glb").write_bytes(struct.pack("<III", 0x46546C67, 2, 28 + len(head) + at) + struct.pack("<II", len(head), 0x4E4F534A) + head + struct.pack("<II", at, 0x004E4942) + b"".join(blobs))
    print(f"{name}: {len(triangles)} triangles")


def sheet(rows, columns):
    a = np.arange(rows * columns).reshape(rows, columns)
    q = np.stack([a[:-1, :-1], a[1:, :-1], a[1:, 1:], a[:-1, 1:]], -1).reshape(-1, 4)
    return np.concatenate([q[:, [0, 1, 2]], q[:, [0, 2, 3]]])


def flat(places, triangles, soft=0.0, out=None):
    """Splits every triangle, so cut stone keeps its edges. `out` says which way is outside, from a point inside."""
    p = np.asarray(places, float).reshape(-1, 3)[np.asarray(triangles).reshape(-1, 3)]
    n = np.cross(p[:, 1] - p[:, 0], p[:, 2] - p[:, 0])
    n /= np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-12)
    if out is not None:
        n *= np.sign((n * out(p.mean(1))).sum(1) + 1e-12)[:, None]
    return p.reshape(-1, 3), np.repeat(n, 3, 0), np.arange(len(p) * 3).reshape(-1, 3)


def join(parts):
    base, out = 0, []
    for p, n, t in parts:
        out.append(np.asarray(t).reshape(-1, 3) + base)
        base += len(np.asarray(p).reshape(-1, 3))
    return np.concatenate([np.reshape(p, (-1, 3)) for p, _, _ in parts]), np.concatenate([np.reshape(n, (-1, 3)) for _, n, _ in parts]), np.concatenate(out)


# ---- noise --------------------------------------------------------------------------------------------------------


def lattice(p, seed):
    """Smooth value noise in space, -1 to 1."""
    p = np.asarray(p, float) + seed * 17.31
    i = np.floor(p).astype(np.int64)
    f = p - i
    f = f * f * f * (f * (f * 6 - 15) + 10)
    total = 0
    for corner in np.ndindex(2, 2, 2):
        q = i + corner
        h = (q[..., 0] * 374761393 + q[..., 1] * 668265263 + q[..., 2] * 2147483647 + seed * 1274126177) & 0xFFFFFFFF
        h = ((h ^ (h >> 13)) * 1274126177) & 0xFFFFFFFF
        value = ((h ^ (h >> 16)) & 0xFFFF) / 32767.5 - 1
        weight = np.prod([f[..., k] if corner[k] else 1 - f[..., k] for k in range(3)], axis=0)
        total = total + value * weight
    return total


def cloud(p, seed, octaves=5, rough=0.5):
    return sum(lattice(np.asarray(p) * 2.03**k, seed + k) * rough**k for k in range(octaves)) / sum(rough**k for k in range(octaves))


# ---- the building -------------------------------------------------------------------------------------------------


def lathe(profile, around=48, flutes=0, deep=0.0, turn=0.0):
    """A turned shape. Rows of `profile` are radius, height and how much of the flutes it has. Edges in it stay sharp."""
    a = np.linspace(0, TAU, around * (4 if flutes else 1) + 1) + turn
    parts = []
    profile = np.asarray(profile, float)
    for low, high in zip(profile[:-1], profile[1:]):
        rows = np.linspace(low, high, max(2, int(abs(high[1] - low[1]) / 0.6) + 1))
        cut = np.maximum(np.cos(a[None] * flutes), -0.3) + 0.3 if flutes else 0 * a[None]
        r = rows[:, :1] - deep * rows[:, 2:3] * cut
        grid = np.stack([np.sin(a)[None] * r, np.broadcast_to(rows[:, 1:2], r.shape), np.cos(a)[None] * r], -1)
        u, v = np.gradient(grid, axis=1), np.gradient(grid, axis=0)
        n = np.cross(v, u)
        n[:, 0] = n[:, -1] = n[:, 0] + n[:, -1]
        slope = high[:2] - low[:2]
        way = np.stack([np.sin(a) * slope[1], 0 * a - slope[0], np.cos(a) * slope[1]], -1)[None]
        n = n * np.sign((n * way).sum())
        parts.append((grid, n, sheet(*grid.shape[:2])))
    return join(parts)


def box(low, high, bevel=0.03):
    """A block with cut edges."""
    low, high = np.asarray(low, float), np.asarray(high, float)
    middle, half = (low + high) / 2, (high - low) / 2
    points = []
    for s in np.ndindex(2, 2, 2):
        sign = np.array(s) * 2 - 1
        for axis in range(3):
            p = half - bevel
            p[axis] = half[axis]
            points.append(middle + sign * p)
    return hull(np.array(points))


def hull(points):
    """The flat faces of the smallest shape round some points."""
    from itertools import combinations

    faces = []
    middle = points.mean(0)
    seen = set()
    for i, j, k in combinations(range(len(points)), 3):
        n = np.cross(points[j] - points[i], points[k] - points[i])
        long = np.linalg.norm(n)
        if long < 1e-9:
            continue
        n /= long
        d = n @ points[i]
        if n @ middle > d:
            n, d = -n, -d
        if (points @ n > d + 1e-6).any():
            continue
        key = tuple(np.round([*n, d], 4))
        if key in seen:
            continue
        seen.add(key)
        on = points[np.abs(points @ n - d) < 1e-6]
        u = np.cross(n, [0.31, 0.77, 0.55])
        u /= np.linalg.norm(u)
        v = np.cross(n, u)
        order = np.argsort(np.arctan2((on - on.mean(0)) @ v, (on - on.mean(0)) @ u))
        on = on[order]
        faces.append((on, np.tile(n, (len(on), 1)), [(0, m, m + 1) for m in range(1, len(on) - 1)]))
    return join(faces)


SHAFT = 0.46


def pillar(tall, jagged=0, seed=1):
    base = [(0.78, 0, 0), (0.78, 0.22, 0), (0.70, 0.22, 0), (0.70, 0.30, 0), (0.62, 0.40, 0), (0.56, 0.42, 0), (0.56, 0.48, 0), (0.50, 0.56, 0)]
    if not jagged:
        cap = [(0.44, tall - 0.75, 1), (0.44, tall - 0.70, 0), (0.50, tall - 0.66, 0), (0.50, tall - 0.58, 0), (0.45, tall - 0.55, 0), (0.60, tall - 0.28, 0), (0.60, tall - 0.24, 0)]
        p, n, t = join([lathe(base), lathe([(0.50, 0.56, 1), (0.48, tall * 0.4, 1), (0.44, tall - 0.75, 1)], 48, 18, 0.045), lathe(cap)])
        block = box((-0.68, tall - 0.24, -0.68), (0.68, tall, 0.68), 0.04)
        return join([(p, n, t), block])
    # Broken off: the top is a rough slope.
    a = np.linspace(0, TAU, 193)
    s = np.linspace(0, 1, 26)[:, None]
    ring = np.stack([np.sin(a) * 1.7, 0 * a + seed, np.cos(a) * 1.7], -1)
    top = tall + jagged * (0.55 * np.sin(a + seed) + 0.8 * cloud(ring * 1.4, seed, 4, 0.65))
    top[-1] = top[0]
    h = 0.56 + (top - 0.56) * s
    r = 0.50 - 0.012 * h - 0.045 * (np.maximum(np.cos(a * 18), -0.3) + 0.3)
    side = np.stack([np.sin(a) * r, h, np.cos(a) * r], -1)
    n = np.cross(np.gradient(side, axis=0), np.gradient(side, axis=1))
    n *= np.sign((n * np.stack([np.sin(a), 0 * a, np.cos(a)], -1)).sum())
    rings = np.linspace(1, 0, 9)[:, None]
    q = np.stack(np.broadcast_arrays(np.sin(a) * r[-1] * rings, 0 * a[None], np.cos(a) * r[-1] * rings), -1).copy()
    q[..., 1] = tall + (top - tall) * rings**1.5 + jagged * 0.35 * cloud(q * 5 + seed, seed + 9, 3) * (1 - rings**6)
    crown = flat(q, sheet(9, 193), out=lambda m: np.tile([0, 1.0, 0], (len(m), 1)))
    return join([lathe(base), (side, n, sheet(26, 193)), crown])


def drum(seed):
    """A piece of a fallen pillar, lying along X."""
    p, n, t = pillar(1.9, 0.35, seed)
    keep = p[:, 1] >= 0.54
    good = keep[np.asarray(t)].all(1)
    turn = np.array([[0, 1, 0], [-1, 0, 0], [0, 0, 1.0]])
    under = lathe([(0.02, 0.56, 0), (0.47, 0.56, 0)])
    under = (under[0], np.tile([0, -1.0, 0], (len(under[1]), 1)), under[2])
    q, m, u = join([(p, n, np.asarray(t)[good]), under])
    return (q - [0, 1.2, 0]) @ turn.T, m @ turn.T, u


def beam(radius, first, last, low, broken=0.0, seed=3):
    """The stone ring that lay on the pillars: a piece from one angle to the other, in degrees."""
    section = np.array([(-0.55, 0), (0.55, 0), (0.55, 0.30), (0.62, 0.34), (0.62, 0.62), (0.80, 0.72), (0.80, 0.90), (-0.60, 0.90), (-0.60, 0.34), (-0.55, 0.30), (-0.55, 0)])
    a = np.radians(np.linspace(first, last, 25))
    parts = []
    for (r0, h0), (r1, h1) in zip(section[:-1], section[1:]):
        r, h = np.array([r0, r1])[:, None], np.array([h0, h1])[:, None]
        end = broken * lattice(np.stack([r + seed, h * 3, 0 * r], -1), seed)
        turn = a[None] + end * (np.linspace(0, 1, 25)[None] ** 6)
        grid = np.stack([np.sin(turn) * (radius + r), low + h + 0 * turn, np.cos(turn) * (radius + r)], -1)
        out = np.array([h1 - h0, -(r1 - r0)])
        n = np.stack([np.sin(turn) * out[0], out[1] + 0 * turn, np.cos(turn) * out[0]], -1)
        parts.append((grid, n, sheet(2, 25)))
    for k, sign in ((0, -1), (-1, 1)):
        ends = np.concatenate([part[0][:, k] for part in parts])[::2]
        middle = ends.mean(0)
        way = np.array([np.cos(a[k]), 0, -np.sin(a[k])]) * sign
        fan = np.stack([np.repeat(middle[None], len(ends), 0), ends, np.roll(ends, -1, 0)], 1)
        parts.append((fan, np.tile(way, (len(fan) * 3, 1)), np.arange(len(fan) * 3).reshape(-1, 3)))
    return join(parts)


def rib(share, seed):
    """One rib of the dome, from the ring up toward its crown. It stands at +Z and leans to the middle. It ends at `share`."""
    t = np.linspace(0, share, int(60 * share) + 4)
    a = t * np.pi / 2
    line = np.stack([0 * a, 7.9 + 15.0 * np.sin(a), 22.0 * np.cos(a)], -1)
    ahead = np.gradient(line, axis=0)
    ahead /= np.linalg.norm(ahead, axis=1, keepdims=True)
    up = np.cross(ahead, [1.0, 0, 0])
    wide = np.interp(t / share, [0, 0.1, 0.9, 1], [0.34, 0.26, 0.20, 0.17])
    # Where it broke it is bent and torn.
    bend = np.clip((t / share - 0.86) / 0.14, 0, 1) ** 2 * (0 if share > 0.97 else 1)
    line = line + np.stack([bend * 0.5 * np.sin(seed), -bend * 0.7, 0 * bend], -1)
    section = np.array([(-1, -1.6), (1, -1.6), (1, -1.2), (0.35, -1.0), (0.35, 1.0), (1, 1.2), (1, 1.6), (-1, 1.6), (-1, 1.2), (-0.35, 1.0), (-0.35, -1.0), (-1, -1.2), (-1, -1.6)])
    parts = []
    for (x0, y0), (x1, y1) in zip(section[:-1], section[1:]):
        x, y = np.array([x0, x1])[:, None], np.array([y0, y1])[:, None]
        grid = line[None] + np.array([1.0, 0, 0]) * (x * wide)[..., None] + up[None] * (y * wide)[..., None]
        out = np.array([y1 - y0, -(x1 - x0)])
        n = np.array([1.0, 0, 0]) * out[0] + up * out[1]
        parts.append((grid, np.broadcast_to(n, grid.shape), sheet(2, len(t))))
    ends = np.concatenate([part[0][:, -1] for part in parts])[::2]
    fan = np.stack([np.repeat(ends.mean(0)[None], len(ends), 0), ends, np.roll(ends, -1, 0)], 1)
    parts.append((fan, np.tile(ahead[-1], (len(fan) * 3, 1)), np.arange(len(fan) * 3).reshape(-1, 3)))
    return join(parts)


def floor():
    """The round floor itself, its top at nought."""
    a = np.linspace(0, TAU, 145)
    r = np.linspace(0, 26.0, 14)[:, None]
    grid = np.stack(np.broadcast_arrays(np.sin(a) * r, 0.0, np.cos(a) * r), -1)
    return grid, np.tile([0, 1.0, 0], (grid.size // 3, 1)), sheet(14, 145)


def steps():
    """The edge of the round floor: three steps down to the rock."""
    return lathe([(26.0, 0, 0), (26.0, -0.28, 0), (27.0, -0.28, 0), (27.0, -0.56, 0), (28.0, -0.56, 0), (28.0, -0.84, 0), (29.2, -0.84, 0), (29.2, -2.2, 0)], 144)


# ---- the great orrery ---------------------------------------------------------------------------------------------


def hoop(radius, wide, thick, marks=0, teeth=0):
    """A flat ring in the XZ plane with sharp edges, marks cut into its faces and teeth on its rim."""
    count = max(192, teeth * 6)
    a = np.linspace(0, TAU, count + 1)
    rim = radius + thick / 2 + (0.06 * radius / 5 * np.clip(np.cos(a * teeth) * 3, -1, 1) if teeth else 0 * a)
    inner = 0 * a + radius - thick / 2
    parts = []
    at = lambda r, y: np.stack([np.sin(a) * r, 0 * a + y, np.cos(a) * r], -1)
    out = np.stack([np.sin(a), 0 * a, np.cos(a)], -1)
    for first, second, n in ((at(rim, -wide / 2), at(rim, wide / 2), out), (at(inner, wide / 2), at(inner, -wide / 2), -out), (at(rim, wide / 2), at(inner, wide / 2), out * 0 + [0, 1, 0]), (at(rim, -wide / 2), at(inner, -wide / 2), out * 0 + [0, -1, 0])):
        grid = np.stack([first, second])
        parts.append((grid, np.broadcast_to(n, grid.shape), sheet(2, count + 1)))
    for k in range(marks):
        b = k * TAU / marks
        long = 0.42 if k % 6 == 0 else 0.24
        turn = np.array([[np.cos(b), 0, np.sin(b)], [0, 1, 0], [-np.sin(b), 0, np.cos(b)]])
        p, n, t = box((-0.014 * radius / 4, -wide * long, radius + thick / 2 - 0.01), (0.014 * radius / 4, wide * long, radius + thick / 2 + 0.03), 0.006)
        parts.append((p @ turn.T, n @ turn.T, t))
    return join(parts)


def orb(radius, at=(0, 0, 0), detail=48):
    a, b = np.meshgrid(np.linspace(0, np.pi, detail // 2 + 1), np.linspace(0, TAU, detail + 1), indexing="ij")
    n = np.stack([np.sin(a) * np.sin(b), np.cos(a), np.sin(a) * np.cos(b)], -1)
    return n * radius + at, n, sheet(*a.shape)


def rod(a, b, radius, around=14):
    a, b = np.asarray(a, float), np.asarray(b, float)
    way = (b - a) / np.linalg.norm(b - a)
    u = np.cross(way, [0.3, 0.2, 0.9])
    u /= np.linalg.norm(u)
    v = np.cross(way, u)
    t = np.linspace(0, TAU, around + 1)
    n = np.cos(t)[:, None] * u + np.sin(t)[:, None] * v
    return np.stack([a + n * radius, b + n * radius]), np.stack([n, n]), sheet(2, around + 1)


def stand():
    """What the great orrery stands on: a stepped foot of stone. Its pole and claw are brass."""
    return lathe([(4.4, 0, 0), (4.4, 0.7, 0), (3.6, 0.7, 0), (3.6, 1.3, 0), (2.4, 1.5, 0), (1.5, 2.2, 0), (1.1, 3.0, 0), (1.25, 3.0, 0), (1.25, 3.3, 0), (0, 3.3, 0)], 96)


def pole():
    return lathe([(0.7, 3.3, 0), (0.7, 3.5, 0), (0.40, 3.7, 0), (0.30, 4.2, 0), (0.42, 4.5, 0), (0.30, 4.8, 0), (0.22, 6.0, 0), (0.22, 8.5, 0), (0.34, 8.7, 0), (0.34, 9.1, 0), (0.0, 9.2, 0)], 40)


def cradle():
    """Two half hoops that carry the outer ring."""
    a = np.linspace(-np.pi / 2, np.pi / 2, 60)
    parts = []
    for spin in (0, np.pi / 2):
        for side in (0.16, -0.16):
            line = np.stack([np.sin(a) * 6.55, 12.0 - np.cos(a) * 6.55, 0 * a + side], -1)
            turn = np.array([[np.cos(spin), 0, np.sin(spin)], [0, 1, 0], [-np.sin(spin), 0, np.cos(spin)]])
            line = line @ turn.T
            for p, q in zip(line[:-1], line[1:]):
                parts.append(rod(p, q, 0.075, 8))
    return join(parts)


# ---- for the spells ----------------------------------------------------------------------------------------------


def tube(open_=0.0):
    """A pipe a metre tall and a metre wide each way, for shaders that make fire, water and light of it. U goes round, V up."""
    a, h = np.linspace(0, TAU, 97), np.linspace(0, 1, 49)
    r = (1 + open_ * h**2)[:, None]
    grid = np.stack(np.broadcast_arrays(np.sin(a)[None] * r, h[:, None], np.cos(a)[None] * r), -1)
    n = np.broadcast_to(np.stack([np.sin(a), 0 * a, np.cos(a)], -1)[None], grid.shape)
    u, v = np.meshgrid(a / TAU, h)
    return grid, n, sheet(49, 97), np.stack([u, v], -1)


def dome():
    """Half a ball, for the shield."""
    a, b = np.meshgrid(np.linspace(0, np.pi / 2, 33), np.linspace(0, TAU, 97), indexing="ij")
    n = np.stack([np.sin(a) * np.sin(b), np.cos(a), np.sin(a) * np.cos(b)], -1)
    return n, n, sheet(33, 97)


def needle(a, b, wide, sides=6, spin=0.0, tip=0.55):
    """A crystal: a prism from `a` that is cut to a point at `b`."""
    a, b = np.asarray(a, float), np.asarray(b, float)
    way = b - a
    way = way / np.linalg.norm(way)
    u = np.cross(way, [0.31, 0.2, 0.93])
    u /= np.linalg.norm(u)
    v = np.cross(way, u)
    t = np.linspace(0, TAU, sides + 1)[:-1] + spin
    ring = np.cos(t)[:, None] * u + np.sin(t)[:, None] * v
    points = np.concatenate([a + ring * wide * 0.72, a + (b - a) * tip + ring * wide, [b]])
    faces = []
    for k in range(sides):
        m = (k + 1) % sides
        faces += [(k, m, sides + m), (k, sides + m, sides + k), (sides + k, sides + m, 2 * sides)]
    middle = lambda c: c - (a + ((c - a) @ way)[:, None] * way)
    return flat(points, faces, out=middle)


def glass_tree(seed):
    """A tree of glass: a trunk of long crystals, boughs that fork, and a crown of blades. About a metre tall."""
    random = np.random.default_rng(seed)
    parts = []

    def grow(at, way, long, wide, level):
        end = at + way * long
        parts.append(needle(at - way * wide * 0.6, end + way * long * (0.16 if level < 3 else 0.5), wide, 6 if level < 2 else 4, random.uniform(0, 1), 0.72 if level < 3 else 0.4))
        if level == 3:
            return
        for k in range((4, 3, 3)[level]):
            turn = random.uniform(0, TAU) if level else k * TAU / 4 + random.uniform(-0.4, 0.4)
            side = np.cross(way, [np.cos(turn), 0.15, np.sin(turn)])
            side /= np.linalg.norm(side)
            open_ = random.uniform(0.45, 0.85)
            bough = way * np.cos(open_) + side * np.sin(open_) + [0, 0.18, 0]
            grow(at + way * long * random.uniform(0.62, 1.0), bough / np.linalg.norm(bough), long * random.uniform(0.52, 0.70), wide * 0.56, level + 1)

    lean = np.array([random.uniform(-0.12, 0.12), 1, random.uniform(-0.12, 0.12)])
    grow(np.zeros(3), lean / np.linalg.norm(lean), 0.40, 0.040, 0)
    for k in range(7):
        t = random.uniform(0, TAU)
        parts.append(needle((np.cos(t) * 0.03, -0.03, np.sin(t) * 0.03), (np.cos(t) * random.uniform(0.08, 0.17), random.uniform(0.06, 0.20), np.sin(t) * random.uniform(0.08, 0.17)), 0.020, 5))
    return join(parts)


# ---- rock ---------------------------------------------------------------------------------------------------------


def boulder(seed, rough=0.34, detail=30, squash=(1, 0.8, 0.9)):
    a, b = np.meshgrid(np.linspace(0, np.pi, detail), np.linspace(0, TAU, detail * 2), indexing="ij")
    way = np.stack([np.sin(a) * np.cos(b), np.cos(a), np.sin(a) * np.sin(b)], -1)
    rng = np.random.default_rng(seed)
    cuts = rng.normal(size=(16, 3))
    cuts /= np.linalg.norm(cuts, axis=1, keepdims=True)
    reach = np.min([rng.uniform(0.72, 1.0) / np.maximum(way @ c, 0.25) for c in cuts], axis=0)
    r = np.minimum(reach, 1.15) * (1 + rough * 0.35 * cloud(way * 2.2, seed, 5, 0.55))
    p = way * r[..., None] * squash
    p[:, -1] = p[:, 0]
    return flat(p, sheet(*a.shape), out=lambda m: m)


def mountains():
    """The rock under the floor, the drop round it, and peaks on every side. A grid of turns and growing distances."""
    turns, rows = 541, 210
    a = np.linspace(0, TAU, turns)
    r = 25.5 * np.exp(np.linspace(0, 1, rows) ** 1.12 * np.log(2600 / 25.5))
    x, z = np.sin(a)[None] * r[:, None], np.cos(a)[None] * r[:, None]
    far = r[:, None]
    p = np.stack([x, 0 * x, z], -1)
    ridge = lambda scale, seed, octaves: 1 - np.abs(cloud(p / scale, seed, octaves, 0.52)) * 1.9
    step = lambda low, high, v: (lambda t: t * t * (3 - 2 * t))(np.clip((v - low) / (high - low), 0, 1))
    # The summit: a shelf of rough rock that ends in a cliff, not at the same place on every side.
    edge = 41 + 9 * cloud(np.stack([np.sin(a) * 1.5, 0 * a, np.cos(a) * 1.5], -1), 5, 3)[None]
    shelf = -2.0 + 1.3 * cloud(p / 7, 11, 5) * step(27, 33, far) - 0.05 * np.maximum(far - 28, 0)
    fall = np.maximum(far - edge, 0)
    height = shelf - 46 * step(0, 24, fall) - 95 * step(18, 190, fall) + 9 * cloud(p / 16, 23, 5) * step(0, 20, fall)
    range_ = np.clip(ridge(420, 31, 7), 0, 1) ** 2 * 330 + np.clip(ridge(900, 47, 5), 0, 1) ** 1.6 * 420
    height = height + range_ * step(230, 1000, far) * (0.75 + 0.45 * cloud(p / 1500, 53, 2)) + 30 * cloud(p / 60, 61, 5) * step(60, 260, far)
    # Lower before her, so the sky and the orrery have room; the peaks stand to the sides and behind.
    height -= 90 * step(200, 900, far) * np.exp(-((((a + np.pi) % TAU - np.pi) / 0.6) ** 2))[None]
    height[:, -1] = height[:, 0]
    grid = np.stack([x, height, z], -1)
    n = np.cross(np.gradient(grid, axis=0), np.gradient(grid, axis=1))
    n *= np.sign(n[..., 1:2])
    n[:, 0] = n[:, -1] = n[:, 0] + n[:, -1]
    cut = 74  # near and far are two meshes, so the near one can cast a shadow
    write("summit__Rock", grid[: cut + 1], n[: cut + 1], sheet(cut + 1, turns))
    write("peaks__Peaks", grid[cut:], n[cut:], sheet(rows - cut, turns))


MAKERS = {
    "pillar": lambda: write("pillar__Marble", *pillar(7.0)),
    "stump": lambda: [write(f"stump{k}__Marble", *pillar(tall, 0.9, k)) for k, tall in ((1, 1.7), (2, 3.4), (3, 5.0))],
    "drum": lambda: [write(f"drum{k}__Marble", *drum(k)) for k in (4, 5)],
    "beam": lambda: [write(f"beam{k}__Marble", *beam(22, -10, last, 7.0, torn, k)) for k, last, torn in ((1, 10, 0.0), (2, 4, 0.06))],
    "rib": lambda: [write(f"rib{k}__Bronze", *rib(share, k)) for k, share in ((1, 0.98), (2, 0.62), (3, 0.36))],
    "floor": lambda: write("floor__Dial", *floor()),
    "tube": lambda: (write("tube__Flame", *tube()), write("horn__Flame", *tube(1.6))),
    "dome": lambda: write("dome__Shield", *dome()),
    "glass": lambda: [write(f"glass{k}__Glass", *glass_tree(k)) for k in (1, 2, 3)],
    "spike": lambda: write("spike__Glass", *join([needle((0, -0.1, 0), (0.05, 1, 0.02), 0.13), needle((0.05, -0.1, 0.03), (0.32, 0.62, 0.12), 0.08), needle((-0.05, -0.1, 0), (-0.30, 0.50, -0.05), 0.08), needle((0, -0.1, -0.04), (0.04, 0.44, -0.30), 0.07)])),
    "steps": lambda: write("steps__Marble", *steps()),
    "stand": lambda: (write("stand__Marble", *stand()), write("pole__Brass", *join([pole(), cradle()]))),
    "hoop": lambda: (write("hoop1__Brass", *hoop(6.4, 0.75, 0.16, 72)), write("hoop2__Brass", *hoop(5.5, 0.34, 0.30, 0, 72)), write("hoop3__Brass", *hoop(4.5, 0.55, 0.12, 48)), write("hoop4__Brass", *hoop(3.3, 0.20, 0.20, 0, 48))),
    "orb": lambda: write("orb__Marble", *orb(1.0)),
    "rock": lambda: [write(f"rock{k}__Rock", *boulder(k, 0.34, 30, squash)) for k, squash in ((1, (1, 0.8, 0.9)), (2, (1.1, 0.6, 0.8)), (3, (0.8, 1.1, 0.75)))],
    "shard": lambda: [write(f"shard{k}__Rock", *boulder(20 + k, 0.2, 12, squash)) for k, squash in ((1, (1, 0.6, 0.7)), (2, (0.7, 0.9, 0.5)))],
    "mountains": mountains,
}
if __name__ == "__main__":
    for name in sys.argv[1:] or MAKERS:
        MAKERS[name]()
