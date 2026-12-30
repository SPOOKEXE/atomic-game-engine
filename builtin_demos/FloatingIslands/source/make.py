"""Makes the rock of FloatingIslands: islands that hang in the air on nothing, with spikes of stone under them.

    uv run --with numpy --with numba --with scikit-image --with meshoptimizer builtin_demos/FloatingIslands/source/make.py [name...]

Each rock is a field of distances: a few leaning cones make the body, spikes hang from its underside, and blocks, beds
and cracks break its face. The field is cut into triangles, thinned out, and the normals are taken from the fine field
again, so few triangles show many edges. Y is up, zero is the top, one unit is a metre.

UVs are no places on a picture, for the shader lays its pictures from three sides. U is how open a point is to the
sky, 0.02 to 0.98: at 1 it would start again at 0 in every other pixel. V is not used.

`libraries/IslandRock/Rocks.luau` gets the box of every mesh and where ivy holds on to it.
"""
import base64
import json
import math
import struct
import sys
from pathlib import Path

import meshoptimizer
import numba as nb
import numpy as np
from skimage import measure

DEMO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(DEMO.parent / "shared/tools"))
import roundglb

MESHES = DEMO / "assets/mesh"
MANIFEST = DEMO / "libraries/IslandRock/Rocks.luau"

fast = nb.njit(cache=False, fastmath=True, inline="never")


@fast
def hashed(x, y, z, seed):
    h = (x * 374761393 + y * 668265263 + z * 2147483647 + seed * 1274126177) & 0xFFFFFFFF
    h = ((h ^ (h >> 13)) * 1274126177) & 0xFFFFFFFF
    return ((h ^ (h >> 16)) & 0xFFFF) / 65535.0


@fast
def noise(x, y, z, seed):
    """Smooth noise from -1 to 1."""
    i, j, k = math.floor(x), math.floor(y), math.floor(z)
    u, v, w = x - i, y - j, z - k
    u, v, w = u * u * (3 - 2 * u), v * v * (3 - 2 * v), w * w * (3 - 2 * w)
    total = 0.0
    for a in range(2):
        for b in range(2):
            for c in range(2):
                share = (u if a else 1 - u) * (v if b else 1 - v) * (w if c else 1 - w)
                total += share * hashed(int(i) + a, int(j) + b, int(k) + c, seed)
    return total * 2 - 1


@fast
def octaves(x, y, z, seed, count):
    total, gain = 0.0, 1.0
    for k in range(count):
        total += gain * noise(x + 7.7 * k, y - 3.1 * k, z + 5.3 * k, seed + k)
        x, y, z, gain = x * 2.03, y * 2.03, z * 2.03, gain * 0.5
    return total


@fast
def smooth(low, high, x):
    t = min(max((x - low) / (high - low), 0.0), 1.0)
    return t * t * (3 - 2 * t)


@fast
def blocks(x, y, z, seed):
    """Rock broken into blocks: how far the face of the block here stands out, -1 to 1, with a lean of its own, and
    how near the joint to the next one is, 0 on it."""
    i, j, k = int(math.floor(x)), int(math.floor(y)), int(math.floor(z))
    best, second, out = 9.0, 9.0, 0.0
    for a in range(i - 1, i + 2):
        for b in range(j - 1, j + 2):
            for c in range(k - 1, k + 2):
                r, s, t = hashed(a, b, c, seed), hashed(a, b, c, seed + 1), hashed(a, b, c, seed + 2)
                dx, dy, dz = x - a - 0.15 - 0.7 * r, y - b - 0.15 - 0.7 * s, z - c - 0.15 - 0.7 * t
                # Between a box and a ball, so joints run mostly level and upright.
                far = 0.6 * max(abs(dx), abs(dy), abs(dz)) + 0.4 * math.sqrt(dx * dx + dy * dy + dz * dz)
                if far < best:
                    second, best = best, far
                    out = 2 * hashed(a, b, c, seed + 3) - 1 + 1.1 * (r - 0.5) * dx + 1.4 * (s - 0.5) * dy + 1.1 * (t - 0.5) * dz
                elif far < second:
                    second = far
    return out, second - best


