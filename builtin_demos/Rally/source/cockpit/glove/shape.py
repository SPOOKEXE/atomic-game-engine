"""The gloves closed round the rim: four fingers, the thumb over them, the back of the hand and a loose gauntlet.

    uv run shape.py right|left <shape.npz> [step in metres]     one glove, from round cones melted together and folds laid on them
    blender.sh finish.py <shape.npz> <low.npz>       hem, fewer triangles, places in the pictures (builtin_demos/shared/tools)
    uv run tex.py ...                                pictures, baked light and the two .glb files

Metres in the rim's own frame, as Hand.luau has it: Y along the rim, X away from the wheel's middle.
"""

import itertools
import sys

import numpy as np
from skimage import measure


def V(*a):
    return np.array(a, float)


WRIST = V(0.033, -0.031, 0.072)
ARM = V(0.375, -0.783, 0.496)
ARM /= np.linalg.norm(ARM)
RIM = 0.0158
# How far past the wrist the cuff ends: just where the sleeve has become narrow, so that it can lie close and soft.
END = 0.055
ACROSS = V(0, 1, 0) - ARM * ARM[1]
ACROSS /= np.linalg.norm(ACROSS)
FRONT = np.cross(ACROSS, ARM)
# The back of the hand: from the knuckles to the wrist.
KNUCKLES = V(0.0262, 0.002, -0.0312)
BACK = WRIST - KNUCKLES
BACK /= np.linalg.norm(BACK)
ALONG = V(0, 1, 0) - BACK * BACK[1]
ALONG /= np.linalg.norm(ALONG)


def around(deg, reach, y):
    a = np.radians(deg)
    return V(np.cos(a) * reach, y, -np.sin(a) * reach)


# How long a gloved finger's three bones are, from the first finger to the little one, in metres.
LENGTHS = ((0.0460, 0.0280, 0.0262), (0.0495, 0.0310, 0.0276), (0.0465, 0.0295, 0.0270), (0.0350, 0.0212, 0.0212))
# How each hand holds the rim; no two do it alike. A finger is (where along the rim its knuckle stands, girth, how far round the
# rim the knuckle lies in degrees, how far the two joints stand off the rim in shares of the girth, how far the two joints and the
# tip have moved along the rim). Where the joints lie round the rim follows from the bones' lengths. The knuckles sit well behind
# the rim, so that the last joint makes the outline from the seat and the last bone lies bent across the driver's view. A thumb
# is (degrees round the rim, reach from the rim's middle, place along it, girth): it goes up beside the rim to its knuckle, which
# stands off it, bends there and comes down across the rim above the first finger. Laid along the rim it looks like a stick.
GRIPS = {
    "right": dict(
        fingers=(
            (0.0350, 0.0107, 40, 1.96, 1.86, (0.0010, 0.0000, -0.0058)),
            (0.0112, 0.0112, 50, 1.62, 1.50, (0.0006, -0.0006, -0.0030)),
            (-0.0094, 0.0107, 55, 1.52, 1.42, (0.0004, 0.0004, -0.0006)),
            (-0.0290, 0.0088, 72, 1.38, 1.20, (-0.0004, -0.0002, 0.0016)),
        ),
        thumb=(
            (286, 0.0532, -0.0050, 0.0196),
            (279, 0.0452, 0.0130, 0.0158),
            (270, 0.0398, 0.0285, 0.0118),
            (259, 0.0366, 0.0412, 0.0124),
            (231, 0.0290, 0.0468, 0.0104),
            (206, 0.0246, 0.0440, 0.0080),
        ),
    ),
    "left": dict(
        fingers=(
            (0.0328, 0.0107, 48, 1.50, 1.30, (-0.0002, -0.0020, -0.0052)),
            (0.0116, 0.0112, 50, 1.52, 1.40, (0.0006, -0.0004, -0.0030)),
            (-0.0110, 0.0107, 49, 1.82, 1.70, (-0.0014, -0.0020, -0.0020)),
            (-0.0312, 0.0088, 66, 1.46, 1.28, (-0.0010, -0.0004, 0.0022)),
        ),
        thumb=(
            (286, 0.0532, -0.0030, 0.0196),
            (278, 0.0450, 0.0140, 0.0158),
            (268, 0.0394, 0.0285, 0.0118),
            (255, 0.0360, 0.0398, 0.0124),
            (226, 0.0288, 0.0446, 0.0104),
            (201, 0.0244, 0.0412, 0.0080),
        ),
    ),
}


