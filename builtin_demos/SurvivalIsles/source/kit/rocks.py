"""Six boulders and three outcrops. Each is one closed skin, cut by planes as frost and ice cut stone, then worn."""
import math

import numpy as np

from kitlib import KEPT, TAU, lattice, octaves, piece, unit, vec


def sphere(cells):
    """A cube of so many cells a side blown up to a ball: even faces, no poles. Answers points and faces."""
    known, points, faces = {}, [], []

    def corner(p):
        key = tuple(np.round(p * 1000).astype(int))
        if key not in known:
            known[key] = len(points)
            # Bent so that the cells near the corners are not smaller than the rest.
            q = np.tan(p * math.pi / 4)
            points.append(q / np.linalg.norm(q))
        return known[key]

    for axis in range(3):
        for side in (-1, 1):
            u, v = [(1, 2), (2, 0), (0, 1)][axis]
            for i in range(cells):
                for j in range(cells):
                    ring = []
                    for a, c in ((i, j), (i + 1, j), (i + 1, j + 1), (i, j + 1)):
                        p = np.zeros(3)
                        p[axis], p[u], p[v] = side, 2 * a / cells - 1, 2 * c / cells - 1
                        ring.append(corner(p))
                    faces.append(ring if side > 0 else ring[::-1])
    return np.array(points), faces


def rock(b, size, cells, cuts, bury, rough=0.05, beds=0.0, tilt=0.0, worn=0.03):
    """`cuts` planes shear a ball, `beds` steps it in layers, and noise of three sizes breaks what is left."""
    points, faces = sphere(cells)
    size = vec(*size)
    seed = b.r.randrange(1 << 20)
    r = np.ones(len(points)) * 1.15
    sharpest = 1 / max(worn, 1e-3)
    reach = np.zeros(len(points))
    planes = []
    for k in range(cuts):
        # Spread over the ball by the golden angle, then nudged.
        y = 1 - 2 * (k + 0.5) / cuts
        a = k * 2.39996 + b.r.uniform(-0.5, 0.5)
        n = unit(vec(math.cos(a) * math.sqrt(1 - y * y), y, math.sin(a) * math.sqrt(1 - y * y)) + vec(*(b.r.uniform(-0.25, 0.25) for _ in range(3))))
        planes.append((n, b.r.uniform(0.70, 1.0)))
    # A soft minimum over the planes rounds the edges between them.
    for n, d in planes:
        along = points @ n
        reach += np.where(along > 0.05, np.exp(-sharpest * 0.35 * (d / np.maximum(along, 0.05))), 0)
    reach += np.exp(-sharpest * 0.35 * 1.12)
    r = -np.log(reach) / (sharpest * 0.35)
    p = points * r[:, None]
    p = p * (1 + 0.10 * octaves(p * 1.3 + 3, seed, 2)[:, None])
    p = p * size / 2
    if beds:
        c, s = math.cos(tilt), math.sin(tilt)
        level = p[:, 1] * c + p[:, 0] * s + 0.12 * octaves(p * 0.7, seed + 5, 2)
        layer = level / beds
        step = np.floor(layer) + np.clip((layer - np.floor(layer)) * 3.0, 0, 1)
        depth = lattice(np.stack([np.floor(layer) * 7.1, np.zeros(len(p)), np.zeros(len(p))], 1), seed + 9)
        p = p + (vec(s, c, 0)[None, :] * (step - layer)[:, None] * beds * 0.8)
        flat = np.sqrt(p[:, 0] ** 2 + p[:, 2] ** 2)[:, None] + 1e-6
        p = p + p * vec(1, 0, 1) / flat * (depth * beds * 0.55)[:, None]
    least = min(size)
    n = points / size
    n = n / np.linalg.norm(n, axis=1)[:, None]
    p = p + n * (octaves(p * (2.6 / least) + 9, seed + 20, 4, 0.55) * least * rough)[:, None]
    # Cracks: narrow valleys of a noise.
    crack = np.abs(octaves(p * (1.7 / least) + 31, seed + 40, 3))
    p = p - n * (np.clip(1 - crack / 0.09, 0, 1) * least * 0.035)[:, None]
    low = -size[1] * bury
    p[:, 1] = p[:, 1] - low
    p[:, 1] = np.where(p[:, 1] < -0.35 * size[1] * bury - 0.2, -0.35 * size[1] * bury - 0.2, p[:, 1])
    ids = [b.point(q) for q in p]
    # Each face takes its picture from the side it looks to. Quads that look the same way share corners.
    for ring in faces:
        q = p[ring]
        normal = np.cross(q[2] - q[0], q[3] - q[1])
        axis = int(np.argmax(np.abs(normal)))
        if normal[1] < 0 and axis == 1 and q[:, 1].max() < -0.1:
            continue
        sign = 1 if normal[axis] > 0 else -1
        if axis == 0:
            uv = [(-c[2] * sign, c[1]) for c in q]
        elif axis == 1:
            uv = [(c[0], -c[2] * sign) for c in q]
        else:
            uv = [(c[0] * sign, c[1]) for c in q]
        keep(b, "Rock", [ids[k] for k in ring], [(u + axis * 1.3 + 40, v + axis * 0.7 + 40) for u, v in uv])


def keep(b, look, ids, uvs):
    """A face whose picture runs on into the next: no shift of its own, unlike `Build.face`."""
    from kitlib import TILE

    metres = TILE[look]
    b.faces.append(list(ids))
    b.uvs.append([((u - 40) / metres + 4, (v - 40) / metres + 4) for u, v in uvs])
    b.looks.append(look)
    b.sharp.append(math.cos(math.radians(60)))


piece("rock/boulder_1", size=(1.1, 0.8, 0.9), cells=11, cuts=16, bury=0.28)(rock)
piece("rock/boulder_2", size=(1.7, 1.1, 1.3), cells=13, cuts=18, bury=0.28)(rock)
piece("rock/boulder_3", size=(2.4, 1.9, 2.0), cells=16, cuts=20, bury=0.3)(rock)
piece("rock/boulder_4", size=(3.4, 2.2, 2.6), cells=18, cuts=22, bury=0.28, beds=0.5, tilt=0.2)(rock)
piece("rock/boulder_5", size=(1.6, 2.3, 1.4), cells=15, cuts=15, bury=0.25)(rock)
piece("rock/boulder_6", size=(4.6, 3.2, 3.6), cells=22, cuts=26, bury=0.3)(rock)
piece("rock/outcrop_1", size=(8.0, 4.0, 5.0), cells=32, cuts=30, bury=0.22, beds=0.75, tilt=0.18, rough=0.035)(rock)
piece("rock/outcrop_2", size=(12.0, 5.5, 6.5), cells=38, cuts=36, bury=0.24, beds=1.0, tilt=-0.24, rough=0.035)(rock)
piece("rock/outcrop_3", size=(7.0, 8.5, 6.0), cells=36, cuts=32, bury=0.18, beds=1.1, tilt=0.1, rough=0.035)(rock)
