"""Six boulders and three outcrops. A boulder is a ball cut by planes, as frost and ice cut stone: the cuts are true planes, their
edges are broken, and a fine net over them takes the roughness. An outcrop is a stack of such stones, flat ones, bed on bed."""
import itertools
import math

import numpy as np

from kitlib import TAU, TILE, move, octaves, piece, turn, unit, vec


def solid(normals, deep):
    """The body that all planes leave over: its corners, and for each plane the ring of corners round its face."""
    corners, on = [], []
    for triple in itertools.combinations(range(len(normals)), 3):
        plane = normals[list(triple)]
        if abs(np.linalg.det(plane)) < 1e-3:
            continue
        p = np.linalg.solve(plane, deep[list(triple)])
        if (normals @ p > deep + 1e-6).any():
            continue
        for k, q in enumerate(corners):
            if np.linalg.norm(p - q) < 1e-4:
                on[k] |= set(triple)
                break
        else:
            corners.append(p)
            on.append(set(triple))
    rings = []
    for n, normal in enumerate(normals):
        ring = [k for k, planes in enumerate(on) if n in planes]
        if len(ring) < 3:
            rings.append([])
            continue
        middle = sum(corners[k] for k in ring) / len(ring)
        side = unit(corners[ring[0]] - middle)
        up = np.cross(normal, side)
        rings.append(sorted(ring, key=lambda k: math.atan2((corners[k] - middle).dot(up), (corners[k] - middle).dot(side))))
    return corners, rings


def worn(corners, rings, wide):
    """The same body with every edge and corner broken off, `wide` metres in from the edge. Answers points and triangles."""
    points, faces, inner = [], [], {}
    for n, ring in enumerate(rings):
        if not ring:
            continue
        middle = sum(corners[k] for k in ring) / len(ring)
        for k in ring:
            away = middle - corners[k]
            inner[n, k] = len(points)
            points.append(corners[k] + away * min(0.45, wide / max(np.linalg.norm(away), 1e-9)))
        ids = [inner[n, k] for k in ring]
        faces.append(ids)
    edges = {}
    for n, ring in enumerate(rings):
        for a, b in zip(ring, ring[1:] + ring[:1]):
            edges[a, b] = n
    for (a, b), n in edges.items():
        other = edges.get((b, a))
        if other is not None and n < other:
            faces.append([inner[n, b], inner[n, a], inner[other, a], inner[other, b]])
    for k in range(len(corners)):
        # Round the corner from face to face, against the way the faces turn.
        after = {n: edges.get((ring[(ring.index(k) + 1) % len(ring)], k)) for n, ring in enumerate(rings) if k in ring}
        first = next(iter(after), None)
        loop, n = [], first
        while n is not None and n not in loop:
            loop.append(n)
            n = after.get(n)
        if len(loop) >= 3:
            faces.append([inner[n, k] for n in loop[::-1]])
    triangles = []
    for face in faces:
        p = [points[k] for k in face]
        out = sum(np.cross(p[k] - p[0], p[k + 1] - p[0]) for k in range(1, len(p) - 1))
        if out.dot(sum(p) / len(p)) < 0:
            face = face[::-1]
        triangles += [(face[0], face[k], face[k + 1]) for k in range(1, len(face) - 1)]
    return points, triangles


def net(points, triangles, most):
    """Splits edges longer than `most` in the middle until none is left. Neighbours share the new corner, so no gap opens."""
    points = list(points)
    while True:
        middles = {}

        def middle(a, b):
            key = (min(a, b), max(a, b))
            if key not in middles and np.linalg.norm(points[a] - points[b]) > most:
                middles[key] = len(points)
                points.append((points[a] + points[b]) / 2)
            return middles.get(key)

        out = []
        for a, b, c in triangles:
            # Turned until its longest side comes first.
            sides = [np.linalg.norm(points[b] - points[a]), np.linalg.norm(points[c] - points[b]), np.linalg.norm(points[a] - points[c])]
            for _ in range(int(np.argmax(sides))):
                a, b, c = b, c, a
            ab, bc, ca = middle(a, b), middle(b, c), middle(c, a)
            if ab is None:
                out.append((a, b, c))
                continue
            out += [(a, ab, c)] if ca is None else [(a, ab, ca), (ab, c, ca)]
            out += [(ab, b, c)] if bc is None else [(ab, b, bc), (ab, bc, c)]
        triangles = out
        if not middles:
            return np.array(points), triangles


