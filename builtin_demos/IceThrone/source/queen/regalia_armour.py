"""The queen's shoulder and forearm crystals. Her left side is +X, for she faces -Y."""
import math
import os
import sys

from mathutils import Vector

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import regalia_lib as lib
from regalia_lib import PALE, Piece, folded, frame, lit
from regalia_jewels import star

UP = Vector((0, 0, 1))


def around(degrees):
    """Level way out of the arm: 0 is straight out (+X), growing toward her back."""
    a = math.radians(degrees)
    return Vector((math.cos(a), math.sin(a), 0))


def pauldron():
    """Feathers of ice over the left shoulder; the pivot is the middle of the shoulder ball, 0.058 in radius."""
    piece = Piece("pauldron-left")
    ball = 0.062

    def on_ball(turn, rise, radius=ball):
        r = math.radians(rise)
        return (around(turn) * math.cos(r) + UP * math.sin(r)) * radius

    # Two silver ribs lie on the shoulder from front to back, with small stones between them.
    for rise, size in ((40, 0.0030), (19, 0.0026)):
        path = [on_ball(-104 + 208 * i / 26, rise + 9 * math.cos(math.radians((-104 + 208 * i / 26) * 0.87)), ball + 0.001) for i in range(27)]
        thin = [0.4 + 0.6 * max(0.0, math.sin(math.pi * i / 26)) ** 0.6 for i in range(27)]
        piece.add("Silver", lib.sweep(path, [(-size, 0), (-size * 0.4, size), (size * 0.4, size), (size, 0), (0, -size * 0.3)], up=lambda i, path=path: path[i], sizes=thin), smooth=True)
    for i in range(11):
        turn = -90 + 18 * i
        at = on_ball(turn, 29.5 + 9 * math.cos(math.radians(turn * 0.87)), ball)
        tall = 0.0064
        piece.add("Gem" if i % 2 == 0 else PALE, lib.peak([(0, -tall), (tall * 0.78, 0), (0, tall), (-tall * 0.78, 0)], 0.0036, 0.002), frame(at, UP, at))
        if i:
            half = turn - 9
            piece.add("Silver", lib.bead(0.0019, 8, 5), frame(on_ball(half, 29.5 + 9 * math.cos(math.radians(half * 0.87)), ball + 0.0015)), smooth=True)
    tiers = (
        # turns, root rise, upward part of the way, length at the middle, width, silver
        ((-90, -60, -30, 0, 30, 60, 90), 46, 2.1, 0.158, 0.034, True),
        ((-75, -45, -15, 15, 45, 75), 41, 0.95, 0.112, 0.032, True),
        ((-88, -53, -18, 18, 53, 88), 12, -1.25, 0.082, 0.034, True),
        ((-71, -36, 0, 36, 71), 8, -1.7, 0.105, 0.030, False),
    )
    for tier, (turns, rise, lift, long, wide, trimmed) in enumerate(tiers):
        for i, turn in enumerate(turns):
            out = around(turn)
            near = math.cos(math.radians(turn * 0.72))
            length = long * (0.42 + 0.58 * near)
            root = on_ball(turn, rise + 6 * near, ball + (0.002 if trimmed else -0.002))
            way = (out + UP * lift).normalized()
            front = out - UP * 0.2 if lift > 0 else out + UP * 0.3
            shape = lib.blade(length, wide * (0.6 + 0.4 * near), 0.0125, 7 * tier + i, belly=0.3, base=0.5, table=0.05, wander=0.07, bend=-0.07 if lift > 0 else 0.10)
            piece.add(folded if turn < 0 else lit, shape, frame(root, way, front), bevel=0.0005)
            if trimmed:
                piece.add("Silver", lib.bar((0, 0, -0.004), (0, 0, length * 0.46), 0.0082, 0.0046, 1.8, 0.35), frame(root + out * 0.0052, way, front), bevel=0.0003)
    star(piece, frame(on_ball(-34, 26, ball + 0.013), UP, around(-34) + UP * 0.35), 0.021, 0.006)
    return piece


def cuff():
    """Crystals on the left forearm: +Z is toward the elbow, +X the outer side. Bore 0.026 at the wrist, 0.034 above."""
    piece = Piece("cuff-left")

    def bore(z):
        return 0.0302 + 0.052 * z

    def hoop(z, out, count=32):
        return [around(360 * i / count) * (bore(z) + out) + UP * z for i in range(count)]

    def band(z, wide, stones):
        """A flat hoop between two rims, set with lozenges."""
        for edge in (-1, 1):
            piece.add("Silver", lib.sweep(hoop(z + edge * wide, 0.0014), lib.wire(0.0016, 6), True, UP), smooth=True)
        piece.add("Silver", lib.sweep(hoop(z, 0.0), [(0, -wide), (0.0013, -wide), (0.0013, wide), (0, wide)], True, UP), smooth=True)
        for i in range(stones):
            out = around(360 * i / stones)
            tall = wide * 0.8
            piece.add("Gem" if i % 2 == 0 else PALE, lib.peak([(0, -tall), (tall * 0.72, 0), (0, tall), (-tall * 0.72, 0)], 0.0034, 0.0004), frame(out * (bore(z) + 0.0013) + UP * z, UP, out))

    band(-0.070, 0.0085, 12)
    band(0.060, 0.0055, 14)
    # Long feathers climb the arm from the wrist band, in two layers, longest and most open on the outer side.
    for layer, turns in enumerate(((0, 45, -45, 90, -90, 135, -135, 180), (22, -22, 66, -66, 112, -112))):
        for i, turn in enumerate(turns):
            out = around(turn)
            near = (0.5 + 0.5 * math.cos(math.radians(turn))) ** 1.3
            length = (0.088 + 0.085 * near) if layer == 0 else (0.052 + 0.052 * near)
            root = out * (bore(-0.056) + 0.0035 + 0.0035 * layer) + UP * -0.0605
            way = UP + out * (0.09 + (0.13 + 0.13 * layer) * near)
            shape = lib.blade(length, 0.019 + 0.010 * near, 0.009, 90 + i + 20 * layer, belly=0.32, base=0.5, table=0.05, wander=0.07, bend=0.02 + 0.06 * near)
            piece.add(folded if turn < 0 else lit, shape, frame(root, way, out), bevel=0.0004)
            piece.add("Silver", lib.bar((0, 0, -0.004), (0, 0, length * 0.36), 0.0062, 0.0042, 1.6, 0.35), frame(root + out * 0.0036, way, out), bevel=0.0003)
    # A fall of small ones points down the back of the hand.
    for turn, long in ((0, 0.046), (36, 0.034), (-36, 0.034), (68, 0.024), (-68, 0.024)):
        out = around(turn)
        shape = lib.blade(long, 0.015, 0.0075, 130 + turn, belly=0.32, base=0.5, table=0.05, wander=0.07, bend=-0.06)
        piece.add(folded if turn < 0 else lit, shape, frame(out * (bore(-0.08) + 0.0025) + UP * -0.0785, out * 0.16 - UP, out), bevel=0.0003)
    star(piece, frame(around(0) * (bore(-0.07) + 0.0050) + UP * -0.068, UP, around(0)), 0.0185, 0.0048)
    return piece


if __name__ == "__main__":
    lib.run({
        "pauldron-left": pauldron, "pauldron-right": lambda: pauldron().mirror("pauldron-right"),
        "cuff-left": cuff, "cuff-right": lambda: cuff().mirror("cuff-right"),
    })