@fast
def union(a, b, k):
    """The nearer of two, rounded where they meet over `k` metres."""
    h = max(k - abs(a - b), 0.0) / k
    return min(a, b) - h * h * k * 0.25


@fast
def body(x, y, z, lobes, top, seed):
    """Metres to the plain body, below zero inside it. A lobe is a cone that hangs from the top:
    x, z, radius, depth, how far its tip leans in x and z, how blunt it is, and the height of its top.
    With less than nothing for how blunt, it stands on the ground and gets wider on the way down."""
    # Outlines are no circles, and they wander on the way down.
    wx = 2.2 * octaves(x * 0.07, y * 0.05, z * 0.07, seed + 11, 3)
    wz = 2.2 * octaves(x * 0.07, y * 0.05, z * 0.07, seed + 23, 3)
    best = 1e9
    for n in range(lobes.shape[0]):
        cx, cz, radius, depth, tx, tz, blunt, high = lobes[n]
        t = min(max((high - y) / depth, 0.0), 1.2)
        ax, az = x + wx - cx - tx * t * t, z + wz - cz - tz * t * t
        far = math.sqrt(ax * ax + az * az)
        angle = math.atan2(az, ax)
        edge = radius * (1 + 0.13 * noise(1.9 * math.cos(angle) + n * 9, 1.9 * math.sin(angle), n * 3.1, seed + 5))
        # The rim draws in a little at the very top and the sides fall away under it.
        if blunt > 0:
            profile = max(1 - t, 0.0) ** blunt * (0.93 + 0.07 * smooth(0.0, 0.07, t))
        else:
            profile = 0.56 + 0.44 * t ** -blunt
        side = (far - edge * profile) * 0.8
        lid = y - high - (0.9 * octaves(x * 0.09, 0.0, z * 0.09, seed + 31, 3) + top * max(1 - far / edge, 0.0))
        bottom = (high - depth - y) * 0.7
        d = max(side, bottom)
        # A rounded edge.
        h = max(1.6 - abs(d - lid), 0.0) / 1.6
        d = max(d, lid) + h * h * 1.6 * 0.25
        best = d if n == 0 else union(best, d, 3.0)
    return best


@fast
def spiked(x, y, z, d, spikes, seed):
    """The body with what hangs from it: x, z, root height, length, radius, lean x, lean z."""
    for n in range(spikes.shape[0]):
        cx, cz, root, length, radius, lx, lz = spikes[n]
        dx, dz = x - cx, z - cz
        if abs(dx) > radius + 3 or abs(dz) > radius + 3 or y > root + 3 or y < root - length - 2:
            continue
        t = (root - y) / length
        if t < -0.2:
            continue
        t = max(t, 0.0)
        dx -= lx * t
        dz -= lz * t
        r = radius * (max(1 - t, 0.0) ** 0.72) * (1 + 0.28 * noise(cx + x * 0.8, y * 0.45, cz + z * 0.8, seed + 41))
        # Flutes down its side.
        r *= 1 + 0.2 * noise(x * 1.9, y * 0.2, z * 1.9, seed + 43) + 0.12 * noise(x * 0.9, y * 1.7, z * 0.9, seed + 47)
        far = math.sqrt(dx * dx + dz * dz) - r
        if t > 1:
            far = max(far, (t - 1) * length)
        d = union(d, far * 0.93, 1.1)
    return d


