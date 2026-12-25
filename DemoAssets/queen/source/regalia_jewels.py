"""The queen's jewels: crown, earring, choker, star charms, hair gem and belt gem."""
import math
import os
import sys

from mathutils import Matrix, Vector

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import regalia_lib as lib
from regalia_lib import PALE, Piece, frame

# The inside of the crown's band: a head 0.165 wide and 0.2 deep, with room for the hair.
HEAD = (0.0855, 0.103)


def cut(normal):
    """A stone in two blues, as in the painting: a deep heart, pale sides toward the light and a deep lower side."""
    if abs(normal.y) > 0.93:
        return "Gem"
    return "Gem" if normal.x * 0.85 - normal.z * 0.5 > 0.12 and abs(normal.y) > 0.12 else PALE


def rimmed(normal):
    """A small round stone: deep in the middle, a pale rim all round."""
    return "Gem" if abs(normal.y) > 0.93 else PALE


def on_ellipse(degrees, a, b, z=0.0):
    """A point of an ellipse about Z and the way out of it; 0 degrees is the front, growing toward +X."""
    t = math.radians(degrees)
    out = Vector((math.sin(t) / a, -math.cos(t) / b, 0)).normalized()
    return Vector((math.sin(t) * a, -math.cos(t) * b, z)), out


def crown():
    piece = Piece("crown")
    a, b = HEAD

    def dip(degrees):
        # The band comes to a soft point over the brow.
        return -0.012 * math.exp(-(((degrees + 180) % 360 - 180) / 24) ** 2)

    count = 72
    angles = [360 * i / count for i in range(count)]

    def ring(out, rise):
        return [on_ellipse(d, a + out, b + out, dip(d) + rise)[0] for d in angles]

    # The band: a flat hoop with two raised rims, a milled bead line and engraved chevrons.
    band = [(0.0, -0.0085), (0.0022, -0.0085), (0.0022, 0.0085), (0.0, 0.0085)]
    up = (0, 0, 1)
    piece.add("Silver", lib.sweep(ring(0.0, 0.0), band, True, up), smooth=True)
    for rise in (-0.0085, 0.0085):
        piece.add("Silver", lib.sweep(ring(0.0016, rise), lib.wire(0.0017, 6), True, up), smooth=True)
    for i in range(60):
        d = 6 * i + 3
        if min(abs((d + 180) % 360 - 180 - s) for s in (-64, -46, -24, 0, 24, 46, 64)) < 4:
            continue
        at, out = on_ellipse(d, a + 0.0022, b + 0.0022, dip(d))
        place = frame(at, up, out)
        for side in (-1, 1):
            piece.add("Silver", lib.bar((0, 0, 0.0052 * side), (0.0034, 0, 0), 0.0011, 0.0009), place)
            piece.add("Silver", lib.bar((0, 0, 0.0052 * side), (-0.0034, 0, 0), 0.0011, 0.0009), place)

    # The kites: (angle, height, width, lean outward).
    kites = ((0, 0.196, 0.058, 7), (25, 0.140, 0.043, 10), (47, 0.102, 0.034, 13), (65, 0.072, 0.026, 15))
    for degrees, tall, wide, lean in kites:
        for side in ((1,) if degrees == 0 else (1, -1)):
            d = degrees * side
            at, out = on_ellipse(d, a + 0.006, b + 0.006, dip(d) + 0.004)
            tilt = math.radians(lean)
            across = out.cross(Vector(up))
            stand = Vector(up) * math.cos(tilt) + out * math.sin(tilt)
            fan = across * -math.sin(math.radians(3.5 if degrees else 0)) * side
            place = frame(at, stand + fan, out)
            piece.add(cut, lib.brilliant(lib.kite(tall, wide), wide * 0.27, wide * 0.2, 0.44), place, bevel=0.0005)
            setting(piece, place, tall, wide)
            # Two slim blades stand behind each stone like the wings of a flame.
            for wing in (-1, 1):
                back = place @ frame((wing * wide * 0.20, wide * 0.16, tall * 0.05), (wing * 0.235, 0.05, 1))
                piece.add(PALE, lib.blade(tall * 0.68, wide * 0.34, wide * 0.13, 5, belly=0.4, base=0.4, steps=4), back, bevel=0.0004)
            stud, out = on_ellipse(d, a + 0.0045, b + 0.0045, dip(d) - 0.001)
            size = wide * 0.13 + 0.002
            piece.add(rimmed, lib.brilliant(lib.ngon(size, 6), 0.0042, 0.001, 0.5), frame(stud, up, out), bevel=0.0002)
            piece.add("Silver", lib.sweep([lib.polar(size * 1.13, 60 * k) for k in range(6)], lib.wire(0.0011, 6), True, (0, -1, 0)), frame(stud, up, out), smooth=True)

    # Pointed arches of silver wire run from stone to stone, a small stone on each point.
    for (d0, tall, _, _), (d1, _, _, _) in zip(kites, kites[1:] + ((82, 0, 0, 0),)):
        for side in (1, -1):
            for grow, size in ((1.0, 0.0013), (0.62, 0.0009)):
                path = []
                for i in range(13):
                    t = i / 12
                    rise = (1 - abs(2 * t - 1) ** 1.6) * tall * 0.23 * grow
                    d = (d0 + (d1 - d0) * (0.5 + (t - 0.5) * (0.5 + 0.42 * grow))) * side
                    path.append(on_ellipse(d, a + 0.0025 + rise * 0.12, b + 0.0025 + rise * 0.12, dip(d) + 0.008 + rise)[0])
                piece.add("Silver", lib.sweep(path, lib.wire(size, 4), up=lambda i, path=path: Vector((path[i].x, path[i].y, 0))), smooth=True)
            d = (d0 + d1) / 2 * side
            rise = tall * 0.23
            at, out = on_ellipse(d, a + 0.004 + rise * 0.12, b + 0.004 + rise * 0.12, dip(d) + 0.008 + rise)
            piece.add(cut, lib.brilliant(lib.kite(tall * 0.17, tall * 0.065, 0.4), 0.0032, 0.002, 0.45), frame(at, Vector(up) + out * 0.12, out), bevel=0.0002)
            piece.add("Silver", lib.bead(0.0019, 8, 5), frame(at), smooth=True)

    # Icicles run on round the back.
    for degrees, tall in ((92, 0.030), (103, 0.024), (114, 0.030), (125, 0.024), (136, 0.030), (147, 0.024), (158, 0.030), (169, 0.024), (180, 0.036)):
        for side in ((1,) if degrees == 180 else (1, -1)):
            at, out = on_ellipse(degrees * side, a + 0.0022, b + 0.0022, 0.0085)
            piece.add(PALE if tall > 0.025 else "Silver", lib.spike(tall, 0.0034, 6, 0.1), frame(at, Vector(up) + out * 0.16, out))
            piece.add("Silver", lib.bead(0.0024, 8, 5), frame(at), smooth=True)
    return piece


