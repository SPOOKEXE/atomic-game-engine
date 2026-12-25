"""Rough ice boulders that grow out of a wall. The wall is the plane y = 0, the base is z = 0, the middle x = 0.

blender.sh crystal_boulder.py [name ...] [--preview]
"""
import math
import os
import sys

from mathutils import Matrix, Vector

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from crystal_lib import hewn, rock, run, standing

WALL = (Vector((0, 1, 0)), 0.0)
FLOOR = (Vector((0, 0, -1)), 0.0)


def surface(places, start, way, deep):
    """The last point along the ray that lies at least `deep` inside one of the lumps, so no foot of a crystal shows."""
    last, step = start, 0.04
    for k in range(120):
        p = start + way * step * k
        if any(all(normal.dot(p) < distance - deep for normal, distance in planes) for _, planes in places):
            last = p
    return last


def boulder(rng, build, wide, tall, deep, lumps, spines):
    """Hewn blocks piled on a wall, large and low ones first, with frost on their tops and crystals in the cracks."""
    places = []
    for k in range(lumps):
        t = k / max(lumps - 1, 1)
        size = (1 - 0.62 * t) * rng.uniform(0.85, 1.1)
        x = 0 if k == 0 else (wide * 0.5 - size * wide * 0.2) * math.sin(k * 2.4) * rng.uniform(0.6, 1.0)
        z = tall * (0.3 if k == 0 else rng.uniform(0.12, 0.3) + 0.55 * t * (1 - abs(x) / wide))
        y = -deep * (0.32 if k == 0 else rng.uniform(0.15, 0.62) * (1 - 0.35 * z / tall))
        radii = (wide * 0.34 * size, deep * 0.5 * size, tall * 0.36 * size)
        lump = rock(rng, radii, 34 if k < 4 else 22, 0.13).chamfer(0.022 * size)
        turn = Matrix.Rotation(rng.uniform(-0.5, 0.5), 4, "Y") @ Matrix.Rotation(rng.uniform(-0.4, 0.4), 4, "Z") @ Matrix.Rotation(rng.uniform(-0.3, 0.3), 4, "X")
        lump = lump.moved(Matrix.Translation((x, y, z)) @ turn)
        lump.clip(*WALL, "cut")
        lump.clip(*FLOOR, "cut")
        build.solid(lump, hewn(rng, 0.22, 0.86))
        places.append((Vector((x, y, z)), lump.planes()))
    for k in range(spines):
        middle, _ = places[k % len(places)]
        out = Vector((rng.uniform(-0.9, 0.9), -rng.uniform(0.45, 0.9), rng.uniform(0.35, 1.1))).normalized()
        big = k % 3 == 0
        size = tall * (rng.uniform(0.36, 0.52) if big else rng.uniform(0.12, 0.22))
        root = surface(places, middle, out, size * 0.13)
        for n in range(9 if big else 4):
            # One leads, the rest crowd round its foot and point a little away from it.
            spread = 0 if n == 0 else 0.35
            way = (out + Vector([rng.uniform(-spread, spread) for _ in range(3)])).normalized()
            at = root + (way - out) * size * 0.55
            part = size * (1 if n == 0 else rng.uniform(0.25, 0.68))
            glow = big and n == 3
            standing(rng, build, at, way, part, part * (0.09 if glow else 0.19 if n < 2 else 0.15), "Rune" if glow else "IceClear" if n % 5 == 2 else "Ice",
                     None if glow or part < 0.2 else "Frost", WALL, 0.07 if part > 0.2 else 0, sharp=0.38, chips=2 if n < 3 else 0)


run({
    "boulder-a": lambda r, b: boulder(r, b, 1.7, 1.65, 1.0, 8, 9) or {"stage": "wall", "budget": 9000},
    "boulder-b": lambda r, b: boulder(r, b, 2.4, 2.55, 1.4, 11, 12) or {"stage": "wall", "budget": 12000},
    "boulder-c": lambda r, b: boulder(r, b, 3.0, 3.35, 1.8, 14, 15) or {"stage": "wall", "budget": 16000},
})
