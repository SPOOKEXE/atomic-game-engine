"""Makes the rabbit of the Fur demo: its skin, the pictures of its coat and its whiskers.

    uv run --with numpy --with numba --with scikit-image --with meshoptimizer --with xatlas --with pillow builtin_demos/Fur/source/rabbit.py [--look FILE.png]

The body is a field of distances. Each piece of it also says which way hair lies there and how long it is, and where
pieces meet their coats blend by how near each is. The field is cut into few triangles, as the fur hides corners, and the
pictures are painted from places in space, so no seam of the picture shows on the animal:

    rabbit.jpg       the colour of the hair, and of the skin where none grows
    rabbit-coat.png  how long it grows (red) and which way it lies along u and v (green, blue)

Pieces are placed by where they are seen in a portrait of 900 by 1040 pixels: `At(x, y, l)` is the place on the animal's
own plane `l` to the left of its middle that this pixel shows. `FurRabbit` stands the demo's camera at the same eye.
One unit is 1000 pixels there. Y is up, the rabbit looks along -Z, and +X is its right.

    rabbit.py --match PORTRAIT.png PICTURE.png

compares a picture the demo made, `View=Rabbit` at 900 by 1040, with the portrait it was made after, and moves the colours
in `tones.png` towards it. That file says by how much each place of the coat is lighter or redder than the paint below;
make the rabbit again after it, and match again, until nothing changes.

`--look` only draws a quick picture of the shape from that eye, with no fur.
"""
import functools
import json
import math
import multiprocessing
import struct
import sys
from pathlib import Path

import meshoptimizer
import numba as nb
import numpy as np
import xatlas
from PIL import Image
from skimage import measure

DEMO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(DEMO.parent / "shared/tools"))
import roundglb

STEP = 0.004
TRIANGLES = 12000
PICTURE = 2048
# How far the longest hair stands off the skin.
HAIR = 0.02

# --- the eye of the portrait ------------------------------------------------------------------------------------------

WIDE, HIGH = 900, 1040
FIELD, PITCH, YAW = math.radians(17), math.radians(4.5), math.radians(45)
AWAY = HIGH / 1000 / 2 / math.tan(FIELD / 2)
# Where the ground under the middle of the animal is seen.
FOOT = (508, 963)


def _eye():
    """The eye and its axes, with the animal at zero. Across is to the right in the picture, back is towards the eye."""
    # The eye sees the animal's front turned 45 degrees to the left of the picture: ahead is -Z, its left is -X.
    ahead, left = np.array([0.0, 0, -1]), np.array([-1.0, 0, 0])
    level = ahead * math.sin(YAW) + left * math.cos(YAW)
    across = -ahead * math.cos(YAW) + left * math.sin(YAW)
    up = np.array([0.0, 1, 0])
    back = level * math.cos(PITCH) + up * math.sin(PITCH)
    over = up * math.cos(PITCH) - level * math.sin(PITCH)
    x, y = (FOOT[0] - WIDE / 2) / 1000, (HIGH / 2 - FOOT[1]) / 1000
    return across, over, back, -(across * x + over * y) + back * AWAY


ACROSS, OVER, BACK, EYE = _eye()


def ray(x, y):
    way = ACROSS * (x - WIDE / 2) / 1000 + OVER * (HIGH / 2 - y) / 1000 - BACK * AWAY
    return way / np.linalg.norm(way)


def At(x, y, l=0.0):
    """The place `l` to the left of the animal's middle plane that is seen at a pixel."""
    way = ray(x, y)
    return EYE + way * ((-l - EYE[0]) / way[0])


def Seen(points):
    """The pixels at which places are seen, and how far off they are."""
    to = np.asarray(points, float) - EYE
    far = -(to @ BACK)
    return np.stack([to @ ACROSS / far * AWAY * 1000 + WIDE / 2, HIGH / 2 - to @ OVER / far * AWAY * 1000], -1), far


# --- the shape --------------------------------------------------------------------------------------------------------

def V(*v):
    return np.array(v, float)


def unit(v):
    return v / np.maximum(np.linalg.norm(v, axis=-1, keepdims=True), 1e-12)


def ball(p, at, size, ahead=(0, 0, -1), up=(0, 1, 0)):
    """An ellipsoid: `size` is its half width, half height and half length along `ahead`."""
    z = unit(np.asarray(ahead, float))
    x = unit(np.cross(np.asarray(up, float), z))
    y = np.cross(z, x)
    q = (p - at) @ np.stack([x, y, z], 1)
    s = np.asarray(size, float)
    a, b = np.linalg.norm(q / s, axis=-1), np.linalg.norm(q / (s * s), axis=-1)
    return a * (a - 1) / np.maximum(b, 1e-9)


def limb(p, a, b, ra, rb):
    """A cone from `a` to `b` with round ends."""
    ba = b - a
    l2 = ba @ ba
    rr = ra - rb
    a2 = l2 - rr * rr
    pa = p - a
    y = pa @ ba
    z = y - l2
    c = pa * l2 - y[..., None] * ba
    x2 = np.einsum("...i,...i->...", c, c)
    y2, z2 = y * y * l2, z * z * l2
    k = np.sign(rr) * rr * rr * x2
    first = np.sqrt(x2 + z2) / l2 - rb
    second = np.sqrt(x2 + y2) / l2 - ra
    side = (np.sqrt(np.maximum(x2 * a2 / l2, 0)) + y * rr) / l2 - ra
    return np.where(np.sign(z) * a2 * z2 > k, first, np.where(np.sign(y) * a2 * y2 < k, second, side))


def join(a, b, k):
    h = np.clip(0.5 + 0.5 * (b - a) / k, 0, 1)
    return b + (a - b) * h - k * h * (1 - h)


NOSE = At(231, 384)
EYES = {side: At(354, 306, 0.063) * V(side, 1, 1) for side in (1, -1)}
EYE_BALL = 0.0188


def eye_way(side):
    """The way an eye looks: out to its side, a little ahead and up."""
    return unit(V(-side * 0.80, 0.10, -0.55))