@fast
def broken(x, y, z, d, kind, seed):
    """Breaks the face up. `kind` 0 is an island of beds, 1 a crag of upright limestone."""
    if d > 5 or d < -5:
        return d
    wx = x + 1.3 * octaves(x * 0.11, y * 0.11, z * 0.11, seed + 51, 3)
    wy = y + 1.1 * octaves(x * 0.09, y * 0.14, z * 0.09, seed + 61, 3)
    wz = z + 1.3 * octaves(x * 0.11, y * 0.11, z * 0.11, seed + 71, 3)
    if kind == 0:
        a, joint = blocks(wx / 6.5, wy / 3.6, wz / 6.5, seed + 81)
        b, crack = blocks(wx / 2.6, wy / 1.9, wz / 2.6, seed + 91)
        # Its tip is one stem of stone and no pile of blocks.
        whole = 1 - 0.85 * smooth(-7.0, -16.0, y)
        d -= whole * (0.95 * a + 0.24 * b)
        d += whole * (0.5 * (1 - smooth(0.0, 0.09, joint)) + 0.13 * (1 - smooth(0.0, 0.08, crack)))
        # Thin soft beds that frost has eaten out.
        bed = abs((wy * 0.13 + 0.1) % 1.0 - 0.5)
        d += whole * 0.5 * (1 - smooth(0.02, 0.06, bed)) * smooth(0.0, 0.4, noise(x * 0.12, y * 0.12, z * 0.12, seed + 7))
        # Lower down it is drawn out into upright ribs, as whatever runs down a rock for ages leaves it.
        rib = noise(wx * 0.62, wy * 0.06, wz * 0.62, seed + 17)
        d -= 0.65 * rib * smooth(-9.0, -17.0, y)
    else:
        a, joint = blocks(wx / 6.2, wy / 11.0, wz / 6.2, seed + 81)
        b, crack = blocks(wx / 2.3, wy / 4.6, wz / 2.3, seed + 91)
        d -= 1.35 * a + 0.36 * b
        d += 0.8 * (1 - smooth(0.0, 0.08, joint)) + 0.18 * (1 - smooth(0.0, 0.08, crack))
        # Rain has cut runnels into it.
        runnel = 1 - abs(noise(wx * 0.55, wy * 0.05, wz * 0.55, seed + 13))
        d += 0.5 * smooth(0.78, 1.0, runnel)
        bed = abs((wy * 0.075 + 0.1) % 1.0 - 0.5)
        d += 0.7 * (1 - smooth(0.02, 0.05, bed)) * smooth(0.0, 0.5, noise(x * 0.1, y * 0.1, z * 0.1, seed + 7))
    d += 0.05 * octaves(x * 1.3, y * 1.3, z * 1.3, seed + 111, 3)
    return d


@fast
def dug(x, y, z, d, pools):
    """Hollows for water: x, z, radius, floor, and the way out of it: to x, z, half its width and the floor there."""
    for n in range(pools.shape[0]):
        cx, cz, radius, floor, ox, oz, half, low = pools[n]
        far = math.sqrt((x - cx) ** 2 + (z - cz) ** 2) / radius
        # Stones on its bed. A level one ends as a few long triangles, over which paint can not be scattered.
        stones = 0.3 * noise(x * 0.9, 0.0, z * 0.9, 41) + 0.12 * noise(x * 2.6, 0.0, z * 2.6, 43)
        d = max(d, -max(far * radius - radius, floor + 1.1 * far ** 4 + stones - y) * 0.7)
        # The way out, a groove that goes on past the rim.
        wx, wz = ox - cx, oz - cz
        long = math.sqrt(wx * wx + wz * wz)
        wx, wz = wx / long, wz / long
        along = (x - cx) * wx + (z - cz) * wz
        aside = abs((x - cx) * wz - (z - cz) * wx) + 0.35 * noise(along * 0.5, 0.0, y * 0.4, 77)
        ground = floor + (low - floor) * min(max(along / long, 0.0), 1.0)
        groove = max(aside - half, ground + 0.5 * (aside / half) ** 4 + 0.3 * stones - y, -along, along - long - 5)
        d = max(d, -groove * 0.7)
    return d


