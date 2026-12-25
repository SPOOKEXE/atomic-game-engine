# /// script
# requires-python = ">=3.11"
# dependencies = ["numpy", "scipy", "pillow", "embreex"]
# ///
"""Paints the gloves, bakes the light of the windows on them and writes both hands as .glb.

    uv run tex.py right|left <low.npz of the right one> <of the left> <folder of ../dump.luau> <body.npy, as for ../light.py> <DemoAssets/rally> [out.npz]

Run it once for every hand. glove-cloth-<hand>.png has the material's tone, its dirt, how open the place is (above 0.75: how
yellowed) and how deep a crease; glove-light-<hand>.png has what the place sees of the windscreen, the left and the right
window, as the root of the ratio over 2.6. The bones are those that RallyCockpit/Worn.luau turns; it prints the middle of the
mesh as a right one, which stands there too.
"""

import sys
from pathlib import Path

import numpy as np
from scipy.spatial import cKDTree

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import itertools

import shape
from pack import (
    R,
    bent,
    cabin,
    noise,
    paint,
    paint_light,
    posed,
    quat,
    raster,
    rays,
    scene_of,
    spread,
    write,
)
from shape import ACROSS as AC
from shape import APART, ARM, END, FINGERS, cone, creases, folds, wear
from shape import FRONT as FR
from shape import THUMB as THUMB_LINE
from shape import WRIST as W
from shape import hem as hem_at

which, *low = sys.argv[1:4]
folder, body, out = sys.argv[4:7]
wear(which)
SIDES = {"right": (1, 2), "left": (-1, 9)}
both = {name: np.load(file) for name, file in zip(SIDES, low, strict=True)}
v, n, f, uv = (both[which][k] for k in ("v", "n", "f", "uv"))


# ---- cloth
# What of the third channel is how open a place is; above it stands how yellow it has become.
OPEN = 0.75
# How deep a crease the fourth channel holds, in metres; 1 is no crease.
DEEP = 0.002
p, q, on = raster(v, n, f, uv, 1024)
own = scene_of(v[f])
place = p + shape.SHAPE["seed"]
ao = rays(own, p, q, 64, 0.030)
fine = rays(own, p, q, 48, 0.007)
rel = p - W
down = rel @ ARM
ang = np.arctan2(rel @ FR, rel @ AC)
rad = np.hypot(rel @ FR, rel @ AC)
# Half of the scale is the canvas, the rest is for the piping.
tone = 0.50 * (
    1 + 0.10 * (noise(place * 260) - 0.5) + 0.12 * (noise(place * 60) - 0.5) + 0.14 * (noise(place * 18 + 9) - 0.5)
)
tone *= (0.45 + 0.55 * R(0.25, 0.95, fine)) * (0.60 + 0.40 * R(0.35, 0.9, ao))
tone *= 1 + 0.10 * R(0.9, 1, fine) * R(0.45, 0.8, noise(place * 48 + 3))  # rubbed pale on the crests
# Grime stays in the hollows of the folds and in every crease, and the ridges are rubbed light.
high, crease = folds(p) * 1000, creases(p)
tone *= 1 + 0.16 * R(0.6, 3.2, high) - 0.26 * R(-0.2, -2.2, high)
tone *= 1 - 0.42 * R(-0.00010, -0.00065, crease)
# Work has soiled the leather in broad places without an edge. It is laid here and not in the shader, which only knows a place
# by its picture and would jump where two charts meet.
tone *= 1 - 0.40 * R(0.36, 0.74, noise(place * 19 + 5) * 0.6 + noise(place * 61 + 17) * 0.4)
tone *= 0.93 + 0.14 * R(0.35, 0.70, noise(place * 43 + 23) * 0.6 + noise(place * 130 + 7) * 0.4)
tone *= 1 - 0.10 * R(0.55, 0.80, noise(place * 420) * 0.5 + noise(place * 230 + 3) * 0.5)


def seam(d, width=0.0015, depth=0.52):
    """Two pieces of canvas sewn together: a soft groove."""
    global tone
    tone = tone * (1 - depth * np.exp(-((d / width) ** 2)))


