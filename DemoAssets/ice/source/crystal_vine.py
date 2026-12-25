"""Twisting ice vines with thorns and leaves on a wall. The wall is y = 0, the foot stands at (0, 0, 0).

blender.sh crystal_vine.py [name ...] [--preview]
"""
import math
import os
import sys

from mathutils import Vector

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from crystal_lib import aim, run, shard, standing

OUT = Vector((0, -1, 0))


def spline(points, step):
    """An even walk along a Catmull-Rom curve through the points: (place, tangent, share of the length)."""
    points = [Vector(p) for p in points]
    points = [points[0] * 2 - points[1], *points, points[-1] * 2 - points[-2]]
    fine = []
    for a, b, c, d in zip(points, points[1:], points[2:], points[3:]):
        for i in range(24):
            t = i / 24
            fine.append(0.5 * ((2 * b) + (c - a) * t + (2 * a - 5 * b + 4 * c - d) * t * t + (3 * b - a - 3 * c + d) * t ** 3))
    fine.append(points[-2])
    total = sum((q - p).length for p, q in zip(fine, fine[1:]))
    count = max(4, round(total / step))
    out, walked, goal = [], 0.0, 0.0
    for p, q in zip(fine, fine[1:]):
        size = (q - p).length
        while size > 0 and goal <= walked + size + 1e-6 and len(out) <= count:
            out.append(p.lerp(q, min(1, (goal - walked) / size)))
            goal += total / count
        walked += size
    ways = [(out[min(i + 1, len(out) - 1)] - out[max(i - 1, 0)]).normalized() for i in range(len(out))]
    return [(p, w, i / (len(out) - 1)) for i, (p, w) in enumerate(zip(out, ways))], total


def stem(build, walk, radius, name="Ice", sides=10, twist=2.0, metres=1.0):
    """A fluted stem: its section is a rounded star that turns along the way, so ridges wind round it like a rope."""
    ring_before, frame = None, walk[0][1].orthogonal().normalized()
    run_length, before = 0.0, walk[0][0]
    for place, way, t in walk:
        frame = (frame - way * frame.dot(way)).normalized()
        side = way.cross(frame)
        run_length += (place - before).length
        before = place
        size = radius(t)
        ring = []
        for k in range(sides):
            angle = k * math.tau / sides + run_length * twist
            reach = size * (1.0 if k % 2 == 0 else 0.7)
            p = place + (frame * math.cos(angle) + side * math.sin(angle)) * reach
            p.y = min(p.y, 0.0)
            ring.append((p, (k * 0.25 * metres, run_length)))
        if ring_before:
            for k in range(sides):
                n = (k + 1) % sides
                quad = [ring_before[k], ring_before[n], ring[n], ring[k]]
                if all(p.y > -1e-6 for p, _ in quad):
                    continue
                uvs = [uv for _, uv in quad]
                if n == 0:
                    uvs[1], uvs[2] = (sides * 0.25, uvs[1][1]), (sides * 0.25, uvs[2][1])
                build.face(name, [p for p, _ in quad], uvs, smooth=True)
        ring_before = ring


def thorn(rng, build, place, way, out, size, name="Frost"):
    """A hooked thorn with four faces that bends towards the tip of the vine."""
    side = way.cross(out).normalized()
    rings = []
    for t in (0.0, 0.4, 0.75):
        middle = place + out * size * t + way * size * 0.55 * t * t
        wide = size * 0.17 * (1 - t) ** 0.8
        rings.append([middle + way * wide * 1.6, middle + side * wide, middle - way * wide * 1.6, middle - side * wide])
    tip = place + out * size + way * size * 0.62
    faces = [[a[k], a[(k + 1) % 4], b[(k + 1) % 4], b[k]] for a, b in zip(rings, rings[1:]) for k in range(4)]
    faces += [[rings[-1][k], rings[-1][(k + 1) % 4], tip] for k in range(4)]
    _closed(build, name, faces, place + out * size * 0.3 + way * size * 0.05)


def _closed(build, name, faces, inside):
    """Adds flat faces turned away from a point inside."""
    for points in faces:
        normal = (points[1] - points[0]).cross(points[2] - points[0])
        middle = sum(points, Vector()) / len(points)
        if normal.dot(middle - inside) < 0:
            points = points[::-1]
        build.face(name, points, [(p.x, p.z) for p in points])