@fast
def field(x, y, z, lobes, spikes, pools, top, kind, seed, fine):
    d = body(x, y, z, lobes, top, seed)
    if d > 14:
        return d
    if fine:
        d = broken(x, y, z, d, kind, seed)
    d = spiked(x, y, z, d, spikes, seed)
    if pools.shape[0]:
        d = dug(x, y, z, d, pools)
    return d


@nb.njit(parallel=True, fastmath=True)
def fill(low, step, shape, lobes, spikes, pools, top, kind, seed, fine):
    out = np.empty(shape, np.float32)
    for i in nb.prange(shape[0]):
        for j in range(shape[1]):
            for k in range(shape[2]):
                out[i, j, k] = field(low[0] + i * step, low[1] + j * step, low[2] + k * step, lobes, spikes, pools, top, kind, seed, fine)
    return out


@nb.njit(parallel=True, fastmath=True)
def shaded(points, normals, lobes, spikes, pools, top, kind, seed):
    """How open each point is, from the field itself: how much room there is out from it, near by and far off."""
    out = np.empty(len(points), np.float32)
    for n in nb.prange(len(points)):
        p, q = points[n], normals[n]
        closed = 0.0
        for far, share in ((0.35, 0.22), (0.9, 0.22), (2.2, 0.22), (5.0, 0.2), (10.0, 0.14)):
            # Half towards the sky, for from there comes most of the light.
            x, y, z = p[0] + q[0] * far, p[1] + (q[1] * 0.75 + 0.25) * far, p[2] + q[2] * far
            d = field(x, y, z, lobes, spikes, pools, top, kind, seed, far < 3)
            closed += share * min(max(1 - d / (far * 0.8), 0.0), 1.5)
        out[n] = max(1 - closed, 0.0)
    return out


@nb.njit(parallel=True, fastmath=True)
def slopes(points, eps, lobes, spikes, pools, top, kind, seed):
    out = np.empty(points.shape, np.float64)
    for n in nb.prange(len(points)):
        x, y, z = points[n]
        gx = field(x + eps, y, z, lobes, spikes, pools, top, kind, seed, True) - field(x - eps, y, z, lobes, spikes, pools, top, kind, seed, True)
        gy = field(x, y + eps, z, lobes, spikes, pools, top, kind, seed, True) - field(x, y - eps, z, lobes, spikes, pools, top, kind, seed, True)
        gz = field(x, y, z + eps, lobes, spikes, pools, top, kind, seed, True) - field(x, y, z - eps, lobes, spikes, pools, top, kind, seed, True)
        far = math.sqrt(gx * gx + gy * gy + gz * gz) + 1e-9
        out[n, 0], out[n, 1], out[n, 2] = gx / far, gy / far, gz / far
    return out


def hang(r, lobes, top, seed, count, rim, length, radius, bare=4.0):
    """Spikes under a body: a curtain near its rim and single ones under its middle. None
    begins less than `bare` metres under the top, so a face of rock is left above them."""
    none, out = np.zeros((0, 7)), []
    tries = 0
    while len(out) < count and tries < 40000:
        tries += 1
        lobe = lobes[r.integers(len(lobes))]
        near = r.random() < rim
        if not near and r.random() < 0.35:
            lobe = lobes[0]
        angle, far = r.uniform(0, 2 * math.pi), r.uniform(0.5, 0.93) if near else r.random() * 0.7
        x, z = lobe[0] + math.cos(angle) * far * lobe[2], lobe[1] + math.sin(angle) * far * lobe[2]
        # They hang in groups with bare rock between.
        if noise(x * 0.16, 0.5, z * 0.16, seed + 3) + 0.25 < r.random() * 0.7:
            continue
        y = lobe[7] - lobe[3] * 1.05
        while y < lobe[7] and body(x, y, z, lobes, top, seed) > -0.6:
            y += 0.4
        if y > lobe[7] - bare * r.uniform(0.8, 1.6):
            continue
        size = r.uniform(0.45, 1.0) ** 1.5
        out.append((x, z, y + 0.6, 0.6 + length * size * (1.0 if near else 0.7) * r.uniform(0.6, 1.1), radius * (0.35 + 0.75 * size), r.uniform(-0.5, 0.5), r.uniform(-0.5, 0.5)))
    return np.array(out) if out else none


