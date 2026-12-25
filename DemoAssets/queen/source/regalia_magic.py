"""The queen's magic: the crystal orb, the halo of shards and runes, the crystal wings and the ice petal."""
import math
import os
import random
import sys

from mathutils import Matrix, Vector

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import regalia_lib as lib
from regalia_lib import PALE, Piece, folded, frame, lit, polar
from regalia_jewels import star


def orb():
    """A cut crystal with a light in it, held by six silver ribs. 0.3 m from tip to tip, pivot in the middle."""
    piece = Piece("orb")
    points = [Vector((0, 0, 0.122)), Vector((0, 0, -0.122))]
    for z, radius, turn, count in ((0.082, 0.042, 0, 6), (0.036, 0.077, 30, 6), (-0.018, 0.086, 0, 6), (-0.066, 0.056, 30, 6)):
        points += [Vector((math.sin(a) * radius, -math.cos(a) * radius, z)) for a in (math.radians(turn + 360 * k / count) for k in range(count))]
    piece.add("IceClear", lib.hull(points), bevel=0.0012)
    # The light: a sheaf of thin crystals about a violet heart.
    piece.add("Violet", lib.crystal(0.105, 0.019, 9, 6, 0.36, 0.36, 1.0, 0.0), bevel=0.0008)
    for k in range(6):
        a = math.tau * k / 6 + 0.3
        out = Vector((math.sin(a), -math.cos(a), 0))
        lift = 0.016 if k % 2 else -0.016
        piece.add("Rune", lib.crystal(0.062, 0.0065, 20 + k, 5, 0.36, 0.36, 1.0, 0.0), frame(out * 0.034 + Vector((0, 0, lift)), Vector((0, 0, 1)) + out * (0.35 if k % 2 else -0.35)))
    for k in range(6):
        a = math.tau * k / 6
        out = Vector((math.sin(a), -math.cos(a), 0))
        path = [out * (0.012 + 0.092 * math.cos(t) ** 0.8) + Vector((0, 0, 0.128 * math.sin(t))) for t in (math.radians(-86 + 172 * i / 28) for i in range(29))]
        thick = [0.75 + 0.5 * math.sin(math.pi * i / 28) for i in range(29)]
        piece.add("Silver", lib.sweep(path, [(-0.0034, 0), (0, 0.0042), (0.0034, 0), (0, -0.0024)], up=lambda i, path=path, out=out: path[i] + out * 0.02, sizes=thick), smooth=True)
        # Where rib and girdle cross sits a small star of silver with a blue stone.
        node = out * 0.1075
        for spoke in range(6):
            way = polar(1, 60 * spoke + 30)
            piece.add("Silver", lib.bar((0, 0, 0), way * 0.015, 0.0038, 0.0026, 0.9, 0.6), frame(node, front=out))
        piece.add("Gem", lib.brilliant(lib.ngon(0.0068, 6), 0.0055, 0.002, 0.5), frame(node, front=out), bevel=0.0002)
        # Leaves from both caps lie along the ribs.
        for up in (-1, 1):
            piece.add("Silver", lib.blade(0.045, 0.015, 0.004, k, belly=0.4, base=0.5, bend=-0.18), frame(Vector((0, 0, up * 0.127)) + out * 0.014, out + Vector((0, 0, -up * 0.55)), out + Vector((0, 0, up))))
    for z, size in ((0.0, 0.0019),):
        ring = [Vector((math.sin(math.tau * i / 48) * 0.1035, -math.cos(math.tau * i / 48) * 0.1035, z)) for i in range(48)]
        piece.add("Silver", lib.sweep(ring, lib.wire(size, 6), True, (0, 0, 1)), smooth=True)
    for up in (-1, 1):
        cap = [(0.004, 0.118), (0.017, 0.121), (0.0195, 0.126), (0.013, 0.131), (0.007, 0.134), (0.004, 0.137)]
        piece.add("Silver", lib.lathe([(r, z) for r, z in cap], 12), frame(up=(0, 0, up), front=(0, -1, 0)), smooth=True)
        piece.add("Gem", lib.spike(0.022, 0.0052, 6, 0.1), frame((0, 0, up * 0.131), (0, 0, up)), bevel=0.0003)
    return piece


def arc(radius, start, end, profile, step=3.0, y=0.0):
    """A bow of a ring that faces the viewer."""
    count = max(2, int(abs(end - start) / step) + 1)
    return lib.sweep([polar(radius, start + (end - start) * i / (count - 1), y) for i in range(count)], profile, up=(0, -1, 0))


