"""Floor clusters of ice crystals and the bursts of frost on the ground. blender.sh crystal_cluster.py [name ...] [--preview]"""
import math
import os
import sys

from mathutils import Vector

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from crystal_lib import hewn, rock, run, standing
from mathutils import Matrix

FLOOR = (Vector((0, 0, -1)), 0.0)


def lean(angle, tilt):
    return Vector((math.cos(angle) * math.sin(tilt), math.sin(angle) * math.sin(tilt), math.cos(tilt)))


def bed(rng, build, foot, height, thick):
    """The common base: a broad low lump of ice with broken blocks round its edge, so nothing grows out of the bare floor."""
    base = rock(rng, (foot * 0.98, foot * 0.92, height), 22, 0.06).chamfer(thick * 0.1)
    base.clip(*FLOOR, "cut")
    build.solid(base, hewn(rng, 0.6, 0.97))
    for k in range(11):
        angle = k * math.tau / 11 + rng.uniform(-0.2, 0.2)
        wide = foot * rng.uniform(0.18, 0.32)
        lump = rock(rng, (wide, wide * rng.uniform(0.6, 0.9), height * rng.uniform(0.7, 1.15)), 13).chamfer(thick * 0.08)
        lump = lump.moved(Matrix.Translation((math.cos(angle) * foot * 0.82, math.sin(angle) * foot * 0.82, 0)) @ Matrix.Rotation(angle, 4, "Z"))
        lump.clip(*FLOOR, "cut")
        build.solid(lump, hewn(rng, 0.45, 0.9))


def cluster(rng, build, height, hearts, seconds, crowd):
    """One or two tall crystals, a few that lean away from them, and a crowd that falls off in height towards the edge."""
    foot = height * 0.36
    thick = height * 0.098
    bed(rng, build, foot, height * 0.06, thick)
    standing(rng, build, (0, 0, 0), lean(rng.uniform(0, math.tau), 0.06), height, thick, "Ice", "Frost", FLOOR, 0.075,
             chips=2, sharp=0.34, twin=1.0)
    start = rng.uniform(0, math.tau)
    for k in range(seconds):
        angle = start + (k + rng.uniform(-0.2, 0.2)) * math.tau / seconds
        out = foot * rng.uniform(0.24, 0.36)
        clear = k % 3 == 1
        standing(rng, build, (math.cos(angle) * out, math.sin(angle) * out, 0), lean(angle, rng.uniform(0.12, 0.36)),
                 height * (0.8 if k == 0 else rng.uniform(0.42, 0.66)), thick * (0.86 if k == 0 else rng.uniform(0.6, 0.8)),
                 "IceClear" if clear else "Ice", "Frost", FLOOR, 0.075, plates=3 if clear else 0, chips=3, sharp=0.38, twin=0.0 if clear else 0.7)
    for k in range(crowd):
        # Golden angle and square root fill the bed evenly; the height falls towards the edge.
        t = (k + 0.5) / crowd
        angle, out = start + k * 2.39996 + rng.uniform(-0.2, 0.2), foot * (0.2 + 0.78 * math.sqrt(t))
        large = 1 - t
        near = large > 0.45
        name = "IceClear" if k % 6 == 2 else "Frost" if k % 9 == 4 and not near else "Ice"
        standing(rng, build, (math.cos(angle) * out, math.sin(angle) * out, 0), lean(angle + rng.uniform(-0.5, 0.5), 0.12 + 0.6 * t * rng.uniform(0.6, 1.4)),
                 height * (0.09 + 0.36 * large ** 1.3) * rng.uniform(0.7, 1.25), thick * (0.17 + 0.42 * large) * rng.uniform(0.8, 1.15),
                 name, "Frost" if near else None, FLOOR, 0.06 if near else 0, chips=1 if near else 0, sharp=0.4)
    for k in range(hearts):
        angle = start + 0.5 + k * math.tau / hearts
        out = foot * rng.uniform(0.42, 0.62)
        standing(rng, build, (math.cos(angle) * out, math.sin(angle) * out, 0), lean(angle, rng.uniform(0.2, 0.5)),
                 height * rng.uniform(0.18, 0.28), thick * rng.uniform(0.24, 0.36), "Rune", None, FLOOR, 0, chips=1)