# x, z, radius, depth, lean of the tip in x and z, blunt, top.
ROCKS = {
    # The one that everything else is arranged round: wide, its deepest point left of its middle.
    "great": dict(lobes=[(-1, 0, 19, 40, -1, 2, 1.15, 0), (12, -2, 14, 24, -3, 0, 0.8, 0.5), (-15, 3, 12, 13, 4, -1, 0.75, -0.6), (3, 9, 11, 17, -3, -5, 0.8, -0.4)],
                  spikes=dict(count=230, rim=0.6, length=23, radius=1.15, bare=8.5), pools=[(-7, 5, 5.2, -1.5, -21, 13, 1.5, -1.5)], top=1.2, kind=0, seed=7, ivy=13, trees=6.5, bushes=2.4, budget=120000),
    "shelf": dict(lobes=[(0, 0, 13, 18, 3, 1, 1.0, 0), (9, 3, 9, 9, -2, 0, 0.7, 0.3), (-8, -3, 9, 10, 2, 1, 0.75, -0.3)],
                  spikes=dict(count=170, rim=0.55, length=16, radius=0.85, bare=5), top=1.0, kind=0, seed=21, ivy=9, trees=7, bushes=2.4, budget=60000),
    "clod": dict(lobes=[(0, 0, 7.5, 11, 1.5, 0.5, 0.9, 0), (4, 1, 5.5, 6, -1, 0, 0.7, 0.2)],
                 spikes=dict(count=80, rim=0.55, length=9, radius=0.55), top=0.8, kind=0, seed=33, ivy=6, trees=6, bushes=2.2, budget=30000),
    # Pillars of limestone, higher than wide.
    "crag": dict(lobes=[(0, 0, 15, 58, 3, 2, 0.32, 0), (-7, 3, 11, 50, 6, -1, 0.34, 6), (8, -4, 10.5, 45, -3, 3, 0.36, -4), (4, 9, 8, 30, -3, -5, 0.6, -11), (-12, -2, 6, 24, 4, 1, 0.6, -14)],
                 spikes=dict(count=40, rim=0.3, length=10, radius=1.2), top=3.5, kind=1, seed=45, ivy=22, trees=3.6, bushes=1.25, budget=110000),
    "spire": dict(lobes=[(0, 0, 9, 50, -2, 1, 0.4, 0), (4, 2, 6, 34, -3, -1, 0.45, -5), (-4, -3, 5.5, 30, 2, 2, 0.45, -8)],
                  spikes=dict(count=14, rim=0.3, length=7, radius=0.8), top=3.0, kind=1, seed=58, ivy=18, trees=4, bushes=1.9, budget=55000),
    # A stack that stands in the valley.
    "stack": dict(lobes=[(0, 0, 30, 150, 3, -2, -1.3, 0), (10, 6, 19, 130, 6, 4, -1.2, -17), (-12, -4, 17, 110, -7, 2, -1.2, -34)],
                  spikes=dict(count=2, rim=0.3, length=5, radius=0.8), top=3.0, kind=1, seed=77, ivy=5, trees=7, bushes=5, budget=50000, step=0.4),
}