def beyond(at, reach, y, long):
    """The place `reach` off the rim's middle and at `y` along it that lies `long` further round from `at`."""
    before = np.hypot(at[0], at[2])
    turn = (before**2 + reach**2 - long**2 + (y - at[1]) ** 2) / (2 * before * reach)
    return around(np.degrees(np.arctan2(-at[2], at[0]) % (2 * np.pi) + np.arccos(np.clip(turn, -1, 1))), reach, y)


def bones(hand):
    """The fingers and the thumb as bones, each a list of (place, girth) from the knuckle to the tip."""
    fingers = []
    for f, (y, r, knuckle, high, low, moved) in enumerate(GRIPS[hand]["fingers"]):
        at = [around(knuckle, (0.0402, 0.0414, 0.0406, 0.0385)[f], y)]
        for reach, off, long in zip((RIM + r * high, RIM + r * low, RIM + r * 0.60), moved, LENGTHS[f], strict=True):
            at.append(beyond(at[-1], reach, y + off, long))
        # Thick at the joints, slim between them, and thinner from joint to joint.
        fingers.append(
            [
                (at[0], r * 1.16),
                (0.5 * at[0] + 0.5 * at[1], r * 0.98),
                (at[1], r * 1.05),
                (0.5 * at[1] + 0.5 * at[2], r * 0.94),
                (at[2], r * 0.94),
                (0.45 * at[2] + 0.55 * at[3], r * 0.82),
                (at[3], r * 0.64),
            ]
        )
    return fingers, [(around(turn, reach, y), girth) for turn, reach, y, girth in GRIPS[hand]["thumb"]]


FINGERS, THUMB = bones("right")


def joints():
    """What bends in this hand: (name, number of the parent or -1, pivot)."""
    out = [("Hand", -1, WRIST), ("Half", 0, WRIST), ("Cuff", 0, WRIST)]
    for name, own in (("Middle", 1), ("Index", 0), ("Ring", 2), ("Little", 3)):
        first = len(out)
        out += [(name, 0, FINGERS[own][0][0]), (name + "Outer", first, FINGERS[own][2][0]), (name + "Tip", first + 1, FINGERS[own][4][0])]
    return [*out, ("Thumb", 0, THUMB[0][0]), ("ThumbTip", len(out), THUMB[3][0])]


# How far the finger's ends keep off palm and thumb, or cloth would span between them when the hand opens.
APART = 0.0040
# How wide the cleft between two fingers is where they touch.
CLEFT = 0.0024


def apart(a, b):
    """How far two turns lie apart, in radians."""
    return abs((a - b + np.pi) % (2 * np.pi) - np.pi)


def hem(P):
    """How far down the arm the gauntlet ends there: a hem that has been pulled at for years is no circle."""
    a = np.arctan2((P - WRIST) @ FRONT, (P - WRIST) @ ACROSS)
    waves = sum(high * np.cos(k * a + turn) for k, (high, turn) in zip((1, 2, 5), SHAPE["hem"], strict=True))
    at, wide, deep = SHAPE["notch"]
    low, half, more = SHAPE["drop"]
    return END + 0.6 * (
        waves - deep * np.clip(1 - apart(a, at) / wide, 0, 1) + more * np.exp(-((apart(a, low) / half) ** 2))
    )


def cone(P, a, b, r0, r1):
    ab = b - a
    t = np.clip(((P - a) @ ab) / (ab @ ab), 0, 1)
    return np.linalg.norm(P - a - t[..., None] * ab, axis=-1) - (r0 + (r1 - r0) * t)


def bone(P, a, b, r0, r1, thin=1.0):
    """A piece of a gloved finger: like `cone`, but squarish across, as four strips of hide sewn together are, and `thin` of its
    breadth from the rim outwards."""
    far = np.linalg.norm(b - a)
    way = (b - a) / far
    off = (a + b) * V(1, 0, 1)
    off = off - way * (off @ way)
    off /= np.linalg.norm(off)
    along = (P - a) @ way
    t = np.clip(along / far, 0, 1)
    rest = P - a - (t * far)[..., None] * way
    parts = abs(rest @ off) / thin, abs(rest @ np.cross(way, off))
    across = 0.6 * np.cbrt(sum(x * x * x for x in parts)) + 0.4 * np.sqrt(sum(x * x for x in parts))
    return (np.hypot(across, along - t * far) - (r0 + (r1 - r0) * t)) * min(thin, 1)


