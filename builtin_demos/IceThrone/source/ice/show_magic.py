"""What the queen's magic throws about. One mesh and one look each, because dozens fly at once. blender.sh show_magic.py [name ...] [--preview]

The look `Magic` belongs to IceThroneShow/Stone.luau. It reads the UV: U is how far a point is from the edge of its facet, in
metres, so the shader draws a rim of light as wide as it likes; V is the blue of the facet, 0 deep, 0.8 pale, 1 violet.

`show-shard-a` to `-c` are cut stones 0.45, 0.8 and 1.2 m long, `show-petal` a sliver of 0.17 m; pivot in the middle.
`show-lance` is a star of blades with one long blade upwards, 2.5 m in all; pivot in the middle of the star.
`show-flake-a` to `-c` are snowflakes 1 m across for a cast, every line a bevelled blade; they face -Y, pivot in the middle.
`show-spikes` is a cluster of floor ice 1.3 m tall, `show-crown` a ring of it round her feet; pivot on the floor.
"""
import math
import os
import sys

from mathutils import Matrix, Vector

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import crystal_lib
import icelib
from crystal_lib import Solid, UP, run

crystal_lib.SHOTS = os.path.expanduser("~/.cache/ice-throne-demo/shots/show")
icelib.LOOKS["Magic"] = ((0.10, 0.45, 0.95), 0.1, 0.0, 0.3, 0.0)
DEEP, MIDDLE, PALE, VIOLET = 0.05, 0.4, 0.78, 1.0


def facet(build, points, tone, fine=1):
    """A flat convex face as a fan, so the distance to its edge runs evenly from nought to the most it has. `fine` makes the
    rim so many times thinner."""
    middle = sum(points, Vector()) / len(points)
    far = []
    for i, p in enumerate(points):
        along = (p - points[i - 1])
        if along.length > 1e-6:
            far.append((middle - p).cross(along.normalized()).length)
    for i, p in enumerate(points):
        q = points[i - 1]
        if (p - q).length > 1e-6:
            build.face("Magic", [q, p, middle], [(0, tone), (0, tone), (min(far) * fine, tone)])


def cut(rng, build, length, radius, sides, flat=0.6):
    """A double point with an uneven belt and a second row of facets above and below it."""
    solid = Solid.box((-2 * radius, -2 * radius, -length), (2 * radius, 2 * radius, length))
    angles = [k * math.tau / sides + rng.uniform(-0.16, 0.16) for k in range(sides)]
    belt = length * rng.uniform(0.02, 0.10)
    for sign, tall in ((1, length / 2 - belt), (-1, length / 2 + belt)):
        for k, angle in enumerate(angles):
            # Long facets run to the point, short ones between them cut the corners of the belt.
            half = math.atan2(radius * rng.uniform(0.82, 1.05), tall)
            normal = Vector((math.cos(angle) * math.cos(half), math.sin(angle) * math.cos(half), sign * math.sin(half)))
            solid.clip(normal, normal.dot(Vector((0, 0, sign * length / 2))), f"long{k}")
            between = angle + math.pi / sides
            steep = half * rng.uniform(0.25, 0.5)
            normal = Vector((math.cos(between) * math.cos(steep), math.sin(between) * math.cos(steep), sign * math.sin(steep)))
            corner = Vector((math.cos(between) * radius, math.sin(between) * radius, belt))
            solid.clip(normal, normal.dot(corner) - radius * rng.uniform(0.04, 0.14), f"short{k}")
    for points, tag in solid.moved(Matrix.Diagonal((1, flat, 1, 1))).faces:
        # Neighbours never share a blue.
        k, up = int(tag[-1]), points[0].z + points[1].z > 0
        tone = (PALE if k % 2 else MIDDLE) if tag.startswith("short") else (MIDDLE, DEEP, PALE)[(k + up) % 3]
        facet(build, points, tone + rng.uniform(-0.04, 0.04))


def blade(build, way, low, wide, belt, tip, thick, start=(0, 0, 0), fine=1):
    """A long lozenge from `start` along `way`, from `low` to `tip`, widest at `belt`: pale on its left, deep on its right."""
    way = Vector(way).normalized()
    side, out = Vector((way.z, 0, -way.x)), Vector((0, -1, 0))
    foot, end, middle = (Vector(start) + way * u for u in (low, tip, belt))
    ring = [middle + side * wide, middle + out * thick, middle - side * wide, middle - out * thick]
    for k in range(4):
        a, b = ring[k], ring[(k + 1) % 4]
        for apex in (foot, end):
            points = [a, b, apex]
            if (b - a).cross(apex - a).dot((a + b + apex) / 3 - (foot + end) / 2) < 0:
                points.reverse()
            facet(build, points, PALE if (k in (1, 2)) != (apex is foot) else 0.22, fine)


def lance(build):
    blade(build, UP, 0.1, 0.085, 0.42, 2.1, 0.05)
    for k in range(1, 16):
        angle, large = k * math.tau / 16, k % 2 == 0
        way = (math.sin(angle), 0, math.cos(angle))
        blade(build, way, 0.05, 0.055 if large else 0.032, 0.17 if large else 0.13, 0.43 if large else 0.27, 0.035 if large else 0.02)
    boss = Solid.box((-0.2, -0.2, -0.2), (0.2, 0.2, 0.2))
    for k in range(6):
        angle = k * math.tau / 6
        for front in (1, -1):
            normal = Vector((math.cos(angle) * 0.72, front * 0.69, math.sin(angle) * 0.72)).normalized()
            boss.clip(normal, 0.062, "side")
    for points, _ in boss.faces:
        facet(build, points, VIOLET)