def spikes(rng, build):
    """Long thin spikes that burst out of one point, as a blow of frost leaves them."""
    for k in range(26):
        ring = k / 26
        angle = k * 2.39996 + rng.uniform(-0.2, 0.2)
        tilt = 0.08 + ring * 1.15 + rng.uniform(-0.08, 0.08)
        tall = 2.3 * (1 - 0.52 * ring) * rng.uniform(0.72, 1.0) if k else 2.3
        out = 0.06 + 0.24 * ring
        clear = k % 4 == 1
        standing(rng, build, (math.cos(angle) * out, math.sin(angle) * out, 0), lean(angle, tilt), tall,
                 0.1 * (1 - 0.45 * ring) * rng.uniform(0.8, 1.1), "IceClear" if clear else "Ice", "Frost", FLOOR, 0.07,
                 plates=2 if clear else 0, sharp=0.13, taper=0.035, chips=2)
    for k in range(5):
        angle = k * math.tau / 5 + 0.4
        standing(rng, build, (math.cos(angle) * 0.16, math.sin(angle) * 0.16, 0), lean(angle, 0.35 + 0.1 * k), 0.62, 0.05,
                 "Rune", None, FLOOR, 0, sharp=0.15, chips=0)
    for k in range(30):
        angle, out = rng.uniform(0, math.tau), rng.uniform(0.3, 0.75)
        standing(rng, build, (math.cos(angle) * out, math.sin(angle) * out, 0), lean(angle, rng.uniform(0.4, 1.15)),
                 rng.uniform(0.15, 0.42), rng.uniform(0.018, 0.036), "Frost" if k % 3 == 0 else "Ice", None, FLOOR, 0, sharp=0.2, chips=0)


def ring(rng, build):
    """A ring of ice broken by the magic inside it: slabs that crack and heave, and teeth that lean outward."""
    count = 42
    for k in range(count):
        angle = k * math.tau / count + rng.uniform(-0.03, 0.03)
        # Three gaps of unequal width break the ring.
        gap = min(abs(math.remainder(angle - g, math.tau)) / w for g, w in ((0.6, 0.16), (2.5, 0.24), (4.6, 0.12)))
        if gap < 1:
            continue
        swell = 0.5 + 0.5 * math.sin(angle * 3 + 1.1) * math.sin(angle * 2 + 0.4)
        strength = min(1.0, 0.35 + 0.3 * (gap - 1)) * (0.4 + 0.8 * swell)
        middle = Vector((math.cos(angle), math.sin(angle), 0))
        slab = rock(rng, (0.32, 0.27, 0.12), 15, 0.1).chamfer(0.014)
        tilt = Matrix.Rotation(angle, 4, "Z") @ Matrix.Rotation(-rng.uniform(0.05, 0.4), 4, "Y")
        slab = slab.moved(Matrix.Translation(middle * rng.uniform(2.36, 2.48) + Vector((0, 0, 0.03))) @ tilt)
        slab.clip(*FLOOR, "cut")
        build.solid(slab, hewn(rng, 0.35, 0.93))
        for tooth in range(3 + (strength > 0.5)):
            way = angle + rng.uniform(-0.09, 0.09)
            out = Vector((math.cos(way), math.sin(way), 0))
            side = Vector((-out.y, out.x, 0)) * rng.uniform(-0.35, 0.35)
            clear = (k + tooth) % 4 == 0
            standing(rng, build, out * rng.uniform(2.4, 2.58), out * rng.uniform(0.35, 0.95) + side + Vector((0, 0, 1)),
                     0.12 + strength * (1.15 if tooth == 0 else rng.uniform(0.35, 0.8)), 0.035 + 0.09 * strength * (1.1 if tooth == 0 else rng.uniform(0.45, 0.8)), "IceClear" if clear else "Ice",
                     "Frost", FLOOR, 0.07, sharp=0.2, taper=0.09, chips=1, plates=1 if clear else 0)
        if k % 2:
            way = angle + 0.05
            inner = Vector((math.cos(way), math.sin(way), 0))
            standing(rng, build, inner * 2.24, -inner * 0.6 + Vector((0, 0, 1)), 0.2 * rng.uniform(0.6, 1.2), 0.03, "Rune", None, FLOOR, 0, sharp=0.3)


run({
    "cluster-a": lambda r, b: cluster(r, b, 0.6, 3, 3, 34) or {"stage": "floor", "budget": 6000},
    "cluster-b": lambda r, b: cluster(r, b, 1.2, 4, 4, 44) or {"stage": "floor", "budget": 8000},
    "cluster-c": lambda r, b: cluster(r, b, 2.0, 5, 5, 56) or {"stage": "floor", "budget": 10000},
    "cluster-d": lambda r, b: cluster(r, b, 3.5, 7, 6, 74) or {"stage": "floor", "budget": 14000},
    "frost-spikes": lambda r, b: spikes(r, b) or {"stage": "floor", "budget": 8000},
    "ice-ring": lambda r, b: ring(r, b) or {"stage": "floor", "budget": 18000, "views": ("three_quarter", "top")},
})