def halo():
    """A broken wheel, 2.2 m: rune plates between silver bows, six great shards, and splinters that drift off at the break."""
    piece = Piece("halo")
    rng = random.Random(7)
    written = 0
    flat = [(-0.010, -0.004), (-0.002, -0.013), (0.002, -0.013), (0.010, -0.004), (0.010, 0.004), (0, 0.010), (-0.010, 0.004)]
    thin = [(-0.0035, 0), (0, -0.0045), (0.0035, 0), (0, 0.0045)]
    # The wheel is whole at the top and falls apart toward the lower right.
    for start, end in ((-158, -92), (-88, -32), (-28, 28), (32, 88), (92, 128)):
        piece.add("Silver", arc(0.60, start, end, flat), bevel=0.0008)
        piece.add("Silver", arc(0.745, start + 1.5, end - 1.5, flat), bevel=0.0008)
        piece.add("Silver", arc(0.572, start + 5, end - 5, thin))
        count = max(2, round((end - start) / 11))
        for i in range(count):
            a = start + (end - start) * (i + 0.5) / count
            half = (end - start) / count / 2 - 0.7
            rim = [polar(r, a + s) for r, s in ((0.615, -half), (0.615, half), (0.73, half), (0.73, -half))]
            middle = sum(rim, Vector()) / 4
            plate = lib.brilliant([(p.x - middle.x, p.z - middle.z) for p in rim], 0.009, 0.009, 0.84, 0.3)
            piece.add("IceClear", plate, frame(middle), bevel=0.0012)
            if abs((a + 30) % 60 - 30) < 4 and a < 115:
                continue
            written += 1
            for shape in lib.rune(written * 3, 0.072, 0.0085, 0.004):
                piece.add("Rune", shape, Matrix.Translation(polar(0.6725, a, -0.0125)) @ Matrix.Rotation(math.radians(a), 4, "Y"))
    for start, end in ((-140, -66), (-54, -8), (8, 54), (66, 112)):
        piece.add("Rune", arc(0.79, start, end, [(x * 0.7, y * 0.7) for x, y in thin]))
    # Six great shards on the axes of the snowflake, each with a silver clasp and two lesser blades.
    for k in range(6):
        a = 60 * k
        broken = a == 120
        if a == 180:
            continue
        shift = 0.05 if broken else 0.0
        root = polar(0.80 + shift, a)
        way = polar(1, a + (9 if broken else 0))
        piece.add(folded, lib.blade(0.30 - shift, 0.105, 0.050, 140 + k, belly=0.3, base=0.3, table=0.05, wander=0.08), frame(root, way), bevel=0.0018)
        for side in (-1, 1):
            piece.add(lit if side > 0 else folded, lib.blade(0.21, 0.058, 0.032, 150 + k, belly=0.3, base=0.3, table=0.05, wander=0.08), frame(polar(0.79 + shift, a + 5.2 * side), polar(1, a + 17 * side)), bevel=0.0014)
        if not broken:
            star(piece, frame(polar(0.6725, a, -0.012), polar(1, a)), 0.066, 0.02)
            for shape in (lib.bar(polar(0.73, a), polar(0.90, a), 0.024, 0.026, 1.6, 0.3), lib.bar(polar(0.76, a), polar(0.82, a + 5.5), 0.013, 0.018, 1.2, 0.4), lib.bar(polar(0.76, a), polar(0.82, a - 5.5), 0.013, 0.018, 1.2, 0.4)):
                piece.add("Silver", shape, bevel=0.0008)
    # Lesser shards between, uneven, never two alike side by side.
    for a in range(-150, 128, 10):
        if min(abs((a - m + 180) % 360 - 180) for m in range(0, 360, 60)) < 14:
            continue
        crest = 1 - abs((a % 60) - 30) / 30
        long = 0.125 + 0.085 * crest + rng.uniform(-0.018, 0.018)
        piece.add(folded, lib.blade(long, 0.054 + 0.014 * crest, 0.030, 200 + a, belly=0.3, base=0.3, table=0.05, wander=0.1), frame(polar(0.812, a), polar(1, a + rng.uniform(-5, 5))), bevel=0.0012)
    # Thorns point inward from the inner bow, small, two to a plate.
    for a in range(-153, 126, 6):
        if a % 60 and min(abs(a - e) for e in (-90, -30, 30, 90)) > 3:
            piece.add("Gem" if a % 12 else PALE, lib.spike(0.030 if a % 12 else 0.046, 0.0075, 4, 0.2), frame(polar(0.566, a), -polar(1, a)))
    # Pieces of the break, adrift.
    for i, (a, r, size) in enumerate(((134, 0.70, 0.10), (139, 0.60, 0.07), (146, 0.77, 0.12), (153, 0.66, 0.075), (161, 0.86, 0.11), (166, 0.71, 0.06), (174, 0.79, 0.085), (187, 0.72, 0.07), (194, 0.83, 0.09), (141, 0.92, 0.075))):
        lean = Vector((rng.uniform(-1, 1), rng.uniform(-0.5, 0.5), rng.uniform(-1, 1)))
        piece.add(folded, lib.crystal(size, size * 0.24, 300 + i, 5), frame(polar(r, a, rng.uniform(-0.03, 0.03)), polar(1, a) + lean * 0.7), bevel=0.0012)
    return piece