# Half the outline of a leaf: share of its length, half width. The teeth point at the tip, like holly cut in ice.
LEAF = [(0.0, 0.03), (0.10, 0.10), (0.24, 0.30), (0.30, 0.20), (0.48, 0.36), (0.54, 0.22), (0.72, 0.22), (0.77, 0.12), (1.0, 0.0)]


def leaf(rng, build, place, way, out, size, name="Frost"):
    """A folded leaf: a raised middle rib, toothed edges, a tip that curls off the wall."""
    way = way.normalized()
    out = (out - way * out.dot(way)).normalized()
    side = way.cross(out)
    curl, fold = rng.uniform(0.05, 0.35), rng.uniform(0.25, 0.5)

    def at(t, across, deep):
        return place + way * size * t * (1 - 0.1 * curl * t) + side * size * across + out * size * (curl * t * t - fold * abs(across) * 0.5 + 0.05 + deep)

    front = [(at(t, 0, 0.035 * (1 - t)), at(t, w, 0), at(t, -w, 0), at(t, 0, -0.05 * (1 - t))) for t, w in LEAF]
    for a, b in zip(front, front[1:]):
        for points, toward in (([a[0], a[1], b[1], b[0]], 1), ([a[0], a[2], b[2], b[0]], 1), ([a[3], a[1], b[1], b[3]], -1), ([a[3], a[2], b[2], b[3]], -1)):
            points = [p for i, p in enumerate(points) if (p - points[i - 1]).length > 1e-6]
            if len(points) < 3:
                continue
            normal = (points[1] - points[0]).cross(points[2] - points[0])
            if normal.dot(out) * toward < 0:
                points = points[::-1]
            for corners in ([points[0], points[1], points[2]], [points[0], points[2], points[3]] if len(points) == 4 else None):
                if corners:
                    build.face(name, corners, [((p - place).dot(side), (p - place).dot(way)) for p in corners])


def branch(rng, build, start, way, turn, length, radius, depth):
    """A limb that sweeps out and curls into a hook, with leaves, thorns, limbs of its own and a glowing bud at the tip."""
    points, angle, at = [start], math.atan2(way.x, way.z), Vector(start)
    steps = 9
    for k in range(steps):
        t = (k + 1) / steps
        # First a slight counter bend, then an ever tighter curl.
        angle += turn * (-0.16 if t < 0.35 else 0.1 + 0.85 * (t - 0.35) ** 1.3)
        at = at + Vector((math.sin(angle), 0, math.cos(angle))) * length / steps * (1.2 - 0.6 * t)
        # A limb that curls down stops above the floor.
        at.z = max(at.z, 0.6)
        points.append(Vector((at.x, -radius * 0.9 - 0.09 * length * math.sin(t * math.pi) - 0.03, at.z)))
    walk, total = spline(points, max(0.07, radius * 1.1))
    thick = lambda t: radius * (1 - 0.8 * t) + 0.005
    stem(build, walk, thick, "Ice", 6, 0.35 / max(radius, 0.03))
    dress(rng, build, walk, thick, total, 0.3, leaves=True, size=min(0.52, 0.2 + length * 0.11))
    tip, along, _ = walk[-1]
    bud = shard(rng, 0.10 + radius * 1.4, 0.026 + radius * 0.35, 0.4, 6, 1.0).moved(aim(along, 0, tip))
    build.solid(bud, "Rune", None, along)
    if depth:
        for share, hand in ((0.28, -1), (0.5, 1)):
            place, along, _ = walk[int(share * (len(walk) - 1))]
            side = along.cross(OUT).normalized() * hand * (1 if turn > 0 else -1)
            branch(rng, build, place, along + side * 0.8, hand * turn * rng.uniform(0.9, 1.2), length * rng.uniform(0.42, 0.58), radius * (1 - 0.8 * share) * 0.75, depth - 1)


def dress(rng, build, walk, radius, total, spacing, leaves, size):
    """Thorns and leaves along a stem, on both sides in turn, never into the wall."""
    count = int(total / spacing)
    for k in range(count):
        t = (k + rng.uniform(0.3, 0.8)) / count
        place, way, _ = walk[min(len(walk) - 1, int(t * len(walk)))]
        hand = 1 if k % 2 else -1
        side = way.cross(OUT).normalized() * hand
        out = (side + OUT * rng.uniform(0.15, 1.1)).normalized()
        if leaves and k % 3 != 0:
            direction = (way * rng.uniform(0.5, 1.0) + side * rng.uniform(0.6, 1.1) + OUT * 0.15).normalized()
            leaf(rng, build, place + out * radius(t) * 0.5, direction, OUT, size * rng.uniform(0.75, 1.2) * (1 - 0.35 * t), "Frost" if k % 2 else "Ice")
        else:
            thorn(rng, build, place + out * radius(t) * 0.6, way, out, (0.09 + radius(t) * 1.35) * rng.uniform(0.8, 1.2))