def pieces():
    """(name, field, how softly it joins, the way its hair lies, how long that is, how far under the outline it is)."""
    out = []

    def add(name, field, soft, way, hair):
        out.append((name, field, soft, way, hair))

    down, back = V(0, -1, 0), V(0, 0, 1)
    # Torso, from the rump up to the neck.
    add("rump", lambda p: ball(p, At(500, 830), (0.170, 0.165, 0.158), back + V(0, 0.15, 0)), 0.05, down * 0.8 + back * 0.5, 0.8)
    add("belly", lambda p: ball(p, At(405, 850), (0.125, 0.135, 0.11)), 0.07, down, 0.62)
    add("back", lambda p: ball(p, At(486, 665), (0.158, 0.215, 0.160), V(0, 0.35, 1)), 0.10, down * 0.9 + back * 0.55, 0.9)
    add("chest", lambda p: ball(p, At(362, 555), (0.140, 0.165, 0.130), V(0, -0.25, -1)), 0.09, down, 0.85)
    add("neck", lambda p: limb(p, At(382, 510), At(392, 400), 0.140, 0.092), 0.06, down * 0.9 + back * 0.4, 0.75)
    # Head: skull, brow, cheeks and muzzle.
    add("skull", lambda p: ball(p, At(378, 308), (0.086, 0.094, 0.102), V(0, -0.30, -1)), 0.05, None, 0.30)
    add("bridge", lambda p: limb(p, At(322, 290), At(262, 360), 0.068, 0.040), 0.05, None, 0.14)
    add("muzzle", lambda p: ball(p, At(274, 386), (0.049, 0.044, 0.046), V(0, -0.35, -1)), 0.035, None, 0.12)
    add("chin", lambda p: ball(p, At(285, 420), (0.034, 0.024, 0.050), V(0, 0.1, -1)), 0.03, None, 0.22)
    for side in (1, -1):
        m = V(side, 1, 1)
        add("cheek", lambda p, m=m: ball(p, At(372, 372, 0.036) * m, (0.047, 0.062, 0.072), V(0, -0.2, -1)), 0.04, None, 0.32)
        add("pad", lambda p, m=m: ball(p, At(277, 392, 0.022) * m, (0.028, 0.030, 0.035), V(0, -0.2, -1)), 0.02, None, 0.12)
        add("brow", lambda p, m=m: ball(p, At(362, 283, 0.052) * m, (0.018, 0.016, 0.036), V(0, -0.3, -1)), 0.02, None, 0.22)
        # Hind legs: the haunch, the hock and a long foot flat on the ground.
        haunch, knee = At(575, 840, 0.118) * m, At(505, 900, 0.150) * m
        add("haunch", lambda p, a=haunch: ball(p, a, (0.080, 0.125, 0.115), V(0, 0.2, -1)), 0.05, down * 0.9 + back * 0.35, 0.8)
        add("shin", lambda p, a=haunch, b=knee: limb(p, a + V(0, -0.045, 0), b, 0.085, 0.052), 0.05, down * 0.8 - back * 0.2, 0.55)
        heel, ball_, toe = V(-0.150 * side, 0.034, -0.030), V(-0.166 * side, 0.028, -0.200), V(-0.172 * side, 0.020, -0.262)
        add("foot", lambda p, a=heel, b=ball_: limb(p, a, b, 0.042, 0.036), 0.035, -back + down * 0.15, 0.34)
        for n in range(4):
            t = (n - 1.5) * 0.0165
            tip = toe + V(t * 1.25, 0, 0.012 * abs(n - 1.5) ** 1.5)
            add("toe", lambda p, a=ball_ + V(t, 0.002, 0), b=tip: limb(p, a, b, 0.0165, 0.0125), 0.007, -back + down * 0.25, 0.20)
    # Forelegs hang before the chest, the left one a little lower.
    arms = {
        1: (At(405, 655, 0.092), At(398, 752, 0.098), At(343, 842, 0.078), 1),
        -1: (At(272, 655, -0.085), At(262, 760, -0.090), At(252, 838, -0.070), -1),
    }
    for side, (a, b, c, _) in arms.items():
        add("shoulder", lambda p, a=a, b=b: limb(p, a, b, 0.064, 0.046), 0.05, unit(b - a), 0.75)
        add("arm", lambda p, b=b, c=c: limb(p, b, c, 0.046, 0.032), 0.025, unit(c - b), 0.5)
        way = unit(unit(c - b) + V(0, -0.35, -0.25))
        wide = unit(np.cross(way, V(0, 0, 1)))
        for n in range(4):
            t = (n - 1.5) * 0.0165
            add("finger", lambda p, a=c + wide * t, b=c + wide * t * 1.2 + way * (0.026 - 0.004 * abs(n - 1.5) ** 1.5): limb(p, a, b, 0.0175, 0.0115), 0.007, way, 0.22)
    tail = V(0, 0.075, 0.175)
    add("tail", lambda p: ball(p, tail, (0.045, 0.045, 0.045)), 0.03, V(0, 0.6, 0.8), 1.0)
    for side in (1, -1):
        add("ear", lambda p, side=side: ear(p, side), 0.022, ear_frame(side)[2], 0.13)
    return out


def ear_frame(side):
    """Root, tip, the way up it, the way it opens and the way across."""
    root, tip = (At(428, 236, 0.050), At(506, 66, 0.112)) if side > 0 else (At(327, 205, -0.040), At(272, 58, -0.075))
    up = unit(tip - root)
    opens = V(-0.96, 0.05, -0.18) if side > 0 else V(0.82, 0.05, -0.50)
    opens = unit(opens - up * (opens @ up))
    return root, tip, up, opens, np.cross(up, opens)


EAR_HALF = 0.056


def ear_at(p, side):
    """Where a place is on the ear: 0 to 1 up it, across it and out of its hollow."""
    root, tip, up, opens, across = ear_frame(side)
    q = p - root
    return (q @ up) / np.linalg.norm(tip - root), q @ across, q @ opens


def ear_half(t):
    """Half the width of the ear at `t` up it: a stalk, then a leaf with a round point."""
    t = np.clip(t, 0, 1)
    return EAR_HALF * np.interp(t, [0, 0.12, 0.3, 0.55, 0.75, 0.9, 0.97, 1], [0.56, 0.60, 0.82, 1.0, 0.95, 0.68, 0.40, 0.12])