def stone(b, size, cuts, cell, rough=0.02, flat=0.0, floor=None, edge=0.035, sides=()):
    """One stone round the origin. `flat` is how deep the planes above and below cut, for a bed of rock, whose `sides` are the
    way each looks, its lean and its depth. What lies wholly under `floor` is left out."""
    size = vec(*size)
    seed = b.r.randrange(1 << 20)
    normals, deep = [], []
    if flat:
        for way in (1, -1):
            normals.append(unit(vec(b.r.uniform(-0.08, 0.08), way, b.r.uniform(-0.08, 0.08))))
            deep.append(flat)
        for a, lean, d in sides:
            normals.append(unit(vec(math.cos(a + b.r.uniform(-0.09, 0.09)), lean + b.r.uniform(-0.10, 0.10), math.sin(a + b.r.uniform(-0.09, 0.09)))))
            deep.append(d * b.r.uniform(0.90, 1.05))
    else:
        for k in range(cuts):
            # Spread over the ball by the golden angle, then nudged. Few planes cut deep and many take a corner.
            y = 1 - 2 * (k + 0.5) / cuts
            a = k * 2.39996 + b.r.uniform(-0.6, 0.6)
            ring = math.sqrt(1 - y * y)
            normals.append(unit(vec(math.cos(a) * ring, y, math.sin(a) * ring) + vec(*(b.r.uniform(-0.3, 0.3) for _ in range(3)))))
            deep.append(b.r.uniform(0.58, 0.80) if k % 3 == 0 else b.r.uniform(0.80, 0.98))
    # Into metres: a plane under a stretch.
    normals = np.array(normals) / (size / 2)
    long = np.linalg.norm(normals, axis=1)
    normals, deep = normals / long[:, None], np.array(deep) / long
    least = min(size)
    points, triangles = net(*worn(*solid(normals, deep), least * edge), cell)
    # Rough along the normal of the place, so that a face stays a face.
    out = np.zeros_like(points)
    for tri in triangles:
        p, q, r = points[list(tri)]
        n = np.cross(q - p, r - p)
        for k in tri:
            out[k] += n
    out /= np.maximum(np.linalg.norm(out, axis=1), 1e-12)[:, None]
    points = points + out * least * (0.030 * octaves(points * 0.9 / least + 3, seed, 2) + rough * octaves(points * 3.1 / least + 9, seed + 20, 3, 0.6))[:, None]
    frame = b.frames[-1]
    world = points @ frame[:3, :3].T + frame[:3, 3]
    ids = [b.point(p) for p in points]
    for tri in triangles:
        q = world[list(tri)]
        if floor is not None and q[:, 1].max() < floor:
            continue
        # Each face takes its picture from the side it looks to.
        normal = np.cross(q[1] - q[0], q[2] - q[0])
        axis = int(np.argmax(np.abs(normal)))
        sign = 1 if normal[axis] > 0 else -1
        uv = [((-c[2] * sign, c[1]), (c[0], -c[2] * sign), (c[0] * sign, c[1]))[axis] for c in q]
        b.faces.append([ids[k] for k in tri])
        b.uvs.append([((u + axis * 1.3) / TILE["Rock"] + 4, (v + axis * 0.7) / TILE["Rock"] + 4) for u, v in uv])
        b.looks.append("Rock")
        b.sharp.append(math.cos(math.radians(36)))


def boulder(b, size, cuts, cell):
    with b.at(move(0, size[1] * 0.26, 0)):
        stone(b, size, cuts, cell, floor=-0.35)


def outcrop(b, size, beds, tilt, cell, crown=0.6):
    """`beds` stones in a stack that leans by `tilt` degrees, broken along the same joints, with loose blocks at its foot."""
    wide, high, deep = size
    first, count = b.r.uniform(0, TAU), 9
    sides = [(first + TAU * k / count + b.r.uniform(-0.25, 0.25), b.r.uniform(-0.08, 0.20), b.r.uniform(0.76, 1.0)) for k in range(count)]
    thicks = [b.r.uniform(0.5, 1.0) if k % 2 else b.r.uniform(1.0, 1.7) for k in range(beds)]
    thicks = [thick * high * 1.15 / sum(thicks) for thick in thicks]
    y = -0.13 * high
    with b.at(turn("Z", tilt)):
        for k, thick in enumerate(thicks):
            t = k / max(1, beds - 1)
            share = (1 - (1 - crown) * t**1.6) * b.r.uniform(0.91, 1.05)
            with b.at(move(b.r.uniform(-0.03, 0.03) * wide - 0.08 * wide * t, y + thick / 2, b.r.uniform(-0.03, 0.03) * deep - 0.05 * deep * t), turn("Y", b.r.uniform(-5, 5))):
                stone(b, (wide * share, thick * 1.3, deep * share), 0, cell, rough=0.03, flat=0.86, floor=-0.5, edge=0.08, sides=sides)
            y += thick * 0.97
    for k in range(3):
        a = b.r.uniform(0, TAU)
        r = b.r.uniform(0.09, 0.16) * wide
        with b.at(move(math.cos(a) * wide * 0.52, r * 0.25, math.sin(a) * deep * 0.55), turn("Y", b.r.uniform(0, 360))):
            stone(b, (r * 1.5, r, r * 1.2), 12, cell * 0.8, floor=-0.35)


piece("rock/boulder_1", size=(1.1, 0.85, 0.95), cuts=15, cell=0.17)(boulder)
piece("rock/boulder_2", size=(1.7, 1.2, 1.35), cuts=16, cell=0.22)(boulder)
piece("rock/boulder_3", size=(2.4, 2.0, 2.1), cuts=17, cell=0.30)(boulder)
piece("rock/boulder_4", size=(3.5, 2.2, 2.7), cuts=18, cell=0.38)(boulder)
piece("rock/boulder_5", size=(1.7, 2.6, 1.5), cuts=14, cell=0.28)(boulder)
piece("rock/boulder_6", size=(4.7, 3.6, 3.7), cuts=20, cell=0.46)(boulder)
piece("rock/outcrop_1", size=(8.0, 4.0, 5.0), beds=5, tilt=11, cell=0.55)(outcrop)
piece("rock/outcrop_2", size=(12.0, 5.5, 6.5), beds=6, tilt=-14, cell=0.72)(outcrop)
piece("rock/outcrop_3", size=(7.0, 8.5, 6.0), beds=8, tilt=7, cell=0.66, crown=0.5)(outcrop)
