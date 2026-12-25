"""The right glove closed round the rim: four fingers, the thumb over them, the back of the hand and a loose gauntlet.

    uv run shape.py <shape.npz> [step in metres]     the glove, from round cones melted together and folds laid on them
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
END = 0.128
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


# Every finger by its joints, from the knuckle to the tip, each (place, girth). The first one lies stretched along the rim, away
# from the others.
FINGERS = []
for f, (y, r, out) in enumerate(
    ((0.0362, 0.0120, 0.0140), (0.0122, 0.0117, 0.0020), (-0.0114, 0.0114, -0.0010), (-0.0336, 0.0104, -0.0040))
):
    short = (1.0, 1.02, 0.98, 0.90)[f]
    off = RIM + r - 0.0006
    # The first finger lies flat on the rim: no light may show between them.
    bow = 0.45 if f == 0 else 0.80
    FINGERS.append(
        [
            (around(3 + 2 * f, (0.0372, 0.0382, 0.0374, 0.0366)[f], y), r * 1.12),
            (around(40 * short, off + 0.0105 * bow, y + out * 0.6), r * 0.98),
            (around(78 * short, off + 0.0085 * bow, y + out), r * 1.09),
            (around(112 * short, off + 0.0030 * bow, y + out * 0.90), r * 0.93),
            (around(144 * short, off + 0.0020, y + out * 0.7), r * 0.97),
            (around(174 * short, off - 0.0008, y + out * 0.5), r * 0.88),
            (around(198 * short, off - 0.0012, y + out * 0.4), r * 0.86),
        ]
    )
THUMB = [
    (V(0.0150, -0.0020, 0.0500), 0.0190),
    (V(0.0050, 0.0130, 0.0425), 0.0165),
    (V(-0.0100, 0.0240, 0.0370), 0.0140),
    (V(-0.0260, 0.0300, 0.0290), 0.0131),
    (V(-0.0420, 0.0315, 0.0185), 0.0104),
]
# How far the finger's ends keep off palm and thumb, or cloth would span between them when the hand opens.
APART = 0.0050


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
# On the back of the hand they run across it, where the hide is pushed up by the bent wrist.
ON_BACK = (
    (17, 10, 20, 0.16, 0.010, 1.3, 6.0),
    (30, -10, 24, -0.20, 0.010, 2.0, 6.0),
    (42, 14, 22, 0.22, 0.008, 2.2, 5.5),
    (55, -6, 34, -0.08, 0.007, 3.0, 6.5),
    (71, 8, 32, 0.14, 0.006, 3.0, 5.5),
    # Sharp ones between them: the hide is thin and has been wet and dry a hundred times.
    (23, -4, 15, 0.42, 0.012, 1.2, 2.6),
    (36, 6, 17, -0.38, 0.010, 1.5, 2.8),
    (48, -12, 14, 0.36, 0.014, 1.5, 2.6),
    (62, 14, 17, -0.30, 0.010, 1.8, 3.0),
    (64, -14, 15, 0.26, 0.012, 1.6, 2.8),
)
# On the gauntlet they slant round it: along is millimetres past the wrist, across is degrees from the back of the hand.
ON_CUFF = (
    (4, 10, 80, 0.10, 0.0010, 3.6, 6.0),
    (19, -65, 60, -0.16, 0.0018, 3.4, 7.0),
    (30, 50, 58, 0.20, 0.0024, 3.0, 8.0),
    (26, 170, 60, -0.18, 0.0012, 3.0, 7.0),
    (50, -20, 52, -0.30, 0.0024, 2.4, 9.5),
    (54, 120, 50, 0.28, 0.0010, 2.2, 8.5),
)
# Beyond the cuff it is the suit's sleeve, pushed up the arm: deep rolls that wind round it and run into each other.
ON_SLEEVE = (
    (63, 5, 95, 0.09, 0.0006, 5.0, 6.0),
    (66, 178, 85, -0.11, 0.0006, 4.4, 6.5),
    (77, -48, 90, -0.15, 0.0008, 6.2, 7.0),
    (80, 112, 80, 0.13, 0.0008, 5.4, 7.5),
    (91, 42, 95, 0.20, 0.0009, 6.4, 7.5),
    (95, -122, 85, 0.15, 0.0008, 5.2, 8.0),
    (106, -18, 85, -0.22, 0.0010, 5.4, 8.0),
    (109, 150, 80, -0.14, 0.0008, 4.6, 8.0),
)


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
    q = P / size + 7.3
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
    outer = soft(0.016, 0.030, P[..., 0]) * soft(8, -10, down_) * soft(4, 14, s)
    h = sum(fold(s, u, one) for one in ON_BACK) * outer
    turn = np.degrees(np.arctan2(-((P - WRIST) @ FRONT), (P - WRIST) @ ACROSS)) - 90
    cuff = soft(-22, 0, down_) * soft(126, 104, down_)
    sleeve = soft(53, 60, down) * soft(127, 116, down)
    for one in ON_CUFF:
        h = h + fold(down, (turn - one[1] + 180) % 360 - 180 + one[1], one) * cuff
    for one in ON_SLEEVE:
        h = h + fold(down, (turn - one[1] + 180) % 360 - 180 + one[1], one) * sleeve
    h = (
        h * swell
        + cuff * (2.6 * wander(P + 0.7, 0.034) + 0.7 * wander(P + 0.9, 0.012))
        + outer * 0.8 * wander(P + 0.2, 0.013)
    )
    # Two small pleats where a finger is bent, over its middle joint and its last.
    for finger in FINGERS:
        for joint, height in ((2, 0.55), (4, 0.40)):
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
    h = h + 0.45 * np.cos((x + 0.5 * drift) * 0.85) * np.exp(-((x / 6.0) ** 2)) * soft(0.021, 0.013, off)
    return h / 1000


def field(P):
    hand = None

    def add(d, e, k):
        return e if d is None else melt(d, e, k)

    # The back of the hand and the palm, one bone to a finger.
    for f, finger in enumerate(FINGERS):
        root, girth = finger[0]
        e = cone(P, root + V(-0.003, 0, 0.004), WRIST + V(-0.001, (1.5 - f) * 0.0130 + 0.004, -0.010), girth * 1.05, 0.0205)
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
        # At its root a finger grows out of the hand, further out it only touches its neighbours.
        hand = melt(hand, one, 0.0016)
    down = (P - WRIST) @ ARM
    x, z = (P - WRIST) @ ACROSS, (P - WRIST) @ FRONT
    s = np.clip((down + 0.012) / 0.150, 0, 1)
    r = 0.0350 + 0.0200 * s**1.1 - 0.0130 * np.clip((0.004 - down) / 0.034, 0, 1) ** 1.6
    # The sleeve lies over the end of the cuff and hangs fuller than it.
    r = r + 0.0045 * soft(0.0515, 0.0600, down) - 0.0050 * soft(0.090, 0.125, down)
    e = np.sqrt((x / 1.14) ** 2 + (z / 0.94) ** 2) - r
    e = np.maximum(e, -down - 0.030)
    d = melt(hand, e, 0.018) - folds(P)
    # nothing goes into the rim
    return np.maximum(d, RIM + 0.0005 - np.hypot(P[..., 0], P[..., 2]))


def mesh(step):
    lo = np.minimum(V(-0.065, -0.075, -0.070), WRIST + ARM * (END + 0.02) - 0.075)
    hi = np.maximum(V(0.095, 0.075, 0.13), WRIST + ARM * (END + 0.02) + 0.075)
    ax = [np.arange(a, b, step) for a, b in zip(lo, hi)]
    P = np.stack(np.meshgrid(*ax, indexing="ij"), -1)
    d = np.concatenate([field(p) for p in np.array_split(P, 24)])
    v, f, _, _ = measure.marching_cubes(d, 0, spacing=(step,) * 3)
    v, f = v + lo, f[:, ::-1]
    f = f[((v - WRIST) @ ARM)[f].max(1) < END]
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
    b = b[((v[b] - WRIST) @ ARM) > END * 0.8]
    v[b] += ARM * (END - (v[b] - WRIST) @ ARM)[:, None]
    return v, f


if __name__ == "__main__":
    v, f = mesh(float(sys.argv[2]) if len(sys.argv) > 2 else 0.0014)
    np.savez(sys.argv[1], v=v, f=f)
    print(len(v), len(f))
