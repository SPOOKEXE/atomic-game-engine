"""The side gallery east of the dais (`gallery`, x 10..15, y 15..20, floor z 4.2) and its mirror `gallery-west`, in place.

The stair arrives through the portal at y 15, 4.1 clear between its piers. The side toward the throne (x 10) has a parapet
under two open arches; a deep niche with crystals opens in the block below it.
"""
import math
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import icelib
from throne_lib import *
from throne_wall import HOOD, ORDER, crested, pinnacle, shaft

FLOOR_Z = 4.2


def build(pile):
    # The block: its west side is a wall drawn along -Y..: plan x runs from y 20 to y 15.
    side = at(10.0, 20.0, 0) @ turn(-90)
    niche = [p + Vector((2.5, 0, 0)) for p in arch(1.15, 1.6, 1.15, 0.25, steps=9)]
    edge = [Vector(p) for p in ((0, 0, 0), (0, 0, FLOOR_Z - 0.1), (5.0, 0, FLOOR_Z - 0.1), (5.0, 0, 0))]
    plate(pile, "IceDark", [edge, niche], 0.0, 0.3, 0.01, side)
    middle = side @ at(2.5)
    for by, y, look_ in ((0.32, 0.0, "IceDark"), (0.03, 0.26, "Ice")):
        sweep(pile, look_, arch(1.15, 1.6, 1.15, 0.25, by, 9), ORDER, place=middle @ at(0, y, 0))
    sweep(pile, "IceDark", arch(1.15, 1.6, 1.15, 0.25, 0.16, 9), [(0, -0.3), (0, 0), (0.2, 0)], place=middle @ at(0, 0.05, 0))
    sweep(pile, "Silver", arch(1.15, 1.6, 1.15, 0.25, 0.60, 9), vee(0.03, 0.02), place=middle)
    sweep(pile, "IceDark", arch(1.15, 1.6, 1.15, 0.25, steps=9), [(0, -1.5), (0, 0)], place=middle @ at(0, 0.28, 0))
    plate(pile, "IceDark", [arch(1.18, 1.6, 1.18, 0.2, steps=9)], 1.75, 0.03, 0.002, middle)
    box(pile, "IceDark", (-1.2, 0.05, 0.0), (1.2, 1.8, 0.27), 0.02, middle)
    cluster(pile, "Ice", middle @ Vector((0, 0.95, 0.24)), 0.42, 1.9, 9, 0.15, 0.4, edge=0.14)
    cluster(pile, "IceClear", middle @ Vector((-0.6, 0.6, 0.24)), 0.3, 0.8, 6, 0.08, 0.5, edge=0.14)
    cluster(pile, "IceClear", middle @ Vector((0.65, 0.7, 0.24)), 0.3, 0.95, 6, 0.08, 0.5, edge=0.14)
    for x, z in ((-0.25, 0.9), (0.3, 1.2), (0.05, 0.6)):
        crystal(pile, "Rune", middle @ Vector((x, 1.25, 0.26)), middle @ Vector((x * 1.7, 1.3, 0.3 + z)), 0.06)
    for x in (0.45, 4.55):
        flake(pile, "Silver", 0.26, "fern", 0.035, 0.03, side @ at(x, 0, 2.95))
        sweep(pile, "IceDark", arch(0.27, 1.9, 0.45, 0.6, steps=5), bar(0.08, 0.07), place=side @ at(x))
        for i in range(3):
            rune(pile, i * 3 + int(x), 0.3, side @ at(x, 0, 1.0 + i * 0.45), "Silver", lift=0.012)
    base = [(0.0, 0.0), (0.0, 0.22), (0.16, 0.22), (0.26, 0.12), (0.34, 0.0)]
    crown = [(-0.42, 0.0), (-0.36, 0.08), (-0.26, 0.10), (-0.16, 0.22), (-0.03, 0.24), (0.0, 0.20), (0.0, -0.2)]
    for profile, z in ((base, 0.0), (crown, FLOOR_Z)):
        sweep(pile, "IceDark", [Vector((0, 0, z)), Vector((5.0, 0, z))], profile, place=side)
    runes(pile, 11, 0.2, 0.42, side @ at(2.5, 0, 3.62), 1)
    icicles(pile, side @ Vector((0.1, -0.2, FLOOR_Z - 0.1)), side @ Vector((4.9, -0.2, FLOOR_Z - 0.1)), 24, 0.4)
    # The front of the block, behind the stair, and the floor.
    plate(pile, "IceDark", [[Vector((10.29, 0, 0)), Vector((10.29, 0, FLOOR_Z - 0.05)), Vector((15, 0, FLOOR_Z - 0.05)), Vector((15, 0, 0))]], 15.0, 0.1, 0.002)
    plate(pile, "IceDark", [[Vector((10, 0, 15)), Vector((15, 0, 15)), Vector((15, 0, 20.75)), Vector((10, 0, 20.75))]], -FLOOR_Z + 0.02, 0.05, 0.004, FLOOR)
    for i in range(5):
        for j in range(5):
            x, y = 10 + i, 15.0 + j
            tile = [Vector((x + 0.006, 0, y + 0.006)), Vector((x + 0.994, 0, y + 0.006)), Vector((x + 0.994, 0, y + 0.994)), Vector((x + 0.006, 0, y + 0.994))]
            plate(pile, "Ice", [tile], -FLOOR_Z - pile.rng.uniform(0, 0.003), 0.04, 0.012, FLOOR)

    # Crystal lanterns stand on the newels of the floor's inner corners and light the panel behind.
    for x, y in ((10.75, 19.4), (14.3, 19.4)):
        lathe(pile, "IceDark", [(0.30, FLOOR_Z), (0.30, FLOOR_Z + 0.16), (0.22, FLOOR_Z + 0.24), (0.14, FLOOR_Z + 0.6), (0.24, FLOOR_Z + 0.78), (0.24, FLOOR_Z + 0.86)], 6, at(x, y, 0))
        lathe(pile, "Silver", [(0.235, FLOOR_Z + 0.795), (0.265, FLOOR_Z + 0.82), (0.235, FLOOR_Z + 0.845)], 6, at(x, y, 0), caps=(False, False))
        cluster(pile, "Ice", (x, y, FLOOR_Z + 0.84), 0.2, 1.05, 8, 0.085, 0.45, edge=0.14)
        crystal(pile, "Rune", (x, y - 0.05, FLOOR_Z + 0.84), (x + 0.05, y - 0.16, FLOOR_Z + 1.35), 0.05)
    # Rough ice climbs the portal's feet and the corner toward the hall.
    for x, lean in ((10.22, 0.25), (14.78, -0.25)):
        cluster(pile, "Ice", (x, 14.98, FLOOR_Z - 0.05), 0.3, 0.9, 7, 0.08, 0.7, edge=0.14, away=(0, -0.35, 0))
        rime(pile, [Vector((x - 0.3, 15.0, FLOOR_Z + 0.02)), Vector((x + 0.3, 15.0, FLOOR_Z + 0.02))], 0.08, 0.10, 40)
    cluster(pile, "Ice", (9.95, 15.05, 0.0), 0.5, 2.1, 9, 0.17, 0.5, edge=0.14, away=(-0.2, -0.1, 0))

    # Parapet and arcade toward the throne.
    parapet(pile, side)
    # Portal over the head of the stair.
    portal(pile)


