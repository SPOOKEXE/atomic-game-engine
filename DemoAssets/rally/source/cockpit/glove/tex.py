# /// script
# requires-python = ">=3.11"
# dependencies = ["numpy", "scipy", "pillow", "embreex"]
# ///
"""Paints the gloves, bakes the light of the windows on them and writes both hands as .glb.

    uv run tex.py <low.npz> <folder of ../dump.luau> <body.npy, as for ../light.py> <DemoAssets/rally> [out.npz]

The pictures: glove-cloth.png has the material's tone, its dirt, how open the place is, and in its fourth channel how
far it lies up the arm; glove-light-<hand>.png has what the
place sees of the windscreen, the left and the right window, as the root of the ratio over 2.6. The bones are those that
RallyCockpit/Worn.luau turns; it prints the middle of the right mesh, which stands there too.
"""

import sys
from pathlib import Path

import numpy as np
from scipy.spatial import cKDTree

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import itertools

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
from shape import ALONG, APART, ARM, BACK, END, FINGERS, cone
from shape import FRONT as FR
from shape import KNUCKLES as BEHIND
from shape import THUMB as THUMB_LINE
from shape import WRIST as W

low, folder, body, out = sys.argv[1:5]
z = np.load(low)
v, n, f, uv = z["v"], z["n"], z["f"], z["uv"]


# ---- cloth
p, q, on = raster(v, n, f, uv, 1024)
own = scene_of(v[f])
ao = rays(own, p, q, 64, 0.030)
fine = rays(own, p, q, 48, 0.007)
rel = p - W
down = rel @ ARM
ang = np.arctan2(rel @ FR, rel @ AC)
rad = np.hypot(rel @ FR, rel @ AC)
# Half of the scale is the canvas, the rest is for the piping.
tone = 0.50 * (1 + 0.10 * (noise(p * 260) - 0.5) + 0.12 * (noise(p * 60) - 0.5) + 0.14 * (noise(p * 18 + 9) - 0.5))
tone *= (0.45 + 0.55 * R(0.25, 0.95, fine)) * (0.60 + 0.40 * R(0.35, 0.9, ao))
tone *= 1 + 0.10 * R(0.9, 1, fine) * R(0.45, 0.8, noise(p * 48 + 3))  # rubbed pale on the crests


def seam(d, width=0.0015, depth=0.52):
    """Two pieces of canvas sewn together: a soft groove."""
    global tone
    tone = tone * (1 - depth * np.exp(-((d / width) ** 2)))


def beside(points, reach=0.006):
    """How far every place lies from a line that is drawn over the skin near `points`; 9 beyond `reach`."""
    points = np.array(points)
    t = np.linspace(0, len(points) - 1, 400)
    line = np.stack([np.interp(t, np.arange(len(points)), points[:, k]) for k in range(3)], 1)
    # Drawn soft, then laid on the skin, twice, so that it neither jumps over a fold nor cuts a corner.
    for _ in range(3):
        for _ in range(60):
            line[1:-1] = 0.5 * line[1:-1] + 0.25 * (line[2:] + line[:-2])
        line = skin.data[skin.query(line, 12)[1]].mean(1)
    line = np.stack([np.interp(np.linspace(0, 1, 4000), np.linspace(0, 1, 400), line[:, k]) for k in range(3)], 1)
    away = cKDTree(line).query(p, distance_upper_bound=reach)[0]
    return np.where(np.isfinite(away), away, 9)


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
# The hem is folded over once and sewn down.
seam(np.where(cuff, down - (END - 0.0150), 9), 0.0010, 0.45)
back = (q[:, 0] > 0.35) & (p[:, 0] > 0.024) & (down < -0.004)
for y in (0.0010,):
    to = p[:, 2]
    seam(np.where(back & (to < 0.036), p[:, 1] - (y * (1 - 0.35 * R(0, 0.05, to))), 9))
seam(np.where((q[:, 0] > 0.1) & (down < 0), p[:, 2] - (-0.013 + 0.002 * np.cos(p[:, 1] * 90)), 9), 0.0012, 0.28)
# Every finger is sewn of a back and a front: a seam down each side of it, and one round its root.
hand = down < -0.004
nearest = np.full(len(p), 9.0)
stitch = np.zeros(len(p))
for joints in [*FINGERS, THUMB_LINE]:
    best, turn, wide, along = beside_bone(joints)
    own = hand & (best < np.minimum(nearest, 0.004)) & (along > 0.016)
    nearest = np.minimum(nearest, best)
    side = np.where(own, abs(abs(turn) - 1.25) * wide, 9)
    seam(side, 0.0012, 0.50)
    stitch = np.maximum(stitch, np.exp(-(((side - 0.0017) / 0.0004) ** 2)) * (np.sin(along * 2 * np.pi / 0.0032) > -0.2))
    seam(np.where(own, abs(along - 0.0175), 9), 0.0011, 0.35)