def setting(piece, place, tall, wide):
    """Silver that holds a kite: a pointed cup, two claws up its shoulders and a thin outline that ends in a flame."""
    outline = lib.kite(tall, wide)
    grown = [((x * 1.13), z * 1.04 - tall * 0.018) for x, z in outline]
    path = [Vector((x, wide * 0.04, z)) for x, z in grown]
    thin = 0.0011 + wide * 0.012
    low = [path[2], path[1], path[0], path[5], path[4]]
    piece.add("Silver", lib.sweep(low, lib.wire(thin, 6), up=(0, -1, 0), sizes=[0.35, 0.9, 1.25, 0.9, 0.35]), place, smooth=True)
    for x, z in (outline[2], outline[4]):
        piece.add("Silver", lib.bead(thin * 1.5, 8, 5), place @ frame((x * 1.09, 0, z)), smooth=True)
    for side in (-1, 1):
        claw = [Vector((side * wide * 0.10, -wide * 0.05, tall * 0.02)), Vector((side * wide * 0.20, -wide * 0.20, tall * 0.09)), Vector((side * wide * 0.27, -wide * 0.20, tall * 0.19))]
        piece.add("Silver", lib.sweep(claw, lib.wire(thin * 0.85, 6), up=(0, -1, 0), sizes=[1.1, 1, 0.4]), place, smooth=True)


