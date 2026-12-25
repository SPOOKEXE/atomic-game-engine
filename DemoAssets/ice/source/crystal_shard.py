"""Floating shards of magic ice, pivot in the middle. blender.sh crystal_shard.py [name ...] [--preview]"""
import os
import sys

from mathutils import Vector

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from crystal_lib import aim, run, shard


def single(rng, build, length, radius, at=(0, 0, 0), along=(0, 0, 1), clear=0.45, ends=0.3, heart=True, flat=0.62, plates=3):
    """A cut shard: clear and pale facets in turn, a thin glowing line on each edge, cracks and a sliver of light inside."""
    place = aim(along, 0, at)
    solid = shard(rng, length, radius, ends, 6, flat).chamfer(max(radius * 0.055, 0.006)).moved(place)
    build.solid(solid, lambda normal, tag: "IceClear" if rng.random() < clear else "GemPale" if rng.random() < 0.55 else "Ice", "Rune", along)
    along = Vector(along).normalized()
    if heart:
        core = shard(rng, length * 0.5, radius * 0.13, 0.12, 4, 0.6).moved(place)
        build.solid(core, "Rune", None, along)
    for k in range(plates):
        tilt = (along * 0.5 + Vector([rng.uniform(-1.1, 1.1) for _ in range(3)])).normalized()
        point = Vector(at) + along * length * (-0.3 + 0.6 * (k + rng.random()) / plates)
        build.plate(solid, tilt, tilt.dot(point), "GemPale" if k % 2 else "Ice", 0.8)


def twin(rng, build, length, radius):
    """Two shards grown into each other with a splinter at the waist."""
    single(rng, build, length, radius)
    single(rng, build, length * 0.6, radius * 0.62, (radius * 0.72, 0.02, -length * 0.1), (0.24, 0.05, 1), 0.2, heart=False, plates=0)
    single(rng, build, length * 0.32, radius * 0.4, (-radius * 0.7, -0.03, -length * 0.16), (-0.5, -0.1, 1), 0.2, heart=False, plates=0)


VIEWS = {"views": ("front", "three_quarter"), "budget": 1200}
run({
    "shard-a": lambda r, b: single(r, b, 0.3, 0.075) or VIEWS,
    "shard-b": lambda r, b: single(r, b, 0.45, 0.125, ends=0.42) or VIEWS,
    "shard-c": lambda r, b: single(r, b, 0.6, 0.12, ends=0.24) or VIEWS,
    "shard-d": lambda r, b: twin(r, b, 0.78, 0.17) or VIEWS,
    "shard-e": lambda r, b: single(r, b, 0.95, 0.24, ends=0.4, flat=0.5) or VIEWS,
    "shard-f": lambda r, b: twin(r, b, 1.2, 0.23) or VIEWS,
})