def beside(points, reach=0.006):
    """How far every place lies from a line that is drawn over the skin near `points`, 9 beyond `reach`, and how far along it."""
    points = np.array(points)
    t = np.linspace(0, len(points) - 1, 400)
    line = np.stack([np.interp(t, np.arange(len(points)), points[:, k]) for k in range(3)], 1)
    # Drawn soft, then laid on the skin, twice, so that it neither jumps over a fold nor cuts a corner.
    for _ in range(3):
        for _ in range(60):
            line[1:-1] = 0.5 * line[1:-1] + 0.25 * (line[2:] + line[:-2])
        line = skin.data[skin.query(line, 12)[1]].mean(1)
    line = np.stack([np.interp(np.linspace(0, 1, 4000), np.linspace(0, 1, 400), line[:, k]) for k in range(3)], 1)
    away, at = cKDTree(line).query(p, distance_upper_bound=reach)
    along = np.concatenate([[0], np.cumsum(np.linalg.norm(np.diff(line, axis=0), axis=1)), [0]])
    return np.where(np.isfinite(away), away, 9), along[at]


def thread(d, along, pitch=0.0044):
    """Stitches as long as a pixel of the driver's view can show, on a line that lies `d` away."""
    return np.exp(-((d / 0.00055) ** 4)) * R(-0.35, 0.05, np.sin(along * 2 * np.pi / pitch))


def beside_bone(joints):
    """Of every place: how far round a finger's bones it lies from the outside, in radians and in metres, and how far along."""
    best = np.full(len(p), 9.0)
    turn, wide, along, before = np.zeros(len(p)), np.ones(len(p)), np.zeros(len(p)), 0.0
    for (a, r0), (b, r1) in itertools.pairwise(joints):
        way = b - a
        far = np.linalg.norm(way)
        t = np.clip(((p - a) @ way) / far**2, 0, 1)
        off = p - a - t[:, None] * way
        r = np.linalg.norm(off, axis=1)
        out = (a + b) * [1, 0, 1]
        out = out - way * (out @ way) / far**2
        out /= np.linalg.norm(out)
        side = np.cross(way / far, out)
        near = r - (r0 + (r1 - r0) * t)
        new = near < best
        best[new] = near[new]
        turn[new] = np.arctan2(off @ side, off @ out)[new]
        wide[new], along[new] = r[new], (before + t * far)[new]
        before += far
    return best, turn, wide, along