def write(path, p, n, t, i):
    p, n, t = p.astype("<f4"), n.astype("<f4"), t.astype("<f4")
    wide = len(p) > 65535
    index = i.astype("<u4" if wide else "<u2").tobytes()
    index += b"\0" * (-len(index) % 4)
    chunks, views, at = [p.tobytes(), n.tobytes(), t.tobytes(), index], [], 0
    for k, chunk in enumerate(chunks):
        views.append({"buffer": 0, "byteOffset": at, "byteLength": len(chunk), "target": 34963 if k == 3 else 34962})
        at += len(chunk)
    tree = {
        "asset": {"version": "2.0", "generator": "FloatingIslands"}, "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"mesh": 0}],
        "meshes": [{"primitives": [{"attributes": {"POSITION": 0, "NORMAL": 1, "TEXCOORD_0": 2}, "indices": 3}]}],
        "accessors": [
            {"bufferView": 0, "componentType": 5126, "count": len(p), "type": "VEC3", "min": p.min(0).tolist(), "max": p.max(0).tolist()},
            {"bufferView": 1, "componentType": 5126, "count": len(n), "type": "VEC3"},
            {"bufferView": 2, "componentType": 5126, "count": len(t), "type": "VEC2"},
            {"bufferView": 3, "componentType": 5125 if wide else 5123, "count": i.size, "type": "SCALAR"},
        ],
        "bufferViews": views, "buffers": [{"byteLength": at}],
    }
    head = json.dumps(tree, separators=(",", ":")).encode()
    head += b" " * (-len(head) % 4)
    whole = b"".join(chunks)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(struct.pack("<IIIII", 0x46546C67, 2, 28 + len(head) + len(whole), len(head), 0x4E4F534A) + head + struct.pack("<II", len(whole), 0x004E4942) + whole)
    roundglb.settle(path)


def carve(name, step):
    rock = ROCKS[name]
    r = np.random.default_rng(rock["seed"])
    lobes = np.array(rock["lobes"], float)
    top, kind, seed = float(rock["top"]), rock["kind"], rock["seed"]
    spikes = hang(r, lobes, top, seed, **rock["spikes"])
    pools = np.array(rock.get("pools", np.zeros((0, 8))), float).reshape(-1, 8)
    args = (lobes, spikes, pools, top, kind, seed)
    wide = np.max(lobes[:, 2]) * 0.35 + 5
    low = np.array([np.min(lobes[:, 0] - lobes[:, 2]) - wide, min(np.min(lobes[:, 7] - lobes[:, 3]), np.min(spikes[:, 2] - spikes[:, 3])) - 3, np.min(lobes[:, 1] - lobes[:, 2]) - wide])
    high = np.array([np.max(lobes[:, 0] + lobes[:, 2]) + wide, np.max(lobes[:, 7]) + top + 6, np.max(lobes[:, 1] + lobes[:, 2]) + wide])
    shape = tuple(int(v) for v in np.ceil((high - low) / step) + 1)
    values = fill(low, step, shape, *args, True)
    points, faces, _, _ = measure.marching_cubes(values, 0.0, spacing=(step,) * 3)
    del values
    points = points + low
    # Only the largest piece: crumbs that broke off would hang beside it.
    from scipy.sparse import coo_matrix
    from scipy.sparse.csgraph import connected_components
    edges = np.concatenate([faces[:, :2], faces[:, 1:]])
    _, piece = connected_components(coo_matrix((np.ones(len(edges), bool), edges.T), shape=(len(points),) * 2), directed=False)
    largest = np.argmax(np.bincount(piece))
    faces = faces[piece[faces[:, 0]] == largest]
    known, faces = np.unique(faces, return_inverse=True)
    points, faces = points[known].astype(np.float32), faces.reshape(-1, 3)
    print(f"{name}: {shape} cells, {len(faces)} triangles, {len(spikes)} spikes", flush=True)
    # This one never folds a triangle over its neighbours, where the two would flicker through each other.
    if len(faces) > rock["budget"]:
        order, less = faces.astype(np.uint32).ravel(), np.zeros(faces.size, np.uint32)
        held = meshoptimizer.simplify(less, order, np.ascontiguousarray(points, np.float32), target_index_count=rock["budget"] * 3, target_error=0.05)
        known, faces = np.unique(less[:held], return_inverse=True)
        points, faces = points[known], faces.reshape(-1, 3)
    points = points.astype(np.float64)
    a, b, c = (points[faces[:, k]] for k in range(3))
    faces = faces[np.linalg.norm(np.cross(b - a, c - a), axis=1) > 1e-5]
    normals = slopes(points, 0.14, *args)
    # Outside is where the field grows.
    if np.median(outward(points, faces, normals)) < 0:
        faces = faces[:, ::-1]
    print(f"  {int((outward(points, faces, normals) < 0).sum())} triangles look the wrong way", flush=True)
    open_ = shaded(points, normals, *args)
    return points, normals, open_, faces, args