def vine(rng, build, course, radius, strands, shoots):
    """Strands wound round one course up the wall, with shoots that curl off to both sides and a crystal foot."""
    spine, total = spline(course, 0.12)
    walks = []
    for s in range(strands):
        phase, turns = s * math.tau / strands, total / 2.6
        points = []
        for place, way, t in spine[::4]:
            side = way.cross(OUT).normalized()
            angle = phase + t * turns * math.tau * 0.5
            apart = radius * (1.75 - 0.6 * t) * (1.0 if strands > 1 else 0)
            points.append(place + side * math.cos(angle) * apart + OUT * (radius * 0.75 + (0.5 + 0.5 * math.sin(angle)) * apart * 0.9))
        points.append(spine[-1][0] + Vector((0.18 * (s - (strands - 1) / 2), -0.05, 0.05 * s)))
        size = radius * (1.0 if s == 0 else 0.72 if s == 1 else 0.5)
        walk, _ = spline(points, 0.14)
        thick = lambda t, size=size: size * (1 - 0.68 * t) * (1 + 0.8 * math.exp(-t * total / 0.45)) + 0.006
        stem(build, walk, thick, ("Ice", "Ice", "IceDark")[s % 3], 8, 1.6 / max(radius * 4, 0.4))
        dress(rng, build, walk, thick, total, 0.42 if s else 0.55, leaves=False, size=0.2)
        walks.append((walk, thick))
    for k in range(shoots):
        t = 0.1 + 0.84 * (k + rng.uniform(0.2, 0.7)) / shoots
        walk, thick = walks[k % len(walks)]
        place, way, _ = walk[int(t * (len(walk) - 1))]
        hand = 1 if k % 2 else -1
        way = (way + way.cross(OUT).normalized() * hand * 0.9).normalized()
        branch(rng, build, place, way, hand * rng.uniform(0.85, 1.15), (1.5 + 0.17 * total) * (1.15 - 0.5 * t) * rng.uniform(0.8, 1.2), thick(t) * 0.72, 1)
    # A thin glowing vein lies in the groove between the strands.
    vein = [p + OUT * (radius * (0.9 - 0.5 * t)) for p, _, t in spine[::5]]
    walk, _ = spline(vein, 0.14)
    stem(build, walk, lambda t: 0.012 * (1 - 0.6 * t) + 0.003, "Rune", 5, 0)
    floor = (Vector((0, 0, -1)), 0.0)
    for k in range(16):
        x = (k - 7.5) / 7.5 * radius * 3.4 + rng.uniform(-0.05, 0.05)
        near = 1 - abs(x) / (radius * 4)
        standing(rng, build, (x, -radius * rng.uniform(0.3, 1.6), 0), (x * 0.9, -rng.uniform(0.1, 0.5) * radius * 2, 1), radius * (1.2 + 3.0 * near) * rng.uniform(0.6, 1.1),
                 radius * (0.2 + 0.24 * near), "IceClear" if k % 5 == 2 else "Ice", "Frost", floor, 0.08, chips=1)


VIEWS = {"stage": "wall", "views": ("front", (0.7, -1, 0.1))}
run({
    "vine-a": lambda r, b: vine(r, b, [(0, 0, 0), (0.35, 0, 1.2), (-0.25, 0, 2.6), (0.4, 0, 4.0), (0.1, 0, 5.2), (0.55, 0, 6.0)], 0.13, 2, 7) or {"budget": 24000, **VIEWS},
    "vine-b": lambda r, b: vine(r, b, [(0, 0, 0), (-0.6, 0, 1.6), (0.3, 0, 3.6), (0.9, 0, 5.4), (-0.1, 0, 7.3), (-0.5, 0, 8.8), (0.4, 0, 10.0)], 0.19, 3, 9) or {"budget": 34000, **VIEWS},
    "vine-c": lambda r, b: vine(r, b, [(0, 0, 0), (0.7, 0, 2.0), (-0.5, 0, 4.6), (0.4, 0, 7.0), (1.6, 0, 9.2), (1.2, 0, 11.6), (2.6, 0, 13.0), (3.8, 0, 13.6)], 0.25, 3, 11) or {"budget": 44000, **VIEWS},
})
