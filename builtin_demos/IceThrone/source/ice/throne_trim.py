"""The crystal canopy that hangs over the throne (`throne-canopy`, pivot at its top, 4 wide, 4.1 high)
and the inlay round its foot (`rune-ring`, 3 across, lying on the floor at z 0)."""
import math
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import icelib
from throne_lib import *


def corner(radius, i, z=0.0, phase=0.0):
    a = TAU * i / 6 + math.radians(phase)
    return Vector((radius * math.cos(a), radius * math.sin(a), z))


def canopy(pile):
    """A six-pointed crown: a hexagonal ring with a pointed arch on each side, ribs up to one stem, crystals below."""
    band = -2.55
    lathe(pile, "IceDark", [(0.0, -1.30), (0.16, -1.22), (0.11, -1.05), (0.10, -0.40), (0.16, -0.25), (0.10, -0.12), (0.07, 0.0)], 6)
    for z in (-0.32, -1.0):
        lathe(pile, "Silver", [(0.11, z - 0.04), (0.18, z), (0.11, z + 0.04)], 6, caps=(False, False))
    hexagon = [corner(1.62, i, band) for i in range(6)]
    for look_, profile in (("IceDark", [(-0.10, -0.16), (0.05, -0.16), (0.12, -0.08), (0.12, 0.08), (0.05, 0.16), (-0.10, 0.16)]), ("Silver", [(0.10, -0.115), (0.13, -0.10), (0.10, -0.085)]), ("Silver", [(0.10, 0.085), (0.13, 0.10), (0.10, 0.115)])):
        sweep(pile, look_, hexagon[::-1], profile, up=(0, 0, 1), closed=True, solid=True)
    apothem = 1.62 * math.cos(math.pi / 6)
    for i in range(6):
        side = turn(60 * i + 30 + 90) @ at(0, -apothem, band)
        runes(pile, 7, 0.15, 0.20, side @ at(0, -0.121, 0), i)
        sweep(pile, "Ice", arch(0.66, 0.16, 0.86, 0.14, steps=7), bar(0.07, 0.10), solid=True, place=side @ at(0, 0.05, 0))
        for s in (-0.33, 0.33):
            sweep(pile, "Ice", arch(0.30, 0.16, 0.42, 0.14, steps=5), bar(0.045, 0.07), solid=True, place=side @ at(s, 0.035, 0))
        hung_flake(pile, "Silver", 0.17, "star", 0.03, 0.025, side @ at(0, -0.02, 0.70))
        crystal(pile, "Ice", side @ Vector((0, 0, 1.0)), side @ Vector((0, -0.04, 1.42)), 0.05, edge=0.14)
        # Ribs from the corners up to the stem, and long points out and down at each corner.
        c = corner(1.62, i, band)
        rib = [corner(r, i, z) for r, z in ((1.60, band + 0.1), (1.52, band + 0.55), (1.22, band + 1.02), (0.74, band + 1.36), (0.12, band + 1.52))]
        tube(pile, "IceDark", rib, [0.065, 0.060, 0.055, 0.050, 0.045], 6)
        tube(pile, "Silver", [p + Vector((0, 0, 0.062)) for p in rib], [0.018] * 5, 4)
        lathe(pile, "IceDark", [(0.13, -0.22), (0.17, -0.12), (0.17, 0.14), (0.12, 0.24)], 6, at(*c))
        out = corner(1, i)
        crystal(pile, "Ice", c + Vector((0, 0, 0.2)), c + out * 0.16 + Vector((0, 0, 1.15)), 0.085, edge=0.14)
        crystal(pile, "Ice", c + out * 0.05, c + out * 0.38 + Vector((0, 0, 0.42)), 0.055, edge=0.14)
        crystal(pile, "Ice", c + Vector((0, 0, -0.18)), c + out * 0.05 + Vector((0, 0, -1.25)), 0.095, edge=0.14, tip=0.45)
        for k, (dx, l) in enumerate(((-0.55, 0.42), (-0.33, 0.62), (-0.11, 0.82), (0.11, 0.82), (0.33, 0.62), (0.55, 0.42))):
            p = side @ Vector((dx, 0.02, -0.15))
            crystal(pile, "Ice" if k % 2 else "IceClear", p, p + Vector((0, 0, -l)), 0.045, edge=0.14, tip=0.5)
    # The heart: one great crystal with a ring of smaller ones.
    crystal(pile, "IceClear", (0, 0, -1.25), (0, 0, -3.55), 0.20, edge=0.14, tip=0.5, foot=0.5)
    crystal(pile, "Rune", (0, 0, -1.6), (0, 0, -3.0), 0.07, tip=0.5)
    for i in range(6):
        p = corner(0.24, i, -1.30, 30)
        crystal(pile, "Ice", p, corner(0.52, i, -2.55 - 0.25 * (i % 2), 30), 0.09, edge=0.14, tip=0.5)
    rime(pile, [corner(1.62, i, band + 0.17) for i in range(7)], 0.05, 0.08, 150)


def inlay(pile):
    """Lies flat: a silver double ring, runes between, six star points outside the hexagon under the throne."""
    def circle(r):
        return [Vector((r * math.cos(-TAU * i / 72), r * math.sin(-TAU * i / 72), 0)) for i in range(72)]

    for r, w, look_ in ((1.47, 0.05, "Silver"), (1.395, 0.018, "Silver"), (1.165, 0.018, "Silver"), (1.10, 0.05, "Silver")):
        sweep(pile, look_, circle(r), [(-w / 2, 0.0), (-w / 2 + 0.006, 0.008), (w / 2 - 0.006, 0.008), (w / 2, 0.0)], up=(0, 0, 1), closed=True)
    sweep(pile, "IceDark", circle(1.28), [(-0.105, 0.0), (-0.10, 0.004), (0.10, 0.004), (0.105, 0.0)], up=(0, 0, 1), closed=True)
    for i in range(30):
        spot = turn(12 * i) @ at(0, -1.28, 0.004) @ FLOOR
        if i % 5 == 0:
            flake(pile, "Silver", 0.085, "star", 0.016, 0.006, spot)
        else:
            rune(pile, i, 0.13, spot @ turn(180, "Y"), lift=0.005)


icelib.reset()
top, floor_ = Pile(80), Pile(81)
canopy(top)
inlay(floor_)
shown = top.objects("throne-canopy")
icelib.export("throne-canopy", shown)
NIGHT = [((-5, -5, 3), 700, (0.6, 0.82, 1), 2.0), ((5, -3, -4), 200, (0.35, 0.5, 1), 2.0), ((1, 6, 2), 900, (0.35, 0.85, 1), 3.0)]
if wants("canopy"):
    look("canopy", (0, -8, -5.5), (0, 0, -2.1), 45, (640, 640), 40, NIGHT)
for obj in shown:
    obj.hide_render = True
icelib.export("rune-ring", floor_.objects("rune-ring"))
if wants("ring"):
    look("ring", (0.5, -3.5, 2.6), (0, 0, 0), 35, (640, 480), 40, [((-3, 3, 3), 200, (0.6, 0.82, 1), 2.0)])