def ear(p, side):
    """A sheet bent round its own length: rolled up at the root and nearly open above."""
    root, tip, up, opens, across = ear_frame(side)
    long_ = np.linalg.norm(tip - root)
    t, x, z = ear_at(p, side)
    half = ear_half(t)
    # How far the rims stand forward of the middle.
    cup = half * np.interp(t, [0, 0.25, 0.6, 1], [1.2, 1.0, 0.75, 0.4])
    sheet = z + 0.012 - cup * np.clip(np.abs(x) / half, 0, 1.4) ** 2
    slope = 1 / np.sqrt(1 + (2 * cup * np.clip(np.abs(x) / half, 0, 1.4) / half) ** 2)
    thick = np.interp(t, [0, 0.2, 1], [0.013, 0.0095, 0.0080])
    side_ = np.abs(sheet) * slope - thick
    edge = (np.abs(x) - half) * 0.8
    ends = np.maximum(-t - 0.12, t - 1) * long_
    # Round where the faces meet.
    out = np.stack([side_, edge, ends], -1) + 0.0075
    return np.linalg.norm(np.maximum(out, 0), axis=-1) + np.minimum(out.max(-1), 0) - 0.0075


def fields(p, cut=True):
    """The distances to each piece, and to the skin as a whole: with what is `cut` into the head or without."""
    parts = pieces()
    each = []
    whole = None
    for name, field, soft, _, hair in parts:
        # The outline in the portrait is that of the coat.
        d = field(p) + 0.017 * hair
        each.append(d)
        whole = d if whole is None else join(whole, d, soft)
    if not cut:
        return np.stack(each, -1), whole
    # What is cut into the head: beds of the eyes, nostrils, the cleft under them and the mouth.
    for side in (1, -1):
        m = V(side, 1, 1)
        whole = -join(-whole, ball(p, EYES[side], (EYE_BALL * 1.02,) * 3), 0.006)
        whole = -join(-whole, limb(p, On(233, 386) * m, On(252, 374) * m, 0.0034, 0.0018), 0.004)
        whole = -join(-whole, limb(p, On(233, 420) * m, On(262, 429) * m, 0.0028, 0.0016), 0.005)
    whole = -join(-whole, limb(p, On(231, 392) * V(0, 1, 1), On(233, 419) * V(0, 1, 1), 0.0022, 0.0024), 0.005)
    # A rim round each eye.
    for side in (1, -1):
        out = eye_way(side)
        q = p - EYES[side]
        h = q @ out
        ring = np.sqrt((np.linalg.norm(q - h[..., None] * out, axis=-1) - EYE_BALL) ** 2 + (h - 0.0085) ** 2) - 0.0034
        whole = join(whole, ring, 0.006)
    return np.stack(each, -1), np.maximum(whole, -p[..., 1])


@functools.lru_cache(None)
def On(x, y):
    """The place on the skin that is seen at a pixel, before anything is cut into it."""
    way, far = ray(x, y), AWAY - 0.6
    for _ in range(60):
        far += float(fields((EYE + way * far)[None], False)[1][0]) * 0.8
    return EYE + way * far


def in_steps(f, points, size=400000):
    return [f(points[i:i + size]) for i in range(0, len(points), size)]


def carve():
    low, high = V(-0.27, -0.02, -0.46), V(0.27, 1.0, 0.27)
    shape = np.ceil((high - low) / STEP / 4).astype(int) * 4 + 1

    def grid(every):
        axes = [low[k] + np.arange(0, shape[k], every) * STEP for k in range(3)]
        return np.stack(np.meshgrid(*axes, indexing="ij"), -1)

    # Every fourth place first, and the ones between only near the skin.
    rough = grid(4)
    known = np.concatenate([w for _, w in in_steps(fields, rough.reshape(-1, 3))]).reshape(rough.shape[:3])
    values = known.repeat(4, 0).repeat(4, 1).repeat(4, 2)[: shape[0], : shape[1], : shape[2]].copy()
    near = np.abs(values) < 9 * STEP
    values[near] = np.concatenate([w for _, w in in_steps(fields, grid(1)[near])])
    points, faces, _, _ = measure.marching_cubes(values, 0.0, spacing=(STEP,) * 3)
    points = points + low
    from scipy.sparse import coo_matrix
    from scipy.sparse.csgraph import connected_components
    edges = np.concatenate([faces[:, :2], faces[:, 1:]])
    _, piece = connected_components(coo_matrix((np.ones(len(edges), bool), edges.T), shape=(len(points),) * 2), directed=False)
    faces = faces[piece[faces[:, 0]] == np.argmax(np.bincount(piece))]
    return points, faces


def slopes(points, reach=0.0025):
    """The way out of the skin."""
    out = np.zeros_like(points)
    for k in range(3):
        d = np.zeros(3)
        d[k] = reach
        out[:, k] = np.concatenate([w for _, w in in_steps(fields, points + d)]) - np.concatenate([w for _, w in in_steps(fields, points - d)])
    return unit(out)


def thinned(points, faces, count):
    order, less = faces.astype(np.uint32).ravel(), np.zeros(faces.size, np.uint32)
    held = meshoptimizer.simplify(less, order, np.ascontiguousarray(points, np.float32), target_index_count=count * 3, target_error=0.05)
    known, faces = np.unique(less[:held], return_inverse=True)
    return points[known], faces.reshape(-1, 3)


# --- a quick picture ---------------------------------------------------------------------------------------------------

@nb.njit(cache=False)
def raster(xy, far, faces, wide, high):
    """The nearest triangle at each pixel and the shares of its corners."""
    depth = np.full((high, wide), 1e9)
    which = np.full((high, wide), -1, np.int32)
    share = np.zeros((high, wide, 2))
    for f in range(len(faces)):
        a, b, c = faces[f]
        ax, ay, bx, by, cx, cy = xy[a, 0], xy[a, 1], xy[b, 0], xy[b, 1], xy[c, 0], xy[c, 1]
        area = (bx - ax) * (cy - ay) - (cx - ax) * (by - ay)
        if abs(area) < 1e-12:
            continue
        for y in range(max(int(min(ay, by, cy)) - 1, 0), min(int(max(ay, by, cy)) + 2, high)):
            for x in range(max(int(min(ax, bx, cx)) - 1, 0), min(int(max(ax, bx, cx)) + 2, wide)):
                px, py = x + 0.5, y + 0.5
                v = ((px - ax) * (cy - ay) - (cx - ax) * (py - ay)) / area
                w = ((bx - ax) * (py - ay) - (px - ax) * (by - ay)) / area
                if v < -1e-9 or w < -1e-9 or v + w > 1 + 1e-9:
                    continue
                z = far[a] * (1 - v - w) + far[b] * v + far[c] * w
                if z < depth[y, x]:
                    depth[y, x], which[y, x] = z, f
                    share[y, x, 0], share[y, x, 1] = v, w
    return which, share