def outward(points, faces, normals):
    """How far each triangle looks the way its corners do: -1 to 1."""
    a, b, c = (points[faces[:, k]] for k in range(3))
    across = np.cross(b - a, c - a)
    way = normals[faces].sum(1)
    return np.einsum("ij,ij->i", across, way) / np.maximum(np.linalg.norm(across, axis=1) * np.linalg.norm(way, axis=1), 1e-12)


# What a hold is for.
MAT, STRAND, BUSH, TREE = 0, 1, 2, 3


def holds(name, points, normals, open_, faces, args):
    """Where plants hold on to the rock: mats of ivy over its rim and down its sides, strands of it that hang free,
    bushes on ledges and trees on top. Rows of x, y, z, the normal, metres of size and what it is for."""
    rock = ROCKS[name]
    r = np.random.default_rng(rock["seed"] + 1000)
    a, b, c = (points[faces[:, k]] for k in range(3))
    area = np.linalg.norm(np.cross(b - a, c - a), axis=1) / 2
    count = int(area.sum() * 5)
    pick = r.choice(len(faces), count, p=area / area.sum())
    u, v = r.random(count), r.random(count)
    over = u + v > 1
    u[over], v[over] = 1 - u[over], 1 - v[over]
    at = a[pick] + (b - a)[pick] * u[:, None] + (c - a)[pick] * v[:, None]
    n = normals[faces[pick, 0]] * (1 - u - v)[:, None] + normals[faces[pick, 1]] * u[:, None] + normals[faces[pick, 2]] * v[:, None]
    n /= np.linalg.norm(n, axis=1)[:, None]
    lobes, pools, seed = args[0], args[2], args[5]
    light = open_[faces[pick, 0]]
    out, taken = [], {}

    def free(p, kind, apart):
        cell = tuple(int(math.floor(q / apart)) for q in p)
        for i in range(-1, 2):
            for j in range(-1, 2):
                for k in range(-1, 2):
                    for q in taken.get((kind, cell[0] + i, cell[1] + j, cell[2] + k), ()):
                        if np.linalg.norm(q - p) < apart:
                            return False
        taken.setdefault((kind, *cell), []).append(p)
        return True

    for p, q, bright in zip(at, n, light):
        x, y, z = p
        # Metres under the top of the lobe it belongs to.
        lobe = min(lobes, key=lambda l: math.hypot(x - l[0], z - l[1]) / l[2])
        under = lobe[7] - y
        water = min((math.hypot(x - w[0], z - w[1]) - w[2] for w in pools), default=99.0)
        way = min((abs((x - w[0]) * (w[5] - w[1]) - (z - w[1]) * (w[4] - w[0])) / math.hypot(w[4] - w[0], w[5] - w[1]) - w[6] if (x - w[0]) * (w[4] - w[0]) + (z - w[1]) * (w[5] - w[1]) > 0 else 99.0 for w in pools), default=99.0)
        dry = min(water, way)
        # It runs down in tongues and leaves the rock bare between them.
        tongue = octaves(x * 0.13, y * 0.02, z * 0.13, seed + 201, 3)
        reach = rock["ivy"] * (0.12 + max(tongue + 0.15, 0.0) * 1.5)
        side = q[1] < 0.8
        if side and q[1] > -0.35 and under < reach and dry > 0.7 and r.random() < min(1.3 - under / reach, 1.0) and free(p, MAT, 0.62):
            out.append((*p, *q, r.uniform(0.75, 1.35), MAT))
        if side and -0.75 < q[1] < 0.55 and under < reach * 1.15 and dry > 0.7 and tongue > -0.35 and free(p, STRAND, 1.0):
            # How far it can hang before it meets rock again.
            foot, room = p + q * 0.3, 0.0
            while room < 9 and field(foot[0], foot[1] - room - 0.5, foot[2], *args, False) > 0.0:
                room += 0.5
            if room > 1.2:
                out.append((*(p + q * 0.12), *q, min(room, r.uniform(1.5, 9.0)), STRAND))
        if q[1] > 0.55 and bright > 0.35 and dry > 0.9:
            top = under < 5 and q[1] > 0.7
            if top and r.random() < 0.5 and free(p, TREE, rock["trees"]):
                out.append((*p, *q, r.uniform(0.6, 1.15), TREE))
            elif free(p, BUSH, rock["bushes"]) and noise(x * 0.17, y * 0.17, z * 0.17, seed + 211) > -0.25:
                out.append((*p, *q, r.uniform(0.5, 1.2), BUSH))
    return np.array(out)