def parapet(pile, side):
    top = FLOOR_Z + 0.95
    inside_ = side @ at(0, 0.16, 0)
    box(pile, "IceDark", (0.3, -0.10, FLOOR_Z), (4.7, 0.10, FLOOR_Z + 0.12), 0.02, inside_)
    box(pile, "IceDark", (0.3, -0.13, top - 0.12), (4.7, 0.13, top), 0.035, inside_)
    stroke(pile, "Silver", (0.4, 0.0), (4.6, 0.0), 0.03, 0.008, inside_ @ at(0, 0, top) @ turn(-90, "X"))
    holes = []
    n = 8
    for i in range(n):
        x = 0.72 + i * (4.28 - 0.72) / (n - 1)
        holes.append([p + Vector((x, 0, 0)) for p in arch(0.17, FLOOR_Z + 0.42, 0.28, FLOOR_Z + 0.18, steps=5)])
    slab = [Vector((0.3, 0, FLOOR_Z + 0.1)), Vector((0.3, 0, top - 0.1)), Vector((4.7, 0, top - 0.1)), Vector((4.7, 0, FLOOR_Z + 0.1))]
    plate(pile, "IceDark", [slab, *holes], -0.06, 0.12, 0.02, inside_, back=True)
    rime(pile, [inside_ @ Vector((0.4, 0, top)), inside_ @ Vector((4.6, 0, top))], 0.05, 0.06, 90)
    # Two open arches on slim columns above it.
    for x in (0.28, 2.5):
        shaft(pile, *(inside_ @ Vector((x, 0, 0))).xy, FLOOR_Z, 7.6, 0.13, 2)
    for x in (1.39, 3.61):
        for w, d, y, look_ in ((0.30, 0.30, 0.15, "IceDark"), (0.12, 0.40, 0.20, "Ice")):
            sweep(pile, look_, arch(1.02, 7.6, 1.5, 7.55, steps=8), bar(w, d), solid=True, place=inside_ @ at(x, y, 0))
        hung_flake(pile, "Silver", 0.42, "star", 0.06, 0.04, inside_ @ at(x, 0.0, 8.35))
    sweep(pile, "IceDark", [Vector((0, 0, 9.6)), Vector((5.0, 0, 9.6))], [(-0.35, 0), (-0.3, 0.12), (-0.12, 0.16), (-0.04, 0.26), (0.0, 0.26), (0.0, -0.26), (-0.04, -0.26), (-0.12, -0.16), (-0.3, -0.12)], solid=True, place=inside_)
    crested(pile, [Vector((0.2, 0, 9.58)), Vector((4.9, 0, 9.58))], 0.55, 0.38, inside_)
    icicles(pile, inside_ @ Vector((0.4, 0, 9.27)), inside_ @ Vector((4.8, 0, 9.27)), 20, 0.4)