def corners(values, faces, which, share):
    """What the corners hold, at each pixel that a triangle covers."""
    hit = which >= 0
    f = faces[which[hit]]
    v, w = share[hit][:, 0:1], share[hit][:, 1:2]
    return hit, values[f[:, 0]] * (1 - v - w) + values[f[:, 1]] * v + values[f[:, 2]] * w


def shown(points, faces):
    """For each pixel of the portrait the place on the skin it shows."""
    xy, far = Seen(points)
    which, share = raster(xy, far, faces.astype(np.int64), WIDE, HIGH)
    hit, p = corners(points, faces, which, share)
    out = np.full((HIGH, WIDE, 3), np.nan)
    out[hit] = p
    return out, hit


# --- the coat ----------------------------------------------------------------------------------------------------------

@nb.njit(cache=False, fastmath=True)
def noise(p, seed):
    """Smooth noise from -1 to 1."""
    out = np.empty(len(p))
    for m in range(len(p)):
        i, j, k = math.floor(p[m, 0]), math.floor(p[m, 1]), math.floor(p[m, 2])
        u, v, w = p[m, 0] - i, p[m, 1] - j, p[m, 2] - k
        u, v, w = u * u * (3 - 2 * u), v * v * (3 - 2 * v), w * w * (3 - 2 * w)
        total = 0.0
        for a in range(2):
            for b in range(2):
                for c in range(2):
                    h = ((int(i) + a) * 374761393 + (int(j) + b) * 668265263 + (int(k) + c) * 1440662683 + seed * 1274126177) & 0xFFFFFFFF
                    h = ((h ^ (h >> 13)) * 1274126177) & 0xFFFFFFFF
                    share = (u if a else 1 - u) * (v if b else 1 - v) * (w if c else 1 - w)
                    total += share * (((h ^ (h >> 16)) & 0xFFFF) / 65535.0)
        out[m] = total * 2 - 1
    return out


def streaks(p, way, across, along, seed):
    """Noise drawn out along the hair: `across` and `along` are its sizes."""
    # A turn, so that no plane of it lies along the animal.
    turn = np.array([[0.36, 0.48, -0.8], [-0.8, 0.6, 0.0], [0.48, 0.64, 0.6]])
    # Hair that turns would shear a frame of its own at every place, so the mean of steps along it is taken instead.
    total = np.zeros(len(p))
    steps = int(math.ceil(along / across)) + 1
    for k in range(-steps, steps + 1):
        total += noise((p + way * along * k / steps) @ turn / across, seed)
    return np.clip(total / (2 * steps + 1) * math.sqrt(steps) * 1.6, -1, 1)