def packed(rows):
    """Ten bytes for each: three lengths in centimetres, the normal in two, the size in twentieths and the kind."""
    data = bytearray()
    for x, y, z, nx, ny, nz, size, kind in rows:
        data += struct.pack("<hhhbbBB", *(round(v * 100) for v in (x, y, z)), round(nx * 127), round(nz * 127), min(round(size * 20), 255), int(kind) + (8 if ny < 0 else 0))
    return base64.b64encode(bytes(data)).decode()


def order(faces, count):
    """Corners in the order they are drawn pack better."""
    first = np.full(count, -1)
    seen, index = np.unique(faces.ravel(), return_index=True)
    ranked = seen[np.argsort(index)]
    first[ranked] = np.arange(len(ranked))
    return ranked, first[faces]


def main(names):
    known = {}
    if MANIFEST.exists():
        for line in MANIFEST.read_text().splitlines():
            if line.startswith("\t"):
                known[line.split()[0]] = line
    for name in names or ROCKS:
        points, normals, open_, faces, args = carve(name, ROCKS[name].get("step", 0.2 if ROCKS[name]["budget"] > 40000 else 0.15))
        ranked, faces = order(faces, len(points))
        points, normals, open_ = points[ranked], normals[ranked], open_[ranked]
        path = MESHES / f"{name}.glb"
        write(path, points, normals, np.stack([0.02 + 0.96 * open_, np.zeros(len(points))], -1), faces)
        rows = holds(name, points, normals, open_, faces, args)
        low, high = points.min(0), points.max(0)
        vector = lambda v: "Vector3.new(" + ", ".join(f"{q:.5g}" for q in v) + ")"
        known[name] = f'\t{name} = {{ Middle = {vector((low + high) / 2)}, Size = {vector(high - low)}, Holds = "{packed(rows)}" }},'
        print(f"{name}: {len(faces)} triangles, {path.stat().st_size / 1e6:.2f} MB, holds {np.bincount(rows[:, 7].astype(int), minlength=4)}", flush=True)
    MANIFEST.parent.mkdir(parents=True, exist_ok=True)
    MANIFEST.write_text("\n".join([
        "--!strict", "-- Made by source/make.py. Do not edit. The box of each mesh, and where plants hold on to it, ten bytes for each.", "",
        "return {", *(known[name] for name in ROCKS if name in known), "}", "",
    ]))


if __name__ == "__main__":
    main(sys.argv[1:])