def facets(normal):
    """The great blades: clear along the middle, where the lit vein shows, pale on one side and deep on the other."""
    return "IceClear" if abs(normal.x) < 0.17 else folded(normal)


def wing():
    """Seven blades of ice that float in a fan to her left (+X); the pivot is at her shoulder blade, tips lean forward."""
    piece = Piece("crystal-wing-left")
    fan = ((14, 1.10), (32, 1.24), (50, 1.22), (68, 1.08), (86, 0.90), (104, 0.70), (122, 0.52))
    for i, (angle, long) in enumerate(fan):
        root = polar(0.30 - 0.012 * i, angle + 2, 0.03 * i)
        way = polar(1, angle) + Vector((0, -0.02 * i, 0))
        place = frame(root, way)
        wide = 0.10 + 0.075 * long
        shape = lib.blade(long, wide, 0.036 + 0.012 * long, 400 + i, belly=0.34, base=0.22, table=0.34, wander=0.08, bend=0.08, sweep=0.10, steps=7)
        piece.add(facets, shape, place, bevel=0.0022)
        # A lit vein follows the bend of the blade a little proud of its face.
        for face in (-1, 1):
            vein = [Vector((0.10 * long * t * t, -0.08 * long * t * t + face * (0.0165 + 0.006 * long) * min(1, 0.55 + t * 1.3), long * t)) for t in (0.05 + 0.5 * j / 8 for j in range(9))]
            piece.add("Rune", lib.sweep(vein, [(-0.0045, 0), (0, 0.004), (0.0045, 0), (0, -0.004)], up=(0, face, 0), sizes=[1.2 - 0.13 * j for j in range(9)]), place)
        # The root is held by a silver leaf, with a splinter adrift behind it.
        piece.add("Silver", lib.bar((0, 0, -0.045), (0, 0, long * 0.17), 0.024, 0.030, 1.6, 0.3), place, bevel=0.0008)
        for side in (-1, 1):
            piece.add("Silver", lib.bar((0, 0, -0.012), (side * 0.034, 0, long * 0.075 + 0.02), 0.013, 0.021, 1.2, 0.4), place, bevel=0.0006)
        piece.add("Gem", lib.brilliant([(0, -0.02), (0.012, 0), (0, 0.02), (-0.012, 0)], 0.034, 0.034, 0.5), place @ frame((0, 0, 0.004)), bevel=0.0006)
        piece.add(folded, lib.crystal(0.10, 0.018, 420 + i, 5), frame(polar(0.19 - 0.006 * i, angle + 3, 0.03 * i), way), bevel=0.0008)
    return piece


def petal():
    """One petal of ice, 0.5 m, tip up, pivot in the middle; cupped toward the viewer."""
    piece = Piece("magic-petal")
    place = frame((0, 0.02, -0.25))
    piece.add(facets, lib.blade(0.5, 0.15, 0.040, 501, belly=0.42, base=0.12, table=0.34, wander=0.06, bend=0.16, steps=7), place, bevel=0.0018)
    for face in (-1, 1):
        vein = [Vector((0, -0.16 * 0.5 * t * t + face * 0.0165 * min(1, 0.5 + t * 1.4), 0.5 * t)) for t in (0.04 + 0.6 * j / 8 for j in range(9))]
        piece.add("Rune", lib.sweep(vein, [(-0.0035, 0), (0, 0.0035), (0.0035, 0), (0, -0.0035)], up=(0, face, 0), sizes=[1.2 - 0.13 * j for j in range(9)]), place)
    return piece


if __name__ == "__main__":
    lib.run({
        "orb": orb, "halo": halo, "crystal-wing-left": wing,
        "crystal-wing-right": lambda: wing().mirror("crystal-wing-right"), "magic-petal": petal,
    })