def melt(d, e, k):
    h = np.clip(k - abs(d - e), 0, None) / k
    return np.minimum(d, e) - h * h * k / 4


def soft(a, b, x):
    t = np.clip((x - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)


# Folds laid by hand: (where along, where across, half its length, how it slants, how it bows, height, width), in millimetres.
# `back` runs across the back of the hand, where the hide is pushed up by the bent wrist. `cuff` slants round the gauntlet: along
# is millimetres past the wrist, across is degrees from the back of the hand, and the driver looks at about -40. One deep crease
# where the wrist bends, and long slack rolls beyond, as knit that has slid down makes them.
# `tension` are the folds that spread from the thumb's root: (direction in degrees, half width in radians, height).
# `hem` is (height, turn) of three waves in it; `notch` where the gauntlet is slit, how wide and how deep; `dent` where it has been
# pressed in; `drop` where a corner of it hangs lower. Turns are radians. No two gloves are worn alike, so every hand has its own;
# the left one is made as a right one too and mirrored at the end.
SHAPES = {
    "right": dict(
        back=(
            (18, 8, 20, 0.16, 0.010, 0.9, 9.0),
            (42, -6, 26, -0.20, 0.008, 1.3, 10.5),
            (50, 12, 18, 0.30, 0.010, 1.2, 3.9),
            (57, 8, 30, 0.34, 0.006, 2.4, 8.2),
            (64, -10, 22, 0.12, 0.012, 1.5, 3.9),
            (70, -4, 36, -0.22, 0.005, 3.0, 7.5),
            (80, 6, 36, 0.10, 0.004, 3.2, 7.5),
        ),
        cuff=(
            (3, -40, 210, 0.020, 0.0002, 3.4, 5.0),
            (13, -75, 95, 0.075, -0.0005, 3.2, 5.5),
            (16, 45, 80, -0.070, 0.0005, 2.8, 5.0),
            (24, -20, 120, -0.050, 0.0002, 3.4, 6.0),
            (34, -85, 85, 0.090, 0.0004, 2.6, 5.5),
            (36, 60, 90, 0.050, -0.0004, 2.8, 6.0),
            (12, 165, 80, 0.060, 0.0003, 3.2, 6.0),
            (28, 175, 95, -0.060, 0.0002, 3.0, 6.5),
        ),
        tension=((-62, 0.13, 1.4), (-93, 0.12, 2.1), (-124, 0.14, 1.8), (-158, 0.12, 1.3)),
        hem=((0.0055, 0.4), (0.0022, 1.1), (0.0009, 0.0)),
        notch=(-0.42, 0.075, 0.0085),
        dent=(-0.95, 0.42, 0.0075),
        drop=(0.35, 0.60, 0.0045),
        seed=(0.0, 0.0, 0.0),
    ),
    "left": dict(
        back=(
            (24, -4, 24, -0.18, 0.008, 1.1, 9.8),
            (38, 10, 18, 0.26, 0.010, 1.1, 3.9),
            (50, -8, 34, 0.10, 0.006, 2.6, 9.0),
            (60, 10, 22, -0.30, 0.010, 1.5, 4.2),
            (66, 2, 34, 0.24, 0.005, 2.3, 6.8),
            (77, -8, 36, -0.12, 0.005, 3.3, 8.2),
        ),
        cuff=(
            (5, -30, 200, -0.025, 0.0002, 3.2, 5.0),
            (14, -10, 85, 0.085, 0.0004, 3.0, 5.0),
            (17, -100, 75, -0.080, -0.0005, 3.0, 5.5),
            (27, -45, 120, 0.045, -0.0002, 3.6, 6.0),
            (37, 10, 80, -0.090, 0.0004, 2.6, 5.5),
            (39, -110, 70, 0.060, 0.0004, 2.4, 5.0),
            (14, 130, 85, -0.060, 0.0003, 3.2, 6.0),
            (30, 160, 95, 0.060, 0.0002, 3.0, 6.5),
        ),
        tension=((-74, 0.12, 1.9), (-108, 0.15, 1.6), (-136, 0.11, 2.0), (-170, 0.13, 1.2)),
        hem=((0.0040, 2.1), (0.0030, 2.6), (0.0011, 1.7)),
        notch=(-1.75, 0.075, 0.0080),
        dent=(-0.35, 0.36, 0.0085),
        drop=(-1.05, 0.55, 0.0045),
        seed=(0.31, 0.17, 0.53),
    ),
}
SHAPE = SHAPES["right"]


def wear(hand):
    """Everything below makes this hand's glove from here on."""
    global SHAPE, FINGERS, THUMB
    SHAPE = SHAPES[hand]
    FINGERS, THUMB = bones(hand)


def fold(s, u, one):
    """A ridge with one steep flank and a shallow trough beside it, thinning out to its ends."""
    at, mid, half, slant, bow, height, width = one
    x = u - mid
    d = (s - at - slant * x - bow * x * x) / width
    ends = np.clip(1 - (x / half) ** 2, 0, None)
    return height * ends * (np.exp(-np.where(d > 0, d * d * 2.6, d * d * 0.9)) - 0.55 * np.exp(-((d - 1.35) ** 2) * 2.2))


rng = np.random.default_rng(12)
LATTICE = rng.random((32, 32, 32)) * 2 - 1


def wander(P, size):
    """Smooth noise from -1 to 1 with lumps of about `size` metres."""
    q = (P + SHAPE["seed"]) / size + 7.3
    c = np.floor(q).astype(int)
    w = q - c
    w = w * w * (3 - 2 * w)
    o = 0
    for i in range(8):
        k = np.array([i & 1, i >> 1 & 1, i >> 2])
        t = (c + k) & 31
        o = o + LATTICE[t[..., 0], t[..., 1], t[..., 2]] * np.prod(np.where(k, w, 1 - w), -1)
    return o


def tension(P):
    """Long low folds that the bent thumb draws over the back of the hand, spreading out from its root. Millimetres."""
    away = P - THUMB[1][0]
    a, b = away @ BACK, away @ ALONG
    turn = np.arctan2(b, a) + 0.12 * wander(P + 1.7, 0.030)
    far = np.hypot(a, b)
    return (
        sum(high * np.exp(-((apart(turn, np.radians(at)) / wide) ** 2)) for at, wide, high in SHAPE["tension"])
        * soft(0.008, 0.022, far)
        * soft(0.060, 0.034, far)
    )


def tendons(P):
    """The four low ridges that run from the knuckles to the wrist. Millimetres."""
    s, u = (P - KNUCKLES) @ BACK, (P - KNUCKLES) @ ALONG
    share = np.clip(s / np.linalg.norm(WRIST - KNUCKLES), 0, 1)
    out = 0
    for f, finger in enumerate(FINGERS):
        at = (finger[0][0] - KNUCKLES) @ ALONG * (1 - share) + (1.5 - f) * 0.0100 * share
        out = out + np.exp(-(((u - at) / 0.0046) ** 2))
    return 1.5 * (out - 0.5) * soft(0.001, 0.010, s) * soft(0.078, 0.040, s)


def folds(P):
    """How far the cloth stands off its smooth shape, in metres."""
    down = (P - WRIST) @ ARM * 1000
    s, u = (P - KNUCKLES) @ BACK * 1000, (P - KNUCKLES) @ ALONG * 1000
    # A strap holds it at the wrist and flattens what it crosses.
    strap = soft(-2, 1, down) * soft(14, 11, down)
    # No fold is as straight as it was laid, nor as high all along.
    drift, swell = 4.5 * wander(P, 0.021) + 1.8 * wander(P + 0.5, 0.009), 1 + 0.55 * wander(P + 0.3, 0.017)
    s, down_, down = s + drift, down, down + drift
    outer = 0.62 * soft(0.016, 0.030, P[..., 0]) * soft(8, -10, down_) * soft(4, 14, s)
    h = 0.55 * sum(fold(s, u, one) for one in SHAPE["back"]) * outer + (tension(P) + tendons(P)) * outer
    turn = np.degrees(np.arctan2(-((P - WRIST) @ FRONT), (P - WRIST) @ ACROSS)) - 90
    cuff = soft(-20, 0, down_) * soft(END * 1000 + 2, END * 1000 - 11, down_) * (1 - 0.35 * soft(15, 45, down_)) * (1 - 0.80 * strap)
    h = (
        h * swell
        + cuff
        * (
            0.72 * swell * sum(fold(down, (turn - one[1] + 180) % 360 - 180 + one[1], one) for one in SHAPE["cuff"])
            + 1.5 * wander(P + 0.7, 0.045)
            + 0.35 * wander(P + 0.9, 0.012)
        )
        + outer * 0.45 * wander(P + 0.2, 0.013)
    )
    # Two small pleats where a finger is bent, over its middle joint and its last.
    for finger in FINGERS:
        for joint, height in ((2, 0.95), (4, 0.65)):
            a, b, c = finger[joint - 1][0], finger[joint][0], finger[joint + 1][0]
            way = (c - a) / np.linalg.norm(c - a)
            x, off = (P - b) @ way * 1000, np.linalg.norm(P - b, axis=-1)
            outside = soft(-0.002, 0.006, (P - b) @ (b * V(1, 0, 1)) / np.hypot(b[0], b[2]))
            h = (
                h
                + height * np.cos((x + 0.25 * drift) * 1.30) * np.exp(-((x / 4.5) ** 2)) * soft(0.019, 0.012, off) * outside
            )
    knuckle = THUMB[3][0]
    way = (THUMB[4][0] - THUMB[2][0]) / np.linalg.norm(THUMB[4][0] - THUMB[2][0])
    x, off = (P - knuckle) @ way * 1000, np.linalg.norm(P - knuckle, axis=-1)
    # The thumb's folds are few and uneven, or it reads as a hose: the hide is pushed up over the knuckle, and bunched inside the bend.
    inside = soft(0.004, -0.006, (P - knuckle) @ (knuckle * V(1, 0, 1)) / np.hypot(knuckle[0], knuckle[2]))
    h = h + (0.55 + 0.45 * wander(P + 0.6, 0.010) + 0.5 * inside) * np.cos((x + 0.8 * drift) * 1.05) * np.exp(-((x / 6.0) ** 2)) * soft(0.021, 0.013, off)
    return (h * (1 - 0.6 * strap) + 1.3 * strap + loose(P, down_)) / 1000


def loose(P, down):
    """The hide is a size too large: big soft folds before the strap and round the thumb's root, and no edge runs even. Millimetres."""

    def slack(axis, stretch, size, seed):
        # Broad backs that run across `axis`, with narrow valleys between them.
        Q = P + seed
        Q = Q + ((Q @ axis) * (stretch - 1))[..., None] * axis
        return 1 - 2.2 * np.exp(-((wander(Q, size) / 0.24) ** 2))

    off_rim = soft(0.0175, 0.0270, np.hypot(P[..., 0], P[..., 2]))
    wrist = soft(-50, -24, down) * soft(0, -7, down)
    root, on = THUMB[1][0], THUMB[2][0] - THUMB[0][0]
    ball = soft(0.036, 0.014, np.linalg.norm(P - 0.6 * root - 0.4 * WRIST, axis=-1)) * soft(2, -8, down)
    back = soft(8, -10, down) * soft(-0.012, 0.012, (P - KNUCKLES) @ BACK)
    return off_rim * (
        0.70 * wrist * slack(ARM, 2.0, 0.034, 0.2)
        + 0.95 * ball * slack(on / np.linalg.norm(on), 2.2, 0.030, 0.7)
        + 1.15 * back * wander(P + 1.1, 0.026)
    )


def creases(P):
    """The small creases of the hide, too fine for the mesh: sharp and deep where it bends, in metres, never above 0."""
    down = (P - WRIST) @ ARM
    root = THUMB[1][0]
    way = (THUMB[3][0] - THUMB[0][0]) / np.linalg.norm(THUMB[3][0] - THUMB[0][0])
    out = 0

    def lines(axis, stretch, size, width, deep, where):
        # Noise that is drawn long across `axis`; its zeros are lines, and a second noise breaks them into pieces.
        nonlocal out
        Q = P + ((P @ axis) * (stretch - 1))[..., None] * axis
        Q = Q + 0.004 * wander(P + 0.4, 0.016)[..., None] * axis * stretch
        whole = soft(-0.12, 0.45, wander(P + size, 0.013)) * (0.75 + 0.45 * wander(P + 2 * size, 0.007))
        out = out - deep * where * whole * np.exp(-abs(wander(Q, size)) / width)

    wrist = soft(-0.040, -0.012, down) * soft(0.040, 0.016, down)
    lines(ARM, 4.5, 0.020, 0.105, 0.00074, wrist)
    lines(ARM, 4.0, 0.0125, 0.110, 0.00036, 0.30 + 0.70 * wrist)
    lines(ARM * 0.86 + ACROSS * 0.5, 3.4, 0.026, 0.068, 0.00066, soft(0.020, 0.040, down) * soft(0.105, 0.080, down))
    lines(way, 3.6, 0.015, 0.120, 0.00070, soft(0.034, 0.018, np.linalg.norm(P - root, axis=-1)))
    lines(BACK, 3.2, 0.017, 0.095, 0.00048, soft(-0.010, -0.030, down))
    # The hide of the thumb is pushed together over its joint into a few lines. Many and fine ones break into streaks as the hand
    # flies to the lever.
    joint = THUMB[3][0]
    bend = (THUMB[4][0] - THUMB[2][0]) / np.linalg.norm(THUMB[4][0] - THUMB[2][0])
    lines(bend, 2.5, 0.018, 0.130, 0.00056, soft(0.024, 0.012, np.linalg.norm(P - joint, axis=-1)))
    return out


def pressed(P, N, F):
    """The places and directions of a painted glove as the held rim presses them. The folds of its hand sink by half: soft hide drawn
    tight round a rim has few that stand up. What lies on the rim gives way: it is flat there, a little broader beside it, and the
    rim lies in it as deep as in a cushion. The box round the glove stays, as the engine hangs the mesh by its middle."""
    hand = soft(-0.004, -0.018, (P - WRIST) @ ARM)
    low, high = P.min(0), P.max(0)
    hand = hand * soft(0.0, 0.004, np.minimum(P - low, high - P).min(1))
    out = P - N * (0.50 * np.clip(folds(P), -0.0005, None) * hand)[:, None]
    # Places that a seam of the pictures parts are one place here.
    _, first, spot = np.unique(np.round(P, 6), axis=0, return_index=True, return_inverse=True)
    spot = spot.ravel()
    # The hide over the ball of the thumb is not blown up: the roll there is drawn flat into what lies round it.
    ends = spot[np.concatenate([F[:, [0, 1]], F[:, [1, 2]], F[:, [2, 0]]])]
    ends = np.unique(np.sort(ends, 1), axis=0)
    ends = np.concatenate([ends, ends[:, ::-1]])
    many = np.bincount(ends[:, 0], minlength=len(first))[:, None]
    ball = (soft(0.036, 0.016, np.linalg.norm(P - 0.5 * (THUMB[0][0] + THUMB[1][0]), axis=-1)) * hand)[first][:, None]
    drawn = out[first]
    for _ in range(14):
        round_ = np.stack([np.bincount(ends[:, 0], drawn[ends[:, 1], k], len(first)) for k in range(3)], 1) / many
        drawn = drawn + 0.6 * ball * (round_ - drawn)
    out = drawn[spot]
    # Each finger and the thumb spreads to its sides where it lies on the rim.
    best, side = np.full(len(P), 9.0), np.zeros_like(P)
    for one in (*FINGERS, THUMB[2:]):
        for (a, r0), (b, r1) in itertools.pairwise(one):
            way = (b - a) / np.linalg.norm(b - a)
            across = np.cross(way, (a + b) * V(1, 0, 1))
            across /= np.linalg.norm(across)
            near = cone(P, a, b, r0, r1)
            mine = near < best
            best[mine] = near[mine]
            side[mine] = (((P - a) @ across)[:, None] * across)[mine]
    off = np.hypot(P[:, 0], P[:, 2]) - RIM
    out = out + side * (0.18 * soft(0.019, 0.006, off) * soft(0.006, 0.002, best) * hand)[:, None]
    reach = np.hypot(out[:, 0], out[:, 2])
    give = (0.27 * np.clip(reach - RIM, 0, None) * soft(0.024, 0.006, off) + 0.0013 * soft(0.010, 0.002, off)) * hand
    out = out - out * V(1, 0, 1) * (give / reach)[:, None]

    # The directions turn as far as the skin did; what the finer mesh has left in them stays.
    def faces(at):
        flat = np.cross(at[F[:, 1]] - at[F[:, 0]], at[F[:, 2]] - at[F[:, 0]])
        total = np.zeros((len(first), 3))
        for k in range(3):
            np.add.at(total, spot[F[:, k]], flat)
        return (total / np.maximum(np.linalg.norm(total, axis=1, keepdims=True), 1e-12))[spot]

    was, now = faces(P), faces(out)
    turned = N + (now - was) * np.sign((was * N).sum(1))[:, None]
    return out, turned / np.linalg.norm(turned, axis=1, keepdims=True)


def palm(P):
    """The hand without its fingers and its thumb: one bone to a finger, the palm, and the skin at the thumb's root."""
    hand = None
    for f, finger in enumerate(FINGERS):
        root, girth = finger[0]
        # Four ridges run from the knuckles to the wrist, with shallow valleys between them.
        e = cone(P, root + V(0.001, 0, 0.002), WRIST + V(-0.002, (1.5 - f) * 0.0090 + 0.004, -0.014), girth * 1.02, 0.0185)
        e = melt(e, cone(P, root + V(0.0015, 0, -0.001), root + V(0.0015, 0, 0.003), girth * 1.10, girth * 1.06), 0.006)
        hand = e if hand is None else melt(hand, e, 0.0055)
    # The outer edge of the hand stands out from the wrist.
    e = cone(P, V(0.024, -0.024, 0.014), V(0.027, -0.031, 0.044), 0.0160, 0.0172)
    hand = melt(hand, e, 0.012)
    e = cone(P, V(0.027, 0.018, 0.022), V(0.026, -0.030, 0.036), 0.0170, 0.0190)
    hand = melt(hand, e, 0.012)
    # The skin between the thumb and the first finger, a wide shelf that the rim comes out of.
    e = cone(P, V(0.013, 0.016, 0.040), V(0.031, 0.028, 0.012), 0.0118, 0.0112)
    return melt(hand, e, 0.014)


def field(P):
    def add(d, e, k):
        return e if d is None else melt(d, e, k)

    thumb = None
    for k, ((a, r0), (b, r1)) in enumerate(itertools.pairwise(THUMB)):
        thumb = add(thumb, cone(P, a, b, r0, r1) if k < 2 else bone(P, a, b, r0, r1, (1.0, 0.96, 0.86)[k - 2]), 0.005 if k < 2 else 0.0075)
    hand = melt(palm(P), thumb, 0.006)
    rest, whole, cuts = hand, [], []

    def between(a, b, wide):
        """Above 0 in a cut half way between two skins, but only where both are near."""
        return np.minimum(0.5 * (wide - abs(a - b)), 0.004 - np.maximum(a, b))

    # Far from the webs a finger has its own skin, or it would tear as soon as it bends more than the next one.
    free = soft(0.024, 0.016, P[..., 0]) - 1
    for finger in FINGERS:
        near = far = None
        for k, ((a, r0), (b, r1)) in enumerate(itertools.pairwise(finger)):
            e = bone(P, a, b, r0, r1, (1.0, 1.0, 0.98, 0.95, 0.92, 0.86)[k])
            if k < 3:
                near = add(near, e, 0.0025)
            else:
                far = add(far, e, 0.0025)
        # A cut half way between two skins: from thumb and palm to the finger's end, and to the finger before.
        cuts.append(np.minimum(between(far, rest, APART), near - 0.002))
        one = melt(near, -melt(-far, rest - APART, 0.0040), 0.0035)
        if whole:
            cuts.append(np.minimum(between(one, whole[-1], CLEFT) + free, rest - 0.001))
        whole.append(one)
    for one in whole:
        # Over the knuckles the hide spans from finger to finger.
        hand = melt(hand, one, 0.0022 + 0.0034 * soft(0.016, 0.030, P[..., 0]))
    down = (P - WRIST) @ ARM
    x, z = (P - WRIST) @ ACROSS, (P - WRIST) @ FRONT
    s = np.clip((down - 0.004) / (END - 0.002), 0, 1)
    # Snug at the wrist, then slack knit that closes on the sleeve: a cuff that stands open looks cut off.
    r = 0.0262 + 0.0112 * soft(-0.15, 1.05, s) + 0.0022 * np.sin(np.pi * s) - 0.0150 * np.clip((0.004 - down) / 0.030, 0, 1) ** 1.6
    at, wide, deep = SHAPE["dent"]
    r = r - 0.6 * deep * np.exp(-((apart(np.arctan2(z, x), at) / wide) ** 2)) * soft(0.35, 1.0, s)
    e = np.sqrt((x / 1.08) ** 2 + (z / 0.98) ** 2) - r
    e = np.maximum(e, -down - 0.024)
    d = melt(hand, e, 0.017) - folds(P)
    # The cuts come after the folds, which would fill them again.
    d = np.maximum(d, np.max(cuts, 0))
    # nothing goes into the rim
    return np.maximum(d, RIM + 0.0005 - np.hypot(P[..., 0], P[..., 2]))


def mesh(step):
    lo = np.minimum(V(-0.065, -0.075, -0.070), WRIST + ARM * (END + 0.03) - 0.075)
    hi = np.maximum(V(0.095, 0.095, 0.13), WRIST + ARM * (END + 0.03) + 0.075)
    ax = [np.arange(a, b, step) for a, b in zip(lo, hi)]
    # Only the cells near the skin are worked out finely; what a cell of 6 steps says of the rest is enough.
    big = 6
    ax = [a[: len(a) // big * big] for a in ax]
    middle = [a.reshape(-1, big).mean(1) for a in ax]
    rough = field(np.stack(np.meshgrid(*middle, indexing="ij"), -1))
    d = np.repeat(np.repeat(np.repeat(rough, big, 0), big, 1), big, 2)
    near = np.argwhere(abs(rough) < step * big * 1.3 + 0.004)
    inside = np.stack(np.meshgrid(*[np.arange(big)] * 3, indexing="ij"), -1).reshape(-1, 3)
    for some in np.array_split(near, len(near) // 2000 + 1):
        at = (some[:, None] * big + inside).reshape(-1, 3)
        d[tuple(at.T)] = field(np.stack([ax[k][at[:, k]] for k in range(3)], -1))
    v, f, _, _ = measure.marching_cubes(d, 0, spacing=(step,) * 3)
    v, f = v + lo, f[:, ::-1]
    f = f[((v - WRIST) @ ARM - hem(v))[f].max(1) < 0]
    # Only the piece the hand is of: no crumbs.
    label = np.arange(len(v))
    while True:
        low = label.copy()
        for a, b in ((0, 1), (1, 2), (2, 0)):
            np.minimum.at(low, f[:, a], label[f[:, b]])
            np.minimum.at(low, f[:, b], label[f[:, a]])
        low = low[low]
        if (low == label).all():
            break
        label = low
    f = f[label[f[:, 0]] == np.bincount(label[f[:, 0]]).argmax()]
    u, inv = np.unique(f, return_inverse=True)
    v, f = v[u], inv.reshape(-1, 3)
    # The grid's steps show on steep folds: a little smoothing that keeps the size.
    a, b = np.concatenate([f, f[:, ::-1]]).ravel(), np.concatenate([np.roll(f, 1, 1), np.roll(f[:, ::-1], 1, 1)]).ravel()
    many = np.bincount(a, minlength=len(v))[:, None]
    for share in (0.5, -0.53) * 4:
        v = v + share * (np.stack([np.bincount(a, v[b, k], len(v)) for k in range(3)], 1) / many - v)
    e = np.sort(np.concatenate([f[:, [0, 1]], f[:, [1, 2]], f[:, [2, 0]]]), 1)
    k, c = np.unique(e, axis=0, return_counts=True)
    b = np.unique(k[c == 1])
    b = b[((v[b] - WRIST) @ ARM) > END * 0.7]
    v[b] += ARM * (hem(v[b]) - (v[b] - WRIST) @ ARM)[:, None]
    return v, f


if __name__ == "__main__":
    wear(sys.argv[1])
    v, f = mesh(float(sys.argv[3]) if len(sys.argv) > 3 else 0.0012)
    np.savez(sys.argv[2], v=v, f=f)
    print(len(v), len(f))