def star(piece, place, radius, depth):
    """The six-point star: six lozenges folded to a peak, light and deep facets by turns, held by silver."""
    half = radius * 0.27
    for k in range(6):
        turn = Matrix.Rotation(math.tau * k / 6, 4, "Y")
        for side in (-1, 1):
            # Each lozenge is two stones that meet on its ridge, so light and dark part along a clean line.
            shape = lib.peak([(0, radius * 0.11), (side * half, radius * 0.50), (0, radius)], depth, depth * 0.8, (side * half * 0.16, radius * 0.47), 0.12)

            def facets(normal, side=side):
                if abs(normal.y) < 0.25:
                    return "Gem"
                return PALE if (normal.z > 0) == (side > 0) else "Gem"

            piece.add(facets, shape, place @ turn, bevel=radius * 0.006)
        gap = place @ turn @ Matrix.Rotation(math.tau / 12, 4, "Y")
        piece.add("Silver", lib.bar((0, 0, radius * 0.12), (0, 0, radius * 0.56), radius * 0.055, depth * 0.62), gap)
        piece.add("Silver", lib.bead(radius * 0.036, 8, 5), gap @ frame((0, 0, radius * 0.575)), smooth=True)
    piece.add("Silver", lib.brilliant(lib.ngon(radius * 0.165, 6), depth * 0.95, depth * 0.85, 0.72, 0.3), place, bevel=radius * 0.006)
    piece.add(PALE, lib.brilliant(lib.ngon(radius * 0.105, 6), depth * 1.3, depth * 1.1, 0.5, 0.6), place)


def charm(name, size):
    """The star with its bead and thread, hung from the origin."""
    piece = Piece(name)
    radius = size * 0.36
    middle = -(size - radius)
    piece.add("Silver", lib.sweep([(0, 0, 0), (0, 0, middle + radius)], lib.wire(size * 0.007, 5), up=(0, -1, 0)), smooth=True)
    piece.add("Silver", lib.bead(size * 0.034, 10, 7), frame((0, 0, -size * 0.13)), smooth=True)
    piece.add("Silver", lib.bead(size * 0.018, 8, 5), frame((0, 0, middle + radius * 1.02)), smooth=True)
    star(piece, frame((0, 0, middle)), radius, size * 0.075)
    return piece


def drop(piece, place, tall, wide, thin):
    """A hanging kite in a silver cap."""
    turned = place @ Matrix.Rotation(math.pi, 4, "Y")
    piece.add(cut, lib.brilliant(lib.kite(tall, wide, 0.36), wide * 0.32, wide * 0.32, 0.48), turned, bevel=wide * 0.012)
    path = [Vector((x * 1.1, 0, z - tall * 0.02)) for x, z in (lib.kite(tall, wide, 0.36)[i] for i in (2, 1, 0, 5, 4))]
    piece.add("Silver", lib.sweep(path, lib.wire(thin, 6), up=(0, -1, 0), sizes=[0.4, 1, 1.4, 1, 0.4]), turned, smooth=True)


def earring():
    piece = Piece("earring")
    hook = [Vector((0, 0.0045 * math.sin(t), -0.0045 + 0.0045 * math.cos(t))) for t in (math.pi * (1.25 - 1.6 * i / 8) for i in range(9))]
    piece.add("Silver", lib.sweep(hook, lib.wire(0.0006, 5), up=(1, 0, 0)), smooth=True)
    at = -0.0115
    for size in (0.0024, 0.0019):
        piece.add("Silver", lib.bead(size, 10, 7), frame((0, 0, at)), smooth=True)
        at -= size * 2.1
    piece.add(rimmed, lib.brilliant(lib.ngon(0.0062, 6), 0.0034, 0.0034, 0.5), frame((0, 0, at - 0.0055)), bevel=0.0002)
    piece.add("Silver", lib.sweep([lib.polar(0.0072, 60 * k) + Vector((0, 0, at - 0.0055)) for k in range(6)], lib.wire(0.0007, 6), True, (0, -1, 0)), smooth=True)
    piece.add("Silver", lib.bead(0.0014, 8, 5), frame((0, 0, at - 0.014)), smooth=True)
    drop(piece, frame((0, 0, at - 0.0155)), 0.038, 0.0135, 0.0008)
    for side in (-1, 1):
        root = Vector((side * 0.0062, 0, at - 0.0092))
        piece.add("Silver", lib.sweep([root, root - Vector((0, 0, 0.007))], lib.wire(0.0004, 5), up=(0, -1, 0)), smooth=True)
        drop(piece, frame(root - Vector((0, 0, 0.007))), 0.014, 0.0052, 0.0005)
    return piece