skin = cKDTree(p[:: max(len(p) // 200000, 1)])
cuff = down > 0.02
last = hem_at(p)  # where the hem is there
# The hem is folded over once and sewn down.
seam(np.where(cuff, down - (last - 0.0110), 9), 0.0013, 0.40)
back = (q[:, 0] > 0.35) & (p[:, 0] > 0.024) & (down < -0.004)
for y in (0.0010,):
    to = p[:, 2]
    seam(np.where(back & (to < 0.036), p[:, 1] - (y * (1 - 0.35 * R(0, 0.05, to))), 9))
seam(np.where((q[:, 0] > 0.1) & (down < 0), p[:, 2] - (-0.013 + 0.002 * np.cos(p[:, 1] * 90)), 9), 0.0012, 0.28)
# Every finger is sewn of a back and a front: a seam down each side of it, and one round its root.
hand = down < -0.004
nearest = np.full(len(p), 9.0)
stitch = np.where(cuff, thread(down - (last - 0.0082), ang * rad), 0)
for joints in [*FINGERS, THUMB_LINE]:
    best, turn, wide, along = beside_bone(joints)
    own = hand & (best < np.minimum(nearest, 0.004)) & (along > 0.016)
    nearest = np.minimum(nearest, best)
    side = np.where(own, abs(abs(turn) - 1.25) * wide, 9)
    seam(side, 0.0014, 0.50)
    stitch = np.maximum(stitch, 0.8 * thread(side - 0.0024, along))
    seam(np.where(own, abs(along - 0.0175), 9), 0.0011, 0.35)
# The outer seam, a narrow welt with a row of stitches beside it: from the hem along the thumb's side of the cuff to the skin between thumb and finger, and a branch that goes
# round the root of the thumb and out along it.
line = [(END + 0.004, -1.45, 0.060), (0.075, -1.50, 0.051), (0.040, -1.62, 0.043), (0.008, -1.80, 0.037)]
hem = [W + ARM * d + (AC * np.cos(a) + FR * np.sin(a)) * r for d, a, r in line]
cord, run = beside([*hem, [0.024, 0.012, 0.054], [0.024, 0.030, 0.038], [0.022, 0.040, 0.020]])
low_side = np.array([0.0, -0.80, 0.60])
branch = [[0.026, 0.004, 0.062], [0.016, -0.010, 0.066], *(a + low_side * r for a, r in THUMB_LINE[1:])]
other, along = beside(branch)
cord, run = np.minimum(cord, other), np.where(other < cord, along, run)
seam(cord, 0.0030, 0.40)
stitch = np.maximum(stitch, thread(cord - 0.0030, run))
cord = np.exp(-((cord / 0.0012) ** 4))
# The welt is of the same hide, rubbed a little paler; what is left of the thread has greyed too.
tone = tone * (1 - cord) + cord * (0.60 - 0.22 * noise(place * 160))
worn_thread = stitch * (0.55 + 0.45 * noise(place * 90 + 11))
tone = tone * (1 - worn_thread) + worn_thread * 0.66
# The hem's edge is rubbed pale here and there.
tone *= 1 + 0.18 * np.where(cuff, np.exp(-(((down - last + 0.002) / 0.002) ** 2)), 0) * R(0.45, 0.65, noise(place * 55 + 2))
a = np.degrees(np.arctan2(-p[:, 2], p[:, 0])) % 360
grip = np.hypot(p[:, 0], p[:, 2])
tips = R(50, 135, a) * (a < 230) * (grip < 0.05) * (down < -0.01)
thumb = R(0.008, 0.018, p[:, 1]) * R(0.016, 0.026, p[:, 2]) * R(0.016, -0.020, p[:, 0]) * (down < -0.02)
hold = R(0.026, 0.0165, grip)
palm = R(0.1, -0.5, q[:, 0]) * R(0.012, -0.012, down) * 0.8
# What the palm has picked up creeps over the knuckles and the thumb's root, broad and soft, and thins out to the wrist.
creep = R(-0.015, -0.075, down) * R(0.36, 0.62, noise(place * 19 + 40) * 0.7 + noise(place * 62 + 8) * 0.3)
dirt = (
    0.12
    + 0.42 * creep
    + 0.85
    * np.maximum(np.maximum(tips, thumb * 0.85), np.maximum(hold, palm))
    * (0.25 + 0.75 * R(0.30, 0.62, noise(place * 85 + 4) * 0.5 + noise(place * 31) * 0.5))
    + 0.30 * R(0.45, 0.75, noise(place * 26 + 17) * 0.7 + noise(place * 110) * 0.3)
    + 0.22 * R(0.75, 0.25, fine)
    + 0.40 * R(0.030, 0.0, last - down) * R(0.30, 0.65, noise(place * 27 + 21))
)
# The outer edge has yellowed in patches where it rubs on the door and the belts.
rubs = np.zeros(len(p))
RUBS = {"right": ((-0.008, 0.35, 0.014, 0.40), (0.056, 0.10, 0.009, 0.35)), "left": ((0.082, -0.55, 0.012, 0.30),)}
for far, turn, long, wide in RUBS[which]:
    rubs = np.maximum(rubs, np.exp(-(((down - far) / long) ** 2) - ((ang - turn) / wide) ** 2))
rubs *= R(0.30, 0.55, noise(place * 70 + 31) * 0.6 + noise(place * 210 + 3) * 0.4)
rubs = R(0.12, 0.85, rubs) * (0.45 + 0.55 * R(0.35, 0.65, noise(place * 120 + 12)))
tone *= 1 + 0.16 * rubs
# Nobody has washed what is inside the hem, and no light gets there.
outward = (q @ FR) * np.sin(ang) + (q @ AC) * np.cos(ang)
inside = cuff & ((outward < -0.2) | (outward < 0.12) & (q @ ARM > 0.5) & (rad < 0.045) & (down < last - 0.006))
# Where the fingers close round the rim no light gets between.
tone *= 1 - 0.30 * R(0.029, 0.0175, grip) * (down < -0.005)
tone = np.where(inside, tone * 0.7, tone)
dirt = np.where(inside, 0.7, dirt)
dirt = np.clip(dirt * (0.8 + 0.4 * noise(place * 300)) * (1 - 0.6 * cord), 0, 1)
tone = np.clip(tone, 0, 1)
paint(
    f"{out}/glove-cloth-{which}.png",
    spread(on, np.stack([tone, dirt, OPEN * ao + (1 - OPEN) * rubs * R(0.8, 1.0, ao), 1 + crease / DEEP], 1)),
)

# ---- light of the windows, with the hands at the wheel
frames, solid = cabin(folder, body, range(2, 16))


def placed(x, m, side, first):
    palm, cuff = frames[f"Piece{first}"], frames[f"Piece{first + 6}"]
    flip = np.array([side, 1, 1])
    back = -ARM * flip
    across = np.cross([0, 1, 0], back)
    across /= np.linalg.norm(across)
    rest = np.stack([across, np.cross(back, across), back], 1)
    return posed(x * flip, m * flip, palm, W * flip, R(-0.012, 0.045, (x - W) @ ARM), quat(palm[0].T @ cuff[0] @ rest.T))


for name, (side, first) in SIDES.items():
    one = both[name]
    solid.append(placed(one["v"], one["n"], side, first)[0][one["f"]])
scene = scene_of(np.concatenate(solid))
p, q, on = raster(v, n, f, uv, 512)
side, slot = SIDES[which]
paint_light(f"{out}/glove-light-{which}.png", scene, *placed(p, q, side, slot), on)

# ---- the meshes: a vertex for every place in the pictures
flat, places = f.reshape(-1), uv.reshape(-1, 2)
same = np.concatenate([flat[:, None], np.round(places * 16384).astype(int)], 1)
_, first, order = np.unique(same, axis=0, return_index=True, return_inverse=True)
v, n, uv, f = v[flat[first]], n[flat[first]], places[first] * [1, -1] + [0, 1], order.reshape(-1, 3)


def min_over(joints):
    """How far every point of the mesh lies from the skin of these bones."""
    return np.min([cone(v, a, b, r0, r1) for (a, r0), (b, r1) in itertools.pairwise(joints)], 0)


KNUCKLES, OUTER, THUMB = np.array([0.034, 0, -0.005]), np.array([0.001, 0, -0.037]), np.array([0.012, 0.004, 0.046])
BONES = [
    ("Hand", -1, W),
    ("Half", 0, W),
    ("Cuff", 0, W),
    ("Knuckles", 0, KNUCKLES),
    ("Outer", 3, OUTER),
    ("Thumb", 0, THUMB),
]
down = (v - W) @ ARM
joints, weights = bent(R(-0.012, 0.045, down), 0, 1, 2)
hand = down < -0.015
around = np.arctan2(-v[:, 2], v[:, 0])
around = np.where(around < -1.8, around + 2 * np.pi, around)  # the tips come round to the near side
# What is nearer to the thumb's bones than to a finger's goes with the thumb, wherever it lies.
thumb = min_over(THUMB_LINE[1:])
others = np.min([min_over(joints[1:]) for joints in FINGERS], 0)
thumb = (thumb < np.maximum(others, APART - thumb)) * hand
finger = R(0.060, 0.050, np.hypot(v[:, 0], v[:, 2])) * hand * (1 - thumb)
near, far = R(0.1, 0.8, around) * finger, R(1.3, 1.9, around) * finger
root = R(0, 0.022, (v - THUMB) @ [-0.90, 0.30, -0.31]) * thumb
for on, first, last, share in ((near > 0, 0, 3, near), (far > 0, 3, 4, far), (root > 0, 0, 5, root)):
    joints[on], weights[on] = [first, last], np.stack([1 - share, share], 1)[on]
middle = (v.max(0) + v.min(0)) / 2
write(f"{out}/glove-{which}.glb", v, n, uv, f, side, middle, BONES, joints, weights)
if len(sys.argv) > 7:
    # The hand at the wheel is for the shade it throws on the sleeves.
    np.savez(sys.argv[7], middle=middle, f=f, at=placed(v, n, side, slot)[0])