# One arm of six: blades (low, half width, belt, tip), pairs of twigs (where on the arm, length, half width), and blades
# between the arms.
FLAKES = {
    "a": ([(0.04, 0.046, 0.30, 0.5)], [(0.15, 0.14, 0.028), (0.25, 0.19, 0.032), (0.36, 0.10, 0.024)], [(0.03, 0.036, 0.09, 0.17)]),
    "b": ([(0.04, 0.032, 0.18, 0.36), (0.30, 0.062, 0.41, 0.5)], [(0.17, 0.17, 0.034), (0.27, 0.09, 0.024)], [(0.03, 0.05, 0.12, 0.25)]),
    "c": ([(0.04, 0.05, 0.16, 0.5)], [(0.27, 0.13, 0.027)], [(0.04, 0.038, 0.12, 0.36)]),
}


def flake(build, name):
    arms, twigs, between = FLAKES[name]
    fine = 2.2
    for k in range(6):
        angle = k * math.tau / 6
        way = Vector((math.sin(angle), 0, math.cos(angle)))
        for low, wide, belt, tip in arms:
            blade(build, way, low, wide, belt, tip, wide * 0.7, fine=fine)
        for at, long, wide in twigs:
            for side in (-1, 1):
                out = angle + side * math.radians(60)
                blade(build, (math.sin(out), 0, math.cos(out)), 0, wide, long * 0.4, long, wide * 0.7, way * at, fine)
        half = angle + math.pi / 6
        for low, wide, belt, tip in between:
            blade(build, (math.sin(half), 0, math.cos(half)), low, wide, belt, tip, wide * 0.6, fine=fine)
    heart = Solid.box((-0.2, -0.2, -0.2), (0.2, 0.2, 0.2))
    for k in range(6):
        angle = (k + 0.5) * math.tau / 6
        for front in (1, -1):
            heart.clip(Vector((math.sin(angle) * 0.5, front * 0.87, math.cos(angle) * 0.5)).normalized(), 0.045, "side")
    for index, (points, _) in enumerate(heart.faces):
        facet(build, points, PALE if index % 2 else MIDDLE, fine)


def spike(rng, build, foot, way, length, wide, sides=5):
    """One stout spike out of the floor: swells a little to a third of its length and runs to a point off its axis."""
    way = Vector(way).normalized()
    right = way.cross(Vector((0.3, 1, 0.1))).normalized()
    ahead = way.cross(right)
    foot = Vector(foot)
    turn = rng.uniform(0, math.tau)
    low, high = [], []
    for k in range(sides):
        angle = turn + (k + rng.uniform(-0.18, 0.18)) * math.tau / sides
        out = right * math.cos(angle) + ahead * math.sin(angle)
        low.append(foot - way * 0.12 * length + out * wide * 0.78)
        high.append(foot + way * length * rng.uniform(0.26, 0.42) + out * wide * rng.uniform(0.9, 1.1))
    tip = foot + way * length + right * wide * rng.uniform(-0.35, 0.35)
    tones = [(DEEP, PALE, MIDDLE, 0.22, PALE)[k % 5] for k in range(sides)]
    for k in range(sides):
        n = (k + 1) % sides
        facet(build, [low[k], low[n], high[n], high[k]], tones[k])
        facet(build, [high[k], high[n], tip], min(tones[k] + 0.12, 0.8))


def spikes(rng, build):
    spike(rng, build, (0, 0, 0), (0.05, 0.02, 1), 1.3, 0.13)
    for k in range(9):
        angle = k * 2.4 + rng.uniform(-0.3, 0.3)
        far, lean = 0.12 + 0.045 * k, 0.16 + 0.075 * k
        long = 1.12 - 0.095 * k + rng.uniform(-0.1, 0.1)
        spike(rng, build, (math.cos(angle) * far, math.sin(angle) * far, 0), (math.cos(angle) * lean, math.sin(angle) * lean, 1), long, 0.055 + 0.055 * long)


def crown(rng, build):
    """Low before her, so it never hides her gown, and higher towards the back; in twos and threes with gaps."""
    angle = 0.0
    while angle < math.tau - 0.12:
        back = 0.5 + 0.5 * math.sin(angle)
        for k in range(rng.choice((2, 3, 3))):
            at = angle + k * 0.085 + rng.uniform(-0.02, 0.02)
            way = Vector((math.cos(at), math.sin(at), 0))
            long = (0.26 + 0.42 * back) * (1 if k == 1 else rng.uniform(0.5, 0.75))
            spike(rng, build, way * (2.3 + rng.uniform(-0.06, 0.08)), way * rng.uniform(0.3, 0.65) + UP, long, 0.035 + 0.085 * long, 4)
        angle += rng.uniform(0.27, 0.38)


VIEWS = {"views": ("front", "three_quarter"), "budget": 2000}
run({
    "show-shard-a": lambda r, b: cut(r, b, 0.45, 0.085, 5) or VIEWS,
    "show-shard-b": lambda r, b: cut(r, b, 0.8, 0.17, 6) or VIEWS,
    "show-shard-c": lambda r, b: cut(r, b, 1.2, 0.27, 6, 0.65) or VIEWS,
    "show-petal": lambda r, b: blade(b, UP, -0.085, 0.034, -0.01, 0.085, 0.012) or VIEWS,
    "show-lance": lambda r, b: lance(b) or VIEWS,
    **{f"show-flake-{name}": lambda r, b, name=name: flake(b, name) or VIEWS for name in FLAKES},
    "show-spikes": lambda r, b: spikes(r, b) or VIEWS,
    "show-crown": lambda r, b: crown(r, b) or VIEWS,
})
