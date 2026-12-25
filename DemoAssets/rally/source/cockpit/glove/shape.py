"""The gloves closed round the rim: four fingers, the thumb over them, the back of the hand and a loose gauntlet.

    uv run shape.py right|left <shape.npz> [step in metres]     one glove, from round cones melted together and folds laid on them
    blender.sh finish.py <shape.npz> <low.npz>       hem, fewer triangles, places in the pictures (DemoAssets/tools)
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
END = 0.070
# The folds of the gauntlet are laid for one of 108 mm.
SHORT = END / 0.108
ACROSS = V(0, 1, 0) - ARM * ARM[1]
ACROSS /= np.linalg.norm(ACROSS)
FRONT = np.cross(ACROSS, ARM)
# The back of the hand: from the knuckles to the wrist.
KNUCKLES = V(0.036, 0.002, -0.006)
BACK = WRIST - KNUCKLES
BACK /= np.linalg.norm(BACK)
ALONG = V(0, 1, 0) - BACK * BACK[1]
ALONG /= np.linalg.norm(ALONG)


def around(deg, reach, y):
    a = np.radians(deg)
    return V(np.cos(a) * reach, y, -np.sin(a) * reach)


# How each hand holds the rim; no two do it alike. A finger is (where along the rim its knuckle stands, girth, how far it spreads from
# its neighbours, how far round the two joints and the tip lie in degrees, how far the joints stand off the rim in shares of the
# girth, how far the tip leans along the rim): three straight bones with a corner between them. The fingers come round to the
# inside of the wheel and on towards the driver, so that from the seat the last joint lies across the rim. If they end before that he
# looks at the round tips, a string of beads; if they end behind the rim, at a mitten. The right thumb lies up along the rim, the left
# one is hooked round it.
GRIPS = {
    "right": dict(
        fingers=(
            (0.0325, 0.0112, 0.0030, 66, 142, 218, 1.30, 1.16, -0.0044),
            (0.0112, 0.0116, 0.0006, 73, 152, 246, 1.34, 1.20, -0.0020),
            (-0.0104, 0.0113, -0.0004, 69, 146, 237, 1.38, 1.24, 0.0022),
            (-0.0304, 0.0101, -0.0006, 76, 150, 226, 1.38, 1.22, 0.0056),
        ),
        thumb=(
            ((0.0150, -0.0040, 0.0500), 0.0185),
            ((0.0065, 0.0130, 0.0440), 0.0158),
            ((-0.0020, 0.0300, 0.0345), 0.0128),
            ((-0.0050, 0.0440, 0.0265), 0.0123),
            ((-0.0065, 0.0610, 0.0228), 0.0093),
        ),
    ),
    "left": dict(
        fingers=(
            (0.0350, 0.0112, 0.0090, 62, 130, 196, 1.40, 1.16, -0.0010),
            (0.0120, 0.0116, 0.0016, 74, 150, 240, 1.34, 1.20, -0.0040),
            (-0.0104, 0.0113, -0.0006, 70, 144, 249, 1.40, 1.24, -0.0006),
            (-0.0318, 0.0101, -0.0030, 66, 138, 222, 1.46, 1.28, 0.0040),
        ),
        thumb=(
            ((0.0150, -0.0020, 0.0500), 0.0185),
            ((0.0050, 0.0150, 0.0430), 0.0160),
            ((-0.0080, 0.0270, 0.0325), 0.0122),
            ((-0.0195, 0.0300, 0.0200), 0.0114),
            ((-0.0245, 0.0265, -0.0030), 0.0080),
        ),
    ),
}


def bones(hand):
    """The fingers and the thumb as round cones, each a list of (place, girth) from the knuckle to the tip."""
    fingers = []
    for f, (y, r, out, first, second, tip, high, low, lean) in enumerate(GRIPS[hand]["fingers"]):
        at = [
            around(3 + 2 * f, (0.0396, 0.0408, 0.0400, 0.0388)[f], y),
            around(first, RIM + r * high, y + out * 0.9),
            around(second, RIM + r * low, y + out * 0.8 + lean * 0.4),
            around(tip, RIM + r * 0.62, y + out * 0.4 + lean),
        ]
        fingers.append(
            [
                (at[0], r * 1.16),
                (0.5 * at[0] + 0.5 * at[1], r * 0.99),
                (at[1], r * 1.08),
                (0.5 * at[1] + 0.5 * at[2], r * 0.93),
                (at[2], r * 1.02),
                # The last joint is pressed on the rim, side against side, and its end sinks into the leather: no round tip looks up.
                (0.45 * at[2] + 0.55 * at[3], r * 1.02),
                (at[3], r * 0.80),
            ]
        )
    return fingers, [(V(*p), r) for p, r in GRIPS[hand]["thumb"]]


FINGERS, THUMB = bones("right")
# How far the finger's ends keep off palm and thumb, or cloth would span between them when the hand opens.
APART = 0.0050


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


def melt(d, e, k):
    h = np.clip(k - abs(d - e), 0, None) / k
    return np.minimum(d, e) - h * h * k / 4


def soft(a, b, x):
    t = np.clip((x - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)


# Folds laid by hand: (where along, where across, half its length, how it slants, how it bows, height, width), in millimetres.
# `back` runs across the back of the hand, where the hide is pushed up by the bent wrist. `cuff` slants round the gauntlet: along
# is millimetres past the wrist, across is degrees from the back of the hand, and the driver looks at about -40. One deep crease
# where the wrist bends, a few long slack folds beyond, and small hard ones between them.
# `hem` is (height, turn) of three waves in it; `notch` where the gauntlet is slit, how wide and how deep; `dent` where it has been
# pressed in; `drop` where a corner of it hangs lower. Turns are radians. No two gloves are worn alike, so every hand has its own;
# the left one is made as a right one too and mirrored at the end.
SHAPES = {
    "right": dict(
        back=(
            (18, 8, 20, 0.16, 0.010, 0.9, 6.0),
            (42, -6, 26, -0.20, 0.008, 1.3, 7.0),
            (50, 12, 18, 0.30, 0.010, 1.2, 2.6),
            (57, 8, 30, 0.34, 0.006, 2.4, 5.5),
            (64, -10, 22, 0.12, 0.012, 1.5, 2.6),
            (70, -4, 36, -0.22, 0.005, 3.0, 5.0),
            (80, 6, 36, 0.10, 0.004, 3.2, 5.0),
        ),
        cuff=(
            (13, -40, 230, 0.03, 0.0004, 5.2, 7.0),
            (21, -70, 34, 0.16, 0.0030, 2.0, 3.0),
            (24, -12, 40, -0.12, 0.0020, 2.2, 3.2),
            (30, -62, 52, -0.10, -0.0022, -5.0, 9.0),
            (37, -8, 58, 0.34, 0.0016, 4.2, 7.5),
            (43, -58, 30, 0.30, 0.0040, 1.8, 3.0),
            (52, -70, 60, -0.26, 0.0012, 3.6, 8.0),
            (57, -28, 26, 0.22, 0.0040, 1.6, 3.0),
            (34, 70, 62, 0.24, 0.0020, 4.0, 9.0),
            (31, 170, 60, -0.18, 0.0012, 3.6, 9.0),
            (66, 20, 52, 0.40, 0.0018, 2.6, 9.0),
            (76, -46, 24, -0.34, 0.0050, 1.5, 3.4),
            (62, 130, 55, 0.24, 0.0010, 2.6, 12.0),
        ),
        hem=((0.0055, 0.4), (0.0022, 1.1), (0.0009, 0.0)),
        notch=(-0.42, 0.075, 0.0085),
        dent=(-0.95, 0.42, 0.0075),
        drop=(0.35, 0.60, 0.0045),
        seed=(0.0, 0.0, 0.0),
    ),
    "left": dict(
        back=(
            (24, -4, 24, -0.18, 0.008, 1.1, 6.5),
            (38, 10, 18, 0.26, 0.010, 1.1, 2.6),
            (50, -8, 34, 0.10, 0.006, 2.6, 6.0),
            (60, 10, 22, -0.30, 0.010, 1.5, 2.8),
            (66, 2, 34, 0.24, 0.005, 2.3, 4.5),
            (77, -8, 36, -0.12, 0.005, 3.3, 5.5),
        ),
        cuff=(
            (9, -30, 220, -0.04, 0.0003, 4.6, 6.5),
            (18, -20, 36, 0.20, 0.0030, 2.4, 3.2),
            (22, -66, 46, -0.20, -0.0016, -4.0, 8.0),
            (28, -44, 74, 0.16, 0.0010, 4.8, 7.0),
            (38, 6, 32, -0.28, 0.0030, 2.0, 3.2),
            (44, -84, 44, 0.30, 0.0016, 3.4, 6.5),
            (50, -24, 40, -0.36, 0.0022, 3.0, 5.5),
            (60, -62, 24, 0.10, 0.0050, 1.5, 3.0),
            (40, 96, 66, -0.20, 0.0016, 4.2, 9.0),
            (27, -170, 58, 0.20, 0.0012, 3.4, 9.0),
            (72, -8, 44, 0.24, 0.0024, 2.0, 5.0),
            (64, 150, 55, -0.24, 0.0010, 2.6, 12.0),
        ),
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


def folds(P):
    """How far the cloth stands off its smooth shape, in metres."""
    down = (P - WRIST) @ ARM * 1000
    s, u = (P - KNUCKLES) @ BACK * 1000, (P - KNUCKLES) @ ALONG * 1000
    # No fold is as straight as it was laid, nor as high all along.
    drift, swell = 4.5 * wander(P, 0.021) + 1.8 * wander(P + 0.5, 0.009), 1 + 0.55 * wander(P + 0.3, 0.017)
    s, down_, down = s + drift, down, down + drift
    # A strap holds it at the wrist and flattens what it crosses.
    strap = soft(-3, 0, down_) * soft(13, 10, down_)
    outer = 0.62 * soft(0.016, 0.030, P[..., 0]) * soft(8, -10, down_) * soft(4, 14, s)
    h = sum(fold(s, u, one) for one in SHAPE["back"]) * outer
    turn = np.degrees(np.arctan2(-((P - WRIST) @ FRONT), (P - WRIST) @ ACROSS)) - 90
    cuff = soft(-22, 0, down_) * soft(106, 88, down_ / SHORT) * (1 - 0.75 * strap)
    h = (
        h * swell
        + cuff
        * (
            0.72 * swell * sum(fold(down / SHORT, (turn - one[1] + 180) % 360 - 180 + one[1], one) for one in SHAPE["cuff"])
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
    a, b = THUMB[1][0], THUMB[3][0]
    way = (b - a) / np.linalg.norm(b - a)
    x, off = (P - THUMB[2][0]) @ way * 1000, np.linalg.norm(P - THUMB[2][0], axis=-1)
    # The thumb's folds are few and uneven, or it reads as a hose.
    h = h + (0.34 + 0.30 * wander(P + 0.6, 0.010)) * np.cos((x + 1.1 * drift) * 0.80) * np.exp(-((x / 6.0) ** 2)) * soft(0.021, 0.013, off)
    return (h + 1.1 * strap + loose(P, down_)) / 1000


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
        1.45 * wrist * slack(ARM, 2.0, 0.034, 0.2)
        + 1.15 * ball * slack(on / np.linalg.norm(on), 2.2, 0.030, 0.7)
        + 1.30 * back * wander(P + 1.1, 0.026)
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
        whole = soft(-0.15, 0.35, wander(P + size, 0.013))
        out = out - deep * where * whole * np.exp(-abs(wander(Q, size)) / width)

    wrist = soft(-0.040, -0.012, down) * soft(0.040, 0.016, down)
    lines(ARM, 4.5, 0.020, 0.090, 0.00080, wrist)
    lines(ARM, 4.0, 0.0125, 0.110, 0.00036, 0.30 + 0.70 * wrist)
    lines(ARM * 0.86 + ACROSS * 0.5, 3.4, 0.026, 0.068, 0.00066, soft(0.020, 0.040, down) * soft(0.105, 0.080, down))
    lines(way, 3.6, 0.015, 0.110, 0.00076, soft(0.034, 0.018, np.linalg.norm(P - root, axis=-1)))
    lines(BACK, 3.2, 0.017, 0.085, 0.00048, soft(-0.010, -0.030, down))
    # The hide of the thumb is pushed together over its joint into a few lines. Many and fine ones break into streaks as the hand
    # flies to the lever.
    joint = THUMB[2][0]
    bend = (THUMB[4][0] - THUMB[1][0]) / np.linalg.norm(THUMB[4][0] - THUMB[1][0])
    lines(bend, 2.5, 0.016, 0.115, 0.00060, soft(0.024, 0.012, np.linalg.norm(P - joint, axis=-1)))
    return out


def field(P):
    hand = None

    def add(d, e, k):
        return e if d is None else melt(d, e, k)

    # The back of the hand and the palm, one bone to a finger.
    for f, finger in enumerate(FINGERS):
        root, girth = finger[0]
        e = cone(P, root + V(-0.003, 0, 0.004), WRIST + V(-0.001, (1.5 - f) * 0.0130 + 0.004, -0.010), girth * 1.08, 0.0240)
        hand = add(hand, e, 0.012)
    e = cone(P, V(0.027, 0.018, 0.022), V(0.026, -0.030, 0.036), 0.0170, 0.0190)
    hand = melt(hand, e, 0.012)
    # The skin between the thumb and the first finger, a wide shelf that the rim comes out of.
    e = cone(P, V(0.013, 0.016, 0.040), V(0.031, 0.028, 0.012), 0.0118, 0.0112)
    hand = melt(hand, e, 0.014)
    thumb = None
    for (a, r0), (b, r1) in itertools.pairwise(THUMB):
        thumb = add(thumb, cone(P, a, b, r0, r1), 0.005)
    hand = melt(hand, thumb, 0.009)
    palm = hand
    for finger in FINGERS:
        near = far = None
        for k, ((a, r0), (b, r1)) in enumerate(itertools.pairwise(finger)):
            e = cone(P, a, b, r0, r1)
            if k < 3:
                near = add(near, e, 0.0035)
            else:
                far = add(far, e, 0.0035)
        one = melt(near, np.maximum(far, APART - palm), 0.0035)
        # Over the knuckles the hide spans from finger to finger, further out they only touch, with a sharp line between them.
        hand = melt(hand, one, 0.0022 + 0.0034 * soft(0.004, 0.026, P[..., 0]))
    down = (P - WRIST) @ ARM
    x, z = (P - WRIST) @ ACROSS, (P - WRIST) @ FRONT
    s = np.clip((down - 0.004) / (END - 0.002), 0, 1)
    # Snug at the wrist, then a short stiff funnel that the sleeve just goes into.
    r = 0.0315 + 0.0175 * s**0.9 - 0.0130 * np.clip((0.004 - down) / 0.034, 0, 1) ** 1.6
    at, wide, deep = SHAPE["dent"]
    r = r - 0.6 * deep * np.exp(-((apart(np.arctan2(z, x), at) / wide) ** 2)) * soft(0.35, 1.0, s)
    e = np.sqrt((x / 1.14) ** 2 + (z / 0.94) ** 2) - r
    e = np.maximum(e, -down - 0.030)
    d = melt(hand, e, 0.018) - folds(P)
    # nothing goes into the rim
    return np.maximum(d, RIM + 0.0005 - np.hypot(P[..., 0], P[..., 2]))


def mesh(step):
    lo = np.minimum(V(-0.065, -0.075, -0.070), WRIST + ARM * (END + 0.03) - 0.075)
    hi = np.maximum(V(0.095, 0.075, 0.13), WRIST + ARM * (END + 0.03) + 0.075)
    ax = [np.arange(a, b, step) for a, b in zip(lo, hi)]
    P = np.stack(np.meshgrid(*ax, indexing="ij"), -1)
    d = np.concatenate([field(p) for p in np.array_split(P, 24)])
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