tone = tone * (1 + 0.45 * stitch)
# The pale piping: from the hem along the thumb's side of the cuff to the skin between thumb and finger, and a branch that goes
# round the root of the thumb and out along it.
up = AC * np.cos(0.55) + FR * np.sin(0.55)
hem = [W + ARM * END + up * 0.055, W + ARM * 0.07 + up * 0.046, W + ARM * 0.03 + up * 0.040, W + up * 0.034]
cord = beside([*hem, [0.024, 0.012, 0.054], [0.024, 0.030, 0.038], [0.022, 0.040, 0.020]])
low_side = np.array([0.0, -0.80, 0.60])
branch = [[0.026, 0.004, 0.062], [0.016, -0.010, 0.066], *(a + low_side * r for a, r in THUMB_LINE[1:])]
cord = np.minimum(cord, beside(branch))
# A second one crosses the back of the hand, where the cuff is sewn on.
wrist = np.where(abs(down) < 0.05, abs(down + 0.0285), 9)
seam(cord, 0.0022, 0.35)
seam(wrist, 0.0018, 0.45)
cord = np.exp(-((cord / 0.00105) ** 4))
tone = tone * (1 - cord) + cord * (0.98 - 0.12 * noise(p * 160))
# Two slanted bars and a line under them, printed on the outer side of the cuff and half rubbed off.
s, t = (ang - 1.25) * rad, down - 0.062
bars = np.maximum(R(0.0034, 0.0029, abs(s + 0.45 * t + 0.0052)), R(0.0034, 0.0029, abs(s + 0.45 * t - 0.0052))) * R(
    0.0112, 0.0106, abs(t)
)
bars = np.maximum(bars, R(0.0014, 0.0010, abs(t - 0.0165)) * R(0.0125, 0.0120, abs(s)))
bars *= cuff
# A small patch on the outer edge of the hand, most of it worn off.
s, t = (p - BEHIND) @ BACK - 0.043, (p - BEHIND) @ ALONG + 0.017
patch = R(0.0098, 0.0092, abs(s + 0.25 * t)) * R(0.0112, 0.0106, abs(t - 0.2 * s)) * (q[:, 0] > 0.2) * (down < -0.01)
bars = np.maximum(bars, patch * 0.8)
bars *= R(0.22, 0.46, noise(p * 130) * 0.6 + noise(p * 420) * 0.4)
tone = tone * (1 - bars) + bars * 0.95
a = np.degrees(np.arctan2(-p[:, 2], p[:, 0])) % 360
grip = np.hypot(p[:, 0], p[:, 2])
tips = R(50, 135, a) * (a < 230) * (grip < 0.05) * (down < -0.01)
thumb = R(0.008, 0.018, p[:, 1]) * R(0.016, 0.026, p[:, 2]) * R(0.016, -0.020, p[:, 0]) * (down < -0.02)
hold = R(0.026, 0.0165, grip)
palm = R(0.1, -0.5, q[:, 0]) * (down < 0.0) * 0.8
# What the palm has picked up creeps over the knuckles and the thumb's root, broad and soft, and thins out to the wrist.
creep = R(-0.015, -0.075, down) * R(0.36, 0.62, noise(p * 19 + 40) * 0.7 + noise(p * 62 + 8) * 0.3)
dirt = (
    0.06
    + 0.42 * creep
    + 0.85
    * np.maximum(np.maximum(tips, thumb * 0.85), np.maximum(hold, palm))
    * (0.25 + 0.75 * R(0.30, 0.62, noise(p * 85 + 4) * 0.5 + noise(p * 31) * 0.5))
    + 0.15 * R(0.52, 0.80, noise(p * 26 + 17) * 0.7 + noise(p * 110) * 0.3)
    + 0.22 * R(0.75, 0.25, fine)
    + 0.40 * R(0.030, 0.0, END - down) * R(0.30, 0.65, noise(p * 27 + 21))
)
# Nobody has washed what is inside the hem, and no light gets there.
inside = cuff & ((q @ FR) * np.sin(ang) + (q @ AC) * np.cos(ang) < -0.2) | (cuff & (q @ ARM > 0.5) & (down < END - 0.006))
# Where the fingers close round the rim no light gets between.
tone *= 1 - 0.65 * R(0.029, 0.0175, grip) * (down < -0.005)
tone = np.where(inside, tone * 0.7, tone)
dirt = np.where(inside, 0.7, dirt)
dirt = np.clip(dirt * (0.8 + 0.4 * noise(p * 300)) * (1 - 0.6 * np.maximum(cord, bars)), 0, 1)
tone = np.clip(tone, 0, 1)
# How far up the arm from the wrist's seam a place lies: 1 on the hand, 0 from 7 cm on. The shader makes the strap, the cuff and
# the suit's cloth of it, so half a step is thrown in by chance: a line along whole steps would be a staircase.
way = 1 - (down + 0.0285) / 0.070
way = np.where((way > 0) & (way < 1), np.clip(way + (np.random.default_rng(7).random(len(way)) - 0.5) / 255, 0, 0.994), np.clip(way, 0, 1))
paint(out + "/glove-cloth.png", spread(on, np.stack([tone, dirt, ao, way], 1)))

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


for side, first in ((1, 2), (-1, 9)):
    solid.append(placed(v, n, side, first)[0][f])
scene = scene_of(np.concatenate(solid))
p, q, on = raster(v, n, f, uv, 512)
for side, first, name in ((1, 2, "right"), (-1, 9, "left")):
    paint_light(f"{out}/glove-light-{name}.png", scene, *placed(p, q, side, first), on)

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
write(out + "/glove-right.glb", v, n, uv, f, 1, middle, BONES, joints, weights)
write(out + "/glove-left.glb", v, n, uv, f, -1, middle, BONES, joints, weights)
if len(sys.argv) > 5:
    # The hands at the wheel are for the shade they throw on the sleeves.
    at = {name: placed(v, n, side, first)[0] for side, first, name in ((1, 2, "right"), (-1, 9, "left"))}
    np.savez(sys.argv[5], v=v, n=n, uv=uv, f=f, **at)