def portal(pile):
    for x in (10.22, 14.78):
        lathe(pile, "IceDark", [(0.30, FLOOR_Z - 0.02), (0.30, FLOOR_Z + 0.3), (0.23, FLOOR_Z + 0.42), (0.21, FLOOR_Z + 0.5), (0.21, 7.1), (0.30, 7.4), (0.32, 7.6)], 6, at(x, 15.2, 0))
        for z in (5.4, 6.6):
            lathe(pile, "Silver", [(0.21, z - 0.04), (0.26, z), (0.21, z + 0.04)], 6, at(x, 15.2, 0), caps=(False, False))
        for i in range(3):
            rune(pile, i * 2 + int(x), 0.3, at(x, 15.2 - 0.21 * math.cos(math.pi / 6) + 0.002, 5.65 + i * 0.3 * 1.05), lift=0.012)
        pinnacle(pile, x, 15.2, 9.35 if x < 12 else 9.35, 0.36, 2.3)
    m = at(12.5, 15.2)
    sweep(pile, "IceDark", arch(2.12, 7.55, 2.5, 7.5, 0.1, 12), bar(0.36, 0.44), solid=True, place=m @ at(0, 0.22, 0))
    sweep(pile, "Ice", arch(2.12, 7.55, 2.5, 7.5, 0.02, 12), bar(0.14, 0.56), solid=True, place=m @ at(0, 0.28, 0))
    sweep(pile, "Silver", arch(2.12, 7.55, 2.5, 7.6, 0.20, 12), vee(0.03, 0.02), place=m @ at(0, -0.22, 0))
    crested(pile, arch(2.12, 7.55, 2.5, 7.9, 0.26, 12), 0.5, 0.42, m)
    for x in (-2.28, 2.28):
        box(pile, "IceDark", (x - 0.2, -0.2, 7.58), (x + 0.2, 0.2, 9.4), 0.03, m)
    # Cusps on the inside of the arch.
    for i, p in enumerate(arch(2.12, 7.55, 2.5, None, -0.12, 9)):
        if 0 < i < 18 and i != 9:
            inward = Vector((-p.x * 0.6, 0, 8.3 - p.z)).normalized()
            crystal(pile, "Ice", m @ (p - inward * 0.05), m @ (p + inward * (0.34 if i % 2 else 0.22)), 0.06, edge=0.14, tip=0.5)
    # Hanging tracery inside the point of the arch.
    hung_flake(pile, "Silver", 0.62, "fern", 0.07, 0.05, m @ at(0, 0, 8.9))
    sweep(pile, "Ice", ring(0.70, 24), bar(0.09, 0.14), solid=True, closed=True, place=m @ at(0, 0.07, 8.9))
    crystal(pile, "Ice", m @ Vector((0, 0, 10.1)), m @ Vector((0, 0, 11.3)), 0.14, edge=0.14)
    icicles(pile, m @ Vector((-1.2, 0, 9.2)), m @ Vector((1.2, 0, 9.2)), 2, 0.3)


icelib.reset()
east, west = Pile(70), Pile(70)
build(east)
west.merge(east, grow(-1, 1, 1))
icelib.export("gallery", east.objects("gallery"))
icelib.export("gallery-west", west.objects("gallery-west"))
if wants("near"):
    person(12, 14, 0)
    look("gallery-near", (2.5, 8.5, 3.6), (11.5, 17, 5.0), 26, (900, 760), 40, [((-6, 0, 16), 5000, (0.6, 0.82, 1), 5.0), ((8, 2, 5), 1200, (0.35, 0.5, 1), 4.0), ((12.5, 18, 14), 900, (0.35, 0.85, 1), 3.0)])