def smooth(a, b, x):
    t = np.clip((x - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)


def mix(a, b, t):
    return a + (b - a) * np.asarray(t)[..., None]


def rgb(r, g, b):
    return V(r, g, b) / 255


GINGER, SAND, RUST, UMBER = rgb(188, 134, 100), rgb(204, 165, 132), rgb(174, 114, 84), rgb(136, 102, 82)
CREAM, WHITE, GREY = rgb(226, 206, 182), rgb(238, 231, 220), rgb(176, 158, 140)

# Where the portrait shows a coat of another colour: x, y, how far it goes in pixels, the colour, how much of it, and
# whether the other side of the animal has it as well.
TONES = Path(__file__).with_name("tones.png")
# Pixels of the portrait to a pixel of the tones, and how many times lighter their whitest is.
TONE_CELL, TONE_MOST = 20, 4.0

PATCHES = [
    # The jaw, from the chin back under the cheek.
    *((x, y, 16, WHITE, 0.9, True) for x, y in ((238, 438), (252, 442), (268, 444), (284, 444), (300, 443), (316, 441), (332, 439), (348, 436), (364, 434), (380, 431))),
    *((x, y, 13, CREAM, 0.7, True) for x, y in ((396, 428), (410, 425), (424, 420), (438, 413), (450, 404))),
    # Beside the nose, the upper lip.
    (256, 388, 7, CREAM, 0.8, True), (246, 400, 8, CREAM, 0.85, True), (242, 412, 7, CREAM, 0.8, True), (250, 434, 10, WHITE, 0.9, True),
    # Round the eye, its corner, and behind it.
    (332, 296, 13, CREAM, 0.85, True), (325, 318, 13, CREAM, 0.9, True), (348, 276, 12, CREAM, 0.75, True), (378, 288, 12, CREAM, 0.7, True),
    (381, 316, 11, CREAM, 0.75, True), (352, 331, 10, CREAM, 0.7, True), (392, 264, 22, GREY, 0.65, True), (330, 372, 18, GREY, 0.45, True),
    (322, 350, 16, GREY, 0.4, True),
    # Fox red over the eye, under it and on the lip.
    (323, 268, 15, RUST, 0.7, True), (367, 341, 11, RUST, 0.6, True), (306, 392, 13, RUST, 0.75, True), (300, 222, 24, RUST, 0.2, True),
    # The shade of the cheek and behind it.
    (418, 372, 20, UMBER, 0.35, True), (404, 356, 12, UMBER, 0.35, True), (446, 392, 16, UMBER, 0.3, True),
    # Foot of the ear.
    (438, 246, 15, CREAM, 0.6, True), (452, 262, 14, CREAM, 0.5, True),
    # Chest and what the forelegs leave open of the belly.
    (262, 618, 24, CREAM, 0.7, False), (286, 645, 34, WHITE, 0.85, False), (315, 676, 34, WHITE, 0.9, False), (326, 715, 34, WHITE, 1.0, False),
    (314, 760, 34, WHITE, 1.0, False), (308, 810, 34, WHITE, 1.0, False),
    # Belly.
    (330, 900, 46, WHITE, 1.0, True), (380, 900, 50, WHITE, 1.0, True), (420, 850, 46, WHITE, 1.0, True), (418, 930, 46, WHITE, 1.0, True),
    (448, 780, 30, WHITE, 0.95, True), (458, 742, 20, WHITE, 0.6, True), (360, 960, 46, WHITE, 1.0, True), (425, 962, 40, WHITE, 1.0, True),
    # Haunch and flank.
    (528, 880, 25, WHITE, 0.9, True), (515, 905, 20, WHITE, 0.9, True), (545, 855, 20, CREAM, 0.75, True), (497, 918, 16, WHITE, 0.8, True),
    (590, 800, 36, CREAM, 0.45, True), (608, 660, 34, CREAM, 0.45, True), (575, 690, 26, CREAM, 0.3, True), (628, 700, 24, CREAM, 0.35, True),
    (520, 565, 26, SAND, 0.4, True), (645, 770, 24, RUST, 0.45, True), (470, 880, 20, RUST, 0.5, True), (478, 840, 18, RUST, 0.35, True),
    (470, 660, 30, UMBER, 0.3, True), (512, 700, 28, UMBER, 0.3, True), (400, 500, 26, RUST, 0.25, True), (560, 560, 30, UMBER, 0.2, True),
    # Hands and feet.
    (330, 872, 20, WHITE, 0.95, True), (305, 862, 15, WHITE, 0.95, True), (365, 868, 14, CREAM, 0.7, True),
    (222, 860, 14, WHITE, 0.9, False), (245, 862, 14, WHITE, 0.9, False), (266, 850, 11, CREAM, 0.7, False),
    (462, 1000, 18, WHITE, 0.85, True), (490, 985, 16, WHITE, 0.75, True), (505, 1008, 16, CREAM, 0.8, True), (545, 1000, 16, CREAM, 0.5, True),
]


class Coat:
    """Paints the skin by place. `portrait` says what each pixel shows, for the patches above."""

    def __init__(self, points, faces):
        portrait, hit = shown(points, faces)
        on = np.argwhere(hit)
        self.ways = [piece[3] for piece in pieces()]
        self.hair = np.array([piece[4] for piece in pieces()])
        self.patches = []
        # From -1 to 1, the exponents of `TONE_MOST`.
        self.tones = np.asarray(Image.open(TONES).convert("RGB"), float) / 127.5 - 1 if TONES.exists() else np.zeros((HIGH // TONE_CELL, WIDE // TONE_CELL, 3))
        for x, y, wide, colour, much, both in PATCHES:
            # One just beside the animal is on its outline.
            at = portrait[tuple(on[np.argmin((on[:, 0] - y) ** 2 + (on[:, 1] - x) ** 2)])]
            self.patches.append((at, wide / 1000, colour, much, both))

    def __call__(self, p, n):
        steps = [(p[i : i + 60000], n[i : i + 60000]) for i in range(0, len(p), 60000)]
        if len(steps) < 12:
            return tuple(np.concatenate(q) for q in zip(*(self.some(*step) for step in steps)))
        with multiprocessing.get_context("fork").Pool(6) as pool:
            return tuple(np.concatenate(q) for q in zip(*pool.starmap(self.some, steps)))

    def toned(self, p, n, colour):
        """The colour with the tones over it. What the portrait does not show has those of the other side."""
        def seen(q):
            xy, _ = Seen(q)
            at = np.clip(xy / TONE_CELL - 0.5, 0, np.array(self.tones.shape[1::-1]) - 1.001)
            x, y = at.astype(int).T
            u, v = (at % 1).T[:, :, None]
            t = self.tones
            return (t[y, x] * (1 - u) + t[y, x + 1] * u) * (1 - v) + (t[y + 1, x] * (1 - u) + t[y + 1, x + 1] * u) * v

        own = np.where(p[:, 0] < 0, 1, smooth(-0.1, 0.3, n @ BACK))
        tone = mix(seen(p * V(-1, 1, 1)), seen(p), own)
        light = np.clip(colour, 0, 1) ** 2.2 * TONE_MOST ** tone
        # All channels stop together: red alone would leave a green one.
        return (light / np.maximum(light.max(-1, keepdims=True) / 0.8, 1)) ** (1 / 2.2)

    def some(self, p, n):
        """The colour as sRGB, how much of the longest hair grows and the way it lies: a share of its lean, along the skin."""
        each, _ = fields(p)
        near = np.exp(-(each - each.min(1, keepdims=True)) / 0.012)
        near /= near.sum(1, keepdims=True)
        grown = near @ self.hair

        # The way hair lies: each piece has its own, and on the head it runs from the nose back.
        head = unit(p - (NOSE + V(0, -0.004, -0.02))) + V(0, -0.15, 0.25)
        for side in (1, -1):
            # It parts before an eye and closes behind it.
            off = p - EYES[side]
            head += unit(off) * (1.4 * np.exp(-(np.linalg.norm(off, axis=1) / 0.034) ** 2))[:, None]
        way = np.zeros_like(p)
        for index, own in enumerate(self.ways):
            way += near[:, index : index + 1] * (unit(head) if own is None else unit(own))
        # Locks do not lie quite side by side.
        side_ = np.cross(n, way)
        way = way + side_ * (0.28 * noise(p * 15, 3) + 0.15 * noise(p * 37, 4))[:, None]
        way = unit(way - n * np.einsum("ij,ij->i", way, n)[:, None])

        # Ginger with sandy and dark locks.
        fine, broad, wide = streaks(p, way, 0.0045, 0.03, 11), streaks(p, way, 0.011, 0.05, 12), noise(p * 14, 13)
        body = smooth(0.25, 0.75, grown)
        colour = mix(np.tile(GINGER, (len(p), 1)), SAND, np.clip(0.30 + 0.45 * broad + 0.25 * wide, 0, 0.85) * (0.55 + 0.35 * body))
        colour = mix(colour, RUST, np.clip(-0.05 + 0.5 * streaks(p, way, 0.008, 0.045, 14) + 0.35 * noise(p * 9, 15), 0, 0.55))
        colour = mix(colour, UMBER, np.clip(-0.10 + 0.55 * fine - 0.2 * broad, 0, 0.5) * (0.35 + 0.65 * body))

        # Patches: their rims are ragged by locks.
        ragged = 0.22 * broad + 0.16 * fine
        # Pulled along the hair by each streak, so one colour runs into the other in strands.
        pulled = p - way * (grown * (0.020 * streaks(p, way, 0.003, 0.04, 16) + 0.014 * broad))[:, None]
        for at, size, own, much, both in self.patches:
            d = np.linalg.norm(pulled - at, axis=1)
            if both:
                d = np.minimum(d, np.linalg.norm(pulled - at * V(-1, 1, 1), axis=1))
            share = 1 - smooth(0.35, 2.0, d / size + ragged)
            colour = mix(colour, own, share * much)

        lean = np.clip(0.24 + 0.95 * grown, 0, 1)
        colour, grown = self.ears(p, n, colour, grown, fine)
        colour = self.toned(p, n, colour)
        colour, grown = self.face(p, colour, grown)
        # The pads and the seat are pressed on the ground.
        grown = grown * smooth(0.0, 0.012, p[:, 1] + 0.004)
        return np.clip(colour, 0, 1), np.clip(grown, 0, 1), way * lean[:, None]

    def ears(self, p, n, colour, grown, fine):
        for side in (1, -1):
            t, x, z = ear_at(p, side)
            opens = ear_frame(side)[3]
            half = ear_half(t)
            on = (t > -0.05) & (np.abs(x) < 0.08) & (np.abs(z) < 0.08)
            inner = on * smooth(0.05, 0.35, n @ opens) * smooth(0.02, 0.16, t) * (1 - smooth(0.60, 0.80, np.abs(x) / np.maximum(half, 1e-3) + 0.10 * fine))
            skin = mix(np.tile(rgb(212, 180, 174), (len(p), 1)), rgb(196, 148, 142), np.clip(0.4 + 0.5 * noise(p * 30, 21) + 0.3 * fine, 0, 1))
            skin = mix(skin, rgb(214, 190, 180), 0.45 * smooth(0.55, 0.95, t))
            colour = mix(colour, skin, inner)
            # A pale rim, and down in the hollow.
            rim = on * smooth(0.58, 0.72, np.abs(x) / np.maximum(half, 1e-3)) * (1 - 0.6 * smooth(0.84, 1.0, np.abs(x) / np.maximum(half, 1e-3))) * smooth(0.0, 0.3, n @ opens) * smooth(0.1, 0.3, t)
            colour = mix(colour, rgb(222, 186, 150), 0.65 * rim)
            grown = grown * (1 - inner) + 0.05 * rim * (1 - inner)
            # Velvet on the edge, or its hair would stand off it like a saw.
            grown = grown * (1 - 0.6 * on * smooth(0.7, 0.95, np.abs(x) / np.maximum(half, 1e-3)) * smooth(0.08, 0.2, t))
            # The back of it is a deeper red.
            behind = on * smooth(0.0, 0.5, -(n @ opens)) * smooth(0.05, 0.3, t)
            colour = mix(colour, rgb(184, 118, 78), 0.5 * behind)
        return colour, grown

    def face(self, p, colour, grown):
        def line(a, b, ra, rb, soft):
            return 1 - smooth(0.0, soft, limb(p, a, b, ra, rb))

        pink, dark = rgb(196, 132, 118), rgb(52, 28, 24)
        middle = V(0, 1, 1)
        for side in (1, -1):
            off = np.linalg.norm(p - EYES[side], axis=1)
            grown = grown * smooth(EYE_BALL + 0.001, EYE_BALL + 0.012, off)
            colour = mix(colour, rgb(84, 54, 48), 0.9 * (1 - smooth(EYE_BALL + 0.002, EYE_BALL + 0.0055, off)))
            colour = mix(colour, rgb(36, 20, 18), 1 - smooth(EYE_BALL, EYE_BALL + 0.0028, off))
        q = p * V(1, 1, 1)
        q[:, 0] = -np.abs(q[:, 0])
        p = q
        nose = np.maximum(line(On(232, 384), On(250, 376), 0.0036, 0.0022, 0.004), line(On(231, 386) * middle, On(233, 418) * middle, 0.0032, 0.0028, 0.0035))
        colour = mix(colour, pink, nose * 0.9)
        slit = line(On(235, 385), On(251, 375), 0.0040, 0.0021, 0.0022)
        mouth = line(On(233, 420), On(262, 429), 0.0032, 0.0018, 0.0026)
        cleft = line(On(231, 392) * middle, On(233, 419) * middle, 0.0023, 0.0025, 0.0020)
        colour = mix(colour, dark, np.maximum(slit * 0.95, np.maximum(mouth * 0.9, cleft * 0.7)))
        bare = np.maximum(np.maximum(nose, slit), mouth)
        # Hair is a velvet beside the nose.
        muzzle = 1 - smooth(0.02, 0.07, np.linalg.norm(p - NOSE, axis=1))
        grown = grown * (1 - 0.45 * muzzle) * (1 - bare)
        return colour, grown


def match(points, faces, coat, portrait, picture):
    """Moves the tones by how far the colours of a picture are from the portrait's, each seen as softly as a tone is."""
    from scipy import ndimage
    _, hit = shown(points, faces)
    # The rims show paper through the hair, and so does the portrait where the shapes differ: it is the only blue thing
    # there. And the eye has no hair.
    red = np.asarray(Image.open(portrait).convert("RGB"), float)
    fur = ndimage.gaussian_filter(red[..., 0] - red[..., 2], 3) > 5
    inside = ndimage.binary_erosion(hit, iterations=7) & ndimage.binary_erosion(fur, iterations=7)
    y, x = np.ogrid[:HIGH, :WIDE]
    (eye,), _ = Seen(EYES[1][None])
    inside &= (x - eye[0]) ** 2 + (y - eye[1]) ** 2 > 27**2

    def soft(path):
        light = (np.asarray(Image.open(path).convert("RGB"), float) / 255) ** 2.2
        total = np.stack([ndimage.gaussian_filter(light[..., k] * inside, 11) for k in range(3)], -1)
        return total / np.maximum(ndimage.gaussian_filter(inside.astype(float), 11), 1e-4)[..., None]

    apart = np.log((soft(portrait) + 0.004) / (soft(picture) + 0.004)) / math.log(TONE_MOST)
    # Cells with no hair in them have what is nearest.
    cells = apart[TONE_CELL // 2 :: TONE_CELL, TONE_CELL // 2 :: TONE_CELL]
    _, near = ndimage.distance_transform_edt(~inside[TONE_CELL // 2 :: TONE_CELL, TONE_CELL // 2 :: TONE_CELL], return_indices=True)
    cells = cells[tuple(near)]
    print(f"apart by {np.abs(np.exp(apart[inside] * math.log(TONE_MOST)) - 1).mean():.1%} of the light")
    tones = np.clip(coat.tones + 0.8 * cells, -0.8, 0.8)
    # Where the shapes differ it would put another part's colour here, so the light may move far and the hue only a little.
    # Fur is never green or pink, so green stays between the two others. Sand that is made much cooler is green too.
    tones[..., 1] = np.clip(tones[..., 1], tones[..., ::2].min(-1), tones[..., ::2].max(-1))
    light = tones.mean(-1, keepdims=True)
    cool = tones[..., :1] < tones[..., 2:]
    tones = light + np.clip(tones - light, -0.12, 0.12) * np.where(cool, 0.3, 1.0)
    Image.fromarray(np.round((tones + 1) * 127.5).astype(np.uint8)).save(TONES, optimize=True)


def look(points, normals, faces, path, coat):
    portrait, hit = shown(points, faces)
    which_xy, far = Seen(points)
    which, share = raster(which_xy, far, faces.astype(np.int64), WIDE, HIGH)
    _, n = corners(normals, faces, which, share)
    n = unit(n)
    light = 0.45 + 0.6 * np.clip(n @ unit(-ACROSS * 0.5 + OVER * 0.8 + BACK * 0.6), 0, 1)
    out = np.full((HIGH, WIDE, 3), 0.84)
    colour, grown, way = coat(portrait[hit], n)
    out[hit] = colour * light[:, None]
    # The way of the hair as short lines.
    lines = np.zeros((HIGH, WIDE, 3))
    lines[hit] = grown[:, None] * 0.6 + 0.15
    where = np.argwhere(hit)
    for index in range(0, len(where), 397):
        y, x = where[index]
        at = portrait[y, x]
        for step in range(14):
            (to,), _ = Seen((at + way[index] * step * 0.0016)[None])
            if 0 <= to[0] < WIDE and 0 <= to[1] < HIGH:
                lines[int(to[1]), int(to[0])] = [1, 0.2 + step / 20, 0]
    for picture in (out, lines):
        (at,), _ = Seen(EYES[1][None])
        y, x = np.ogrid[:HIGH, :WIDE]
        picture[(x - at[0]) ** 2 + (y - at[1]) ** 2 < (EYE_BALL * 850) ** 2] = 0.05
    Image.fromarray((np.clip(np.concatenate([out, lines], 1), 0, 1) * 255).astype(np.uint8)).save(path)


# --- the files ---------------------------------------------------------------------------------------------------------

def whiskers():
    """Bent, tapering tubes of three sides: on the lips and over the eyes."""
    r = np.random.default_rng(5)
    points, normals, faces = [], [], []

    def grow(root, way, long_, bend, thick):
        across = unit(np.cross(way, V(0, 1, 0.1)))
        other = np.cross(way, across)
        first, steps = len(points), 9
        for step in range(steps + 1):
            t = step / steps
            middle = root + way * long_ * t + bend * long_ * t * t
            for corner in range(3):
                turn = corner / 3 * math.tau
                out = across * math.cos(turn) + other * math.sin(turn)
                points.append(middle + out * thick * (1 - t) ** 0.7)
                normals.append(out)
        for step in range(steps):
            for corner in range(3):
                a, b = first + step * 3 + corner, first + step * 3 + (corner + 1) % 3
                faces.extend([(a, b, a + 3), (b, b + 3, a + 3)])

    for side in (1, -1):
        m = V(side, 1, 1)
        for row in range(4):
            for column in range(4):
                # Finer and fewer on the cheek, where they lie before the face.
                fine = 1 - 0.18 * column
                if column == 3 and row % 2:
                    continue
                root = At(262 + column * 9 + r.uniform(-2, 2), 386 + row * 8 + column * 1.5, 0.036 + 0.004 * column) * m
                rise = 0.42 - row * 0.30 + r.uniform(-0.08, 0.08)
                way = unit(V(-side * 1.0, rise, -0.30 + 0.24 * column + r.uniform(-0.1, 0.1)))
                grow(root, way, r.uniform(0.085, 0.135), V(-side * 0.02, -0.12 + 0.08 * rise, 0.22), 0.0005 * fine)
        for hair in range(3):
            root = At(332 + hair * 9, 266 - hair * 3, 0.055) * m
            grow(root, unit(V(-side * 0.55, 0.9, -0.30 + 0.2 * hair)), r.uniform(0.07, 0.10), V(0, -0.05, 0.25), 0.0004)
    return np.array(points), np.array(normals), np.array(faces)


def write(path, points, normals, uvs, faces):
    path.parent.mkdir(parents=True, exist_ok=True)
    chunks, views, accessors = [], [], []
    for values, kind in ((points, "VEC3"), (normals, "VEC3"), (uvs, "VEC2"), (faces.reshape(-1), "SCALAR")):
        whole = kind == "SCALAR"
        data = np.asarray(values, "<u4" if whole else "<f4")
        accessor = {"bufferView": len(views), "componentType": 5125 if whole else 5126, "count": len(data), "type": kind}
        if len(views) == 0:
            accessor |= {"min": data.min(0).tolist(), "max": data.max(0).tolist()}
        views.append({"buffer": 0, "byteOffset": sum(map(len, chunks)), "byteLength": data.nbytes, "target": 34963 if whole else 34962})
        accessors.append(accessor)
        chunks.append(data.tobytes())
    tree = {
        "asset": {"version": "2.0", "generator": "rabbit.py"}, "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"mesh": 0, "name": path.stem}],
        "meshes": [{"name": path.stem, "primitives": [{"attributes": {"POSITION": 0, "NORMAL": 1, "TEXCOORD_0": 2}, "indices": 3}]}],
        "buffers": [{"byteLength": sum(map(len, chunks))}], "bufferViews": views, "accessors": accessors,
    }
    head = json.dumps(tree, separators=(",", ":")).encode()
    head += b" " * (-len(head) % 4)
    whole = b"".join(chunks)
    path.write_bytes(struct.pack("<IIIII", 0x46546C67, 2, 28 + len(head) + len(whole), len(head), 0x4E4F534A) + head + struct.pack("<II", len(whole), 0x004E4942) + whole)
    roundglb.settle(path)


def spread(values, hit, rounds):
    """Carries what is painted on over the bare rest of the picture, so a texel beside a seam holds its neighbour's."""
    values, hit = values.copy(), hit.copy()
    for _ in range(rounds):
        total, count = np.zeros_like(values), np.zeros(hit.shape)
        for dy, dx in ((0, 1), (1, 0), (0, -1), (-1, 0)):
            total += np.roll(values * hit[..., None], (dy, dx), (0, 1))
            count += np.roll(hit, (dy, dx), (0, 1))
        new = ~hit & (count > 0)
        values[new] = total[new] / count[new][:, None]
        hit |= new
    return values


def main():
    points, faces = thinned(*carve(), TRIANGLES)
    normals = slopes(points)
    a, b, c = (points[faces[:, k]] for k in range(3))
    if np.median(np.einsum("ij,ij->i", np.cross(b - a, c - a), normals[faces[:, 0]])) < 0:
        faces = faces[:, ::-1]
    coat = Coat(points, faces)
    if len(sys.argv) > 2 and sys.argv[1] == "--look":
        return look(points, normals, faces, sys.argv[2], coat)
    if len(sys.argv) > 3 and sys.argv[1] == "--match":
        return match(points, faces, coat, *sys.argv[2:4])

    atlas = xatlas.Atlas()
    atlas.add_mesh(points.astype(np.float32), faces.astype(np.uint32), normals.astype(np.float32))
    charts, packing = xatlas.ChartOptions(), xatlas.PackOptions()
    # Few seams: a lock that crosses one bends a little.
    charts.max_cost, charts.normal_seam_weight = 8.0, 1.0
    packing.padding, packing.resolution, packing.bruteForce = 6, PICTURE, True
    atlas.generate(charts, packing)
    known, faces, uvs = atlas[0]
    points, normals, faces = points[known], normals[known], faces.astype(np.int64)
    which, share = raster(uvs * PICTURE, np.zeros(len(uvs)), faces, PICTURE, PICTURE)
    hit, p = corners(points, faces, which, share)
    _, n = corners(normals, faces, which, share)
    n = unit(n)
    colour, grown, way = coat(p, n)

    # `way` as shares of the ways u and v grow on the triangle, which is how the shader puts it together again.
    a, b, c = (faces[:, k] for k in range(3))
    e, f, s, t = points[b] - points[a], points[c] - points[a], uvs[b] - uvs[a], uvs[c] - uvs[a]
    turned = np.sign(s[:, 0] * t[:, 1] - t[:, 0] * s[:, 1])[:, None]
    u = unit((e * t[:, 1:] - f * s[:, 1:]) * turned)[which[hit]]
    v = unit((f * s[:, :1] - e * t[:, :1]) * turned)[which[hit]]
    uv, du, dv = (np.einsum("ij,ij->i", *q) for q in ((u, v), (way, u), (way, v)))
    lie = np.stack([du - uv * dv, dv - uv * du], -1) / np.maximum(1 - uv * uv, 0.05)[:, None]
    texels = np.zeros((PICTURE, PICTURE, 6))
    texels[hit] = np.concatenate([colour, grown[:, None], np.clip(lie, -1, 1) * 0.5 + 0.5], 1)
    texels = spread(texels, hit, 8)
    # The way is rounded up or down by chance, so the mean of a few texels is finer than one of them can be.
    chance = np.full(texels.shape, 0.5)
    chance[..., 4:] = np.random.default_rng(1).random(texels.shape[:2] + (2,))
    bytes_ = (np.clip(texels, 0, 1) * 255 + chance).astype(np.uint8)
    pictures = DEMO / "assets/image"
    pictures.mkdir(parents=True, exist_ok=True)
    Image.fromarray(bytes_[..., :3]).save(pictures / "rabbit.jpg", quality=92, subsampling=0)
    Image.fromarray(bytes_[::2, ::2, 3:]).save(pictures / "rabbit-coat.png", optimize=True)

    def vector(q):
        return "Vector3.new(" + ", ".join(f"{w:.5g}" for w in q) + ")"

    hairs, out, ends = whiskers()
    write(DEMO / "assets/mesh/rabbit.glb", points, normals, uvs, faces)
    write(DEMO / "assets/mesh/whiskers.glb", hairs, out, np.zeros((len(hairs), 2)), ends)
    boxes = {}
    for name, mesh in (("Skin", points), ("Whiskers", hairs)):
        low, high = mesh.min(0), mesh.max(0)
        boxes[name] = f"{{ Middle = {vector((low + high) / 2)}, Size = {vector(high - low)} }}"
    (DEMO / "libraries/FurRabbit").mkdir(parents=True, exist_ok=True)
    (DEMO / "libraries/FurRabbit/Measures.luau").write_text("\n".join([
        "--!strict", "-- Made by source/rabbit.py. Do not edit. Lengths are for a rabbit one unit tall.", "", "return {",
        *(f"\t{name} = {box}," for name, box in boxes.items()),
        f"\tHair = {HAIR},", f"\tEye = {vector(EYES[-1])},", f"\tEyeRadius = {EYE_BALL},",
        "\t-- The eye of the portrait the shape was made after, and what it looks at.",
        f"\tPortrait = {{ From = {vector(EYE)}, To = {vector(EYE - BACK * AWAY)}, FieldOfView = {math.degrees(FIELD):.4g} }},", "}", "",
    ]))
    print(f"{len(faces)} triangles, {len(points)} corners, {atlas.chart_count} charts, {hit.mean():.0%} of the picture used")


if __name__ == "__main__":
    main()