def choker():
    piece = Piece("choker")
    a, b = 0.054, 0.057

    def dip(d):
        # Lower at the front, as a collar lies on a neck.
        return -0.007 * (0.5 + 0.5 * math.cos(math.radians(d)))

    angles = [360 * i / 72 for i in range(72)]
    for rise, size in ((0.0055, 0.0011), (-0.0055, 0.0011)):
        piece.add("Silver", lib.sweep([on_ellipse(d, a + 0.001, b + 0.001, dip(d) + rise)[0] for d in angles], lib.wire(size, 6), True, (0, 0, 1)), smooth=True)
    piece.add("Silver", lib.sweep([on_ellipse(d, a, b, dip(d))[0] for d in angles], [(0, -0.005), (0.0012, -0.005), (0.0012, 0.005), (0, 0.005)], True, (0, 0, 1)), smooth=True)
    for i in range(24):
        d = 15 * i
        if i == 0:
            continue
        at, out = on_ellipse(d, a + 0.0012, b + 0.0012, dip(d))
        look = "Gem" if i % 2 == 0 else PALE
        piece.add(look, lib.brilliant([(0, -0.0042), (0.0036, 0), (0, 0.0042), (-0.0036, 0)], 0.0022, 0.0005, 0.5), frame(at, (0, 0, 1), out), bevel=0.0002)
    # Drops fall from the lower rim, longest at the throat.
    for d, tall in ((0, 0.044), (17, 0.027), (32, 0.021), (46, 0.016)):
        for side in ((1,) if d == 0 else (1, -1)):
            at, out = on_ellipse(d * side, a + 0.0025, b + 0.0025, dip(d) - 0.0068)
            piece.add("Silver", lib.bead(0.0016 if d else 0.0022, 8, 5), frame(at), smooth=True)
            drop(piece, frame(at - Vector((0, 0, 0.0012)), Vector((0, 0, 1)) - out * 0.25, out), tall, tall * 0.38, 0.0007)
    star(piece, frame((0, -b - 0.0035, dip(0))), 0.0125, 0.0028)
    return piece


def hair_gem():
    piece = Piece("hair-gem")
    star(piece, frame((0, -0.006, 0)), 0.026, 0.0055)
    for k in range(6):
        a = 60 * k + 30
        piece.add("Silver", lib.bar(lib.polar(0.010, a, -0.003), lib.polar(0.0275, a, -0.003), 0.0026, 0.0014, 0.9))
        piece.add("Silver", lib.bead(0.0016, 8, 5), frame(lib.polar(0.0285, a, -0.003)), smooth=True)
    drop(piece, frame((0, -0.005, -0.0275)), 0.034, 0.012, 0.0008)
    return piece


def belt_gem():
    piece = Piece("belt-gem")
    rim = lib.kite(0.062, 0.05, 0.5)
    place = frame((0, -0.006, -0.031))
    piece.add(cut, lib.brilliant(rim, 0.013, 0.004, 0.5), place, bevel=0.0005)
    middle = Vector((0, 0, 0.031))
    for grow, size, back in ((1.12, 0.0018, 0.0), (1.3, 0.001, 0.002)):
        path = [middle + (Vector((x, 0, z)) - middle) * grow + Vector((0, back, 0)) for x, z in rim]
        piece.add("Silver", lib.sweep(path, lib.wire(size, 6), True, (0, -1, 0)), place, smooth=True)
    # Two wings of small blades spread along the waist.
    for side in (-1, 1):
        for i, (angle, long) in enumerate(((90, 0.074), (72, 0.06), (108, 0.06), (54, 0.042), (126, 0.042))):
            root = lib.polar(0.029, angle * side, -0.003 + 0.0006 * i)
            shape = lib.blade(long, 0.0145, 0.0065, i + 3, belly=0.3, base=0.45, table=0.05, wander=0.06, bend=-0.10)
            piece.add(lib.lit if side > 0 else lib.folded, shape, frame(root, lib.polar(1, angle * side)), bevel=0.0003)
            piece.add("Silver", lib.bar(lib.polar(0.026, angle * side, -0.004), lib.polar(0.029 + long * 0.4, angle * side, -0.0045), 0.0042, 0.0022, 1.2, 0.5))
    drop(piece, frame((0, -0.006, -0.036)), 0.05, 0.017, 0.001)
    return piece


if __name__ == "__main__":
    lib.run({
        "crown": crown, "earring": earring, "choker": choker, "star-charm": lambda: charm("star-charm", 0.09),
        "star-charm-small": lambda: charm("star-charm-small", 0.055), "hair-gem": hair_gem, "belt-gem": belt_gem,
    })
