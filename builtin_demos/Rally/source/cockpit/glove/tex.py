# /// script
# requires-python = ">=3.11"
# dependencies = ["numpy", "scipy", "pillow", "embreex"]
# ///
"""Paints the gloves, bakes the light of the windows on them and writes both hands as .glb.

    uv run tex.py right|left <low.npz of the right one> <of the left> <folder of ../dump.luau> <body.npy, as for ../light.py> <builtin_demos/Rally/assets> [out.npz]

Run it once for every hand. glove-cloth-<hand>.png has the material's tone, its dirt (above a half: of cloth, below: of leather), how open the place is (above 0.75: how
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
from shape import APART, ARM, END, cone, creases, folds, wear
from shape import FRONT as FR
from shape import WRIST as W
from shape import hem as hem_at

which, *low = sys.argv[1:4]
folder, body, out = sys.argv[4:7]
wear(which)
FINGERS, THUMB_LINE = shape.FINGERS, shape.THUMB
SIDES = {"right": (1, 2), "left": (-1, 9)}
# How much smaller the pad is, in millimetres.
# The left hand has lost its pad: from the seat its edge cut the pad to a yellow slit.
PADS = {"right": 0.0, "left": 60.0}
both = {name: np.load(file) for name, file in zip(SIDES, low, strict=True)}
v, n, f, uv = (both[which][k] for k in ("v", "n", "f", "uv"))


# ---- cloth
# From where the pieces of the back of the hand are measured, along it and across.
SEWN_AT = np.array([0.036, 0.002, -0.006])
BACK = (W - SEWN_AT) / np.linalg.norm(W - SEWN_AT)
ALONG = np.array([0, 1, 0]) - BACK * BACK[1]
ALONG /= np.linalg.norm(ALONG)
# What of the third channel is how open a place is; above it stands how yellow it has become.
OPEN = 0.75
# How deep a crease the fourth channel holds, in metres; 1 is no crease.
DEEP = 0.002
p, q, on = raster(v, n, f, uv, 1024)
alone = scene_of(v[f])
place = p + shape.SHAPE["seed"]
ao = rays(alone, p, q, 64, 0.030)
fine = rays(alone, p, q, 48, 0.007)


def skin_of(points, joints):
    """How far each point lies from the skin of these bones."""
    return np.min([cone(points, a, b, r0, r1) for (a, r0), (b, r1) in itertools.pairwise(joints)], 0)


def blind_ends(p, open_):
    """1 where a finger's blunt end sees nothing but the thumb a few millimetres before it. As soon as the hand opens a little these
    ends look at the driver, so what they would see without the thumb counts."""
    round_rim = np.degrees(np.arctan2(-p[:, 2], p[:, 0])) % 360
    ends = R(185, 200, round_rim) * R(275, 262, round_rim) * (np.hypot(p[:, 0], p[:, 2]) < 0.050)
    ends = ends * (np.min([skin_of(p, joints[4:]) for joints in FINGERS], 0) < skin_of(p, THUMB_LINE[1:]))
    return ends * R(0.80, 0.55, open_)


blind = blind_ends(p, ao)
ao, fine = ao + (0.80 - ao) * blind, fine + (0.90 - fine) * blind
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
tone *= 1 + 0.09 * R(0.6, 3.2, high) - 0.15 * R(-0.2, -2.2, high)
crease = 0.82 * crease
tone *= 1 - 0.20 * R(-0.00010, -0.00065, crease)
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
    return np.where(np.isfinite(away), away, 9), along[at], line[np.minimum(at, len(line) - 1)]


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
# A seam goes round the root of every finger.
hand = down < -0.004
nearest = np.full(len(p), 9.0)
stitch = np.where(cuff, thread(down - (last - 0.0082), ang * rad), 0)
for joints in [*FINGERS, THUMB_LINE]:
    best, _, _, along = beside_bone(joints)
    own = hand & (best < np.minimum(nearest, 0.004)) & (along > 0.016)
    nearest = np.minimum(nearest, best)
    seam(np.where(own, abs(along - 0.0175), 9), 0.0011, 0.35)
# The outer seam, a narrow welt with a row of stitches beside it: from the hem along the thumb's side of the cuff to the skin between thumb and finger, and a branch that goes
# out along the thumb.
line = [(END + 0.004, -1.45, 0.041), (0.040, -1.50, 0.038), (0.022, -1.62, 0.033), (0.006, -1.80, 0.028)]
hem = [W + ARM * d + (AC * np.cos(a) + FR * np.sin(a)) * r for d, a, r in line]
cord, run, _ = beside([*hem, [0.024, 0.012, 0.054], [0.024, 0.030, 0.038], [0.022, 0.040, 0.020]])
# Out along the thumb it lies at the edge that is turned away from the rim.
edge_way, branch = np.array([0.80, 0.25, 0.55]), [[0.024, 0.012, 0.054]]
for k in range(2, 6):
    way = THUMB_LINE[k][0] - THUMB_LINE[k - 1][0]
    aside = edge_way - way * (edge_way @ way) / (way @ way)
    branch.append(THUMB_LINE[k][0] + aside / np.linalg.norm(aside) * THUMB_LINE[k][1])
thumb_cord, thumb_run, thumb_at = beside(branch)
# On its side towards the eye.
inner = ((p - thumb_at) @ np.array([-0.60, 0.0, 0.80]) > 0) * (thumb_cord < cord)
row = np.maximum(thread(cord - 0.0030, run) * (thumb_cord >= cord) * (p[:, 1] < 0.016), thread(thumb_cord - 0.0030, thumb_run) * inner)
cord = np.minimum(cord, thumb_cord)
# The welt and its thread are of the hide's own tone, years of dirt have seen to that: they show by the shadow beside them.
welt = cord
plain = tone.copy()
seam(cord, 0.0030, 0.46)
# One row, for two of them seen from the side break into dots.
stitch = np.maximum(stitch, row)
cord = np.exp(-((cord / 0.0012) ** 4))
tone = tone * (1 - cord) + cord * plain * (1.10 - 0.16 * noise(place * 160))
worn_thread = 0.33 * stitch * (0.35 + 0.65 * noise(place * 90 + 11))
tone = tone * (1 - worn_thread) + worn_thread * 0.60
# The hem's edge is rubbed pale here and there.
tone *= 1 + 0.18 * np.where(cuff, np.exp(-(((down - last + 0.002) / 0.002) ** 2)), 0) * R(0.45, 0.65, noise(place * 55 + 2))
a = np.degrees(np.arctan2(-p[:, 2], p[:, 0])) % 360
grip = np.hypot(p[:, 0], p[:, 2])
# A finger's end is dark on the pad that holds the rim, and cleaner the further its skin lies off it. No line may end the dark:
# the eye sees these ends from close by.
tips = R(50, 135, a) * R(262, 212, a) * (0.30 + 0.70 * R(0.034, 0.022, grip)) * (grip < 0.05) * (down < -0.01)
thumb = R(0.008, 0.018, p[:, 1]) * R(0.016, 0.026, p[:, 2]) * R(0.016, -0.020, p[:, 0]) * (down < -0.02)
hold = 0.6 * R(0.026, 0.0165, grip)
palm = R(0.1, -0.5, q[:, 0]) * R(0.012, -0.012, down) * 0.8
# What the palm has picked up creeps over the knuckles and the thumb's root, broad and soft, and thins out to the wrist.
creep = R(-0.015, -0.075, down) * R(0.36, 0.62, noise(place * 19 + 40) * 0.7 + noise(place * 62 + 8) * 0.3)
dirt = (
    0.12
    + 0.42 * creep
    + 0.85
    * np.maximum(np.maximum(tips, thumb * 0.30), np.maximum(hold, palm))
    * (0.55 + 0.45 * R(0.20, 0.75, noise(place * 85 + 4) * 0.4 + noise(place * 31) * 0.6))
    + 0.30 * R(0.45, 0.75, noise(place * 26 + 17) * 0.7 + noise(place * 110) * 0.3)
    + 0.22 * R(0.75, 0.25, fine)
    + 0.40 * R(0.030, 0.0, last - down) * R(0.30, 0.65, noise(place * 27 + 21))
)


# ---- what it is sewn of
def edge(d, wide=0.35):
    """1 inside a piece whose border lies `d` millimetres away, inwards positive."""
    return R(-wide, wide, d)


def sewn(d, along, off=1.7):
    """The border of a piece: a dark step on its outside and stitches on it."""
    global tone, height
    tone = tone * (1 - 0.55 * np.exp(-(((d + 0.9) / 0.9) ** 2)))
    ink = 0.33 * thread((d - off) / 1000, along) * (0.6 + 0.4 * noise(place * 90 + 11))
    tone = tone * (1 - ink) + ink * np.clip(tone * 1.7 + 0.05, 0, 0.75)


s_, u_ = (p - SEWN_AT) @ BACK * 1000, (p - SEWN_AT) @ ALONG * 1000
wobble = 1.2 * (noise(place * 70 + 3) - 0.5)
height = -0.00085 * np.exp(-(((welt - 0.0021) / 0.0008) ** 2)) * (0.5 + 0.5 * noise(place * 110 + 3))
# The back of the hand is knitted: ribs from the knuckles to the cuff.
knit = np.minimum.reduce([s_ - 9 - 0.004 * u_**2, 25 + u_, 46 - u_, -down * 1000 + 3.0, (p[:, 0] - 0.0262) * 1000]) + wobble
# They run along the hand and lie side by side round it.
out_ = np.cross(ALONG, BACK)
out_ *= np.sign(out_[0])
round_ = np.arctan2(u_ - 6, (p - SEWN_AT) @ out_ * 1000 + 22) * 27
ribs = np.cos((round_ + 0.3 * wobble) * 2 * np.pi / 2.8)
rows = np.cos(s_ * 2 * np.pi / 2.4 + np.pi * (ribs > 0))
on_knit = edge(knit)
tone *= 1 + on_knit * (0.46 * (1 + 0.13 * ribs + 0.02 * rows) - 1)
height -= on_knit * 0.00022 * (1 - ribs)
# The cuff is heavy dark cloth.
canvas = edge(down * 1000 - 3.6 + 2.0 * wobble)
run_, cross_ = ang * 41 + down * 1000, ang * 41 - down * 1000
weave = np.sin(run_ * 2 * np.pi / 2.6) * np.sin(cross_ * 2 * np.pi / 2.6)
# Its yarn is uneven: thick places run some millimetres along it, both ways, wide enough for the driver's eye.
slub = noise(np.stack([run_ / 2.2, cross_ / 11, 0 * run_ + 2.0], 1)) + noise(np.stack([cross_ / 2.4, run_ / 10, 0 * run_ + 8.0], 1)) - 1
tone *= 1 + canvas * (0.56 * np.clip(1 + 0.13 * weave + 0.24 * slub, 0.4, 1.6) - 1)
# Pushed back by the wrist it lies in a few broad slanting folds, round on the back and with a steep dark side; none goes all the way
# round.
fan = down / 0.0235 + 0.85 * np.cos(ang - 0.6) + 1.5 * (noise(place * 13 + 6) - 0.5)
at_ = fan % 1
fold = R(0, 0.28, at_) * R(1, 0.28, at_)
under = np.exp(-((np.minimum(at_, 1 - at_) / 0.10) ** 2))
spent = canvas * R(0.012, 0.024, down) * R(0.006, 0.018, last - down) * (0.25 + 0.75 * R(0.32, 0.58, noise(np.stack([np.floor(fan) * 3.7, np.cos(ang) * 1.1, np.sin(ang) * 1.1], 1))))
tone *= 1 + spent * ((0.84 + 0.38 * fold) * (1 - 0.30 * under) - 1)
# Towards its hem it has the grey of the road and of the sleeve it closes on, or it ends like a pale bell.
tone *= 1 - canvas * 0.45 * R(0.004, 0.046, down)
height -= canvas * 0.00012 * (1 - weave) + spent * 0.0016 * (1 - fold)
# A strap of dark webbing lies round the wrist, where hand and cuff are sewn together.
band = np.minimum(down * 1000 + 1.0, 13.0 - down * 1000) + 0.5 * wobble
strap = edge(band)
tone = tone * (1 - strap) + strap * (0.105 + 0.034 * np.cos(down * 1000 * 2 * np.pi / 2.4) + 0.05 * noise(place * 150))
tone *= 1 - 0.55 * np.exp(-((band / 0.9) ** 2)) * (1 - strap)
height -= strap * 0.00016 * (1 - np.cos(down * 1000 * 2 * np.pi / 2.4))
sewn(knit, (s_ + u_) / 1000)
# A pad of pale leather over the outer bones, worn yellow, with a small tag at its corner.
pad = (
    np.minimum.reduce(
        [s_ - 14 + 0.10 * u_, 52 - s_, u_ + 1, (35 - 0.50 * (s_ - 14)) - u_, (p[:, 0] - 0.024) * 1000, 20 * q[:, 0]]
    )
    + 0.7 * wobble
)
SIZE = PADS[which]
pad = pad - SIZE
on_pad = edge(pad)
rubbed = 0.72 + 0.40 * R(0.30, 0.65, noise(place * 70 + 31) * 0.6 + noise(place * 210 + 3) * 0.4)
tone = tone * (1 - on_pad) + on_pad * 0.72 * rubbed * (0.45 + 0.55 * R(0.3, 0.9, ao))
height *= 1 - on_pad
sewn(pad, (s_ + u_) / 1000)
tag = on_pad * edge(np.minimum(2.6 - abs(s_ - 18.0 - SIZE), 5.0 - abs(u_ - 25.0 + SIZE)))
tone = tone * (1 - tag) + tag * 0.62
rubs = np.maximum(0.55 * on_pad * (0.6 + 0.4 * noise(place * 40 + 2)), tag)
woven = np.maximum(np.maximum(on_knit * (1 - on_pad), canvas), strap)
# Creases where the fingers bend: three lines over each joint, the middle one deep. The thumb has them at its knuckle, wide enough
# for the driver to see, and one more where it leaves the hand.
for joints in [*FINGERS, THUMB_LINE]:
    best, turn, wide, along = beside_bone(joints)
    reach = np.cumsum([0, *(np.linalg.norm(b[0] - a[0]) for a, b in itertools.pairwise(joints))])
    thumb_ = joints is THUMB_LINE
    for joint in (1, 3) if thumb_ else (2, 4):
        for off, deep in ((-0.0034, 0.6), (0, 1), (0.0036, 0.7)):
            line_at = along - reach[joint] - 1.25 * off - 0.0014 * np.sin(turn * 2.3 + joint + off * 900) - 0.0012 * wobble
            cut = (
                deep
                * np.exp(-((line_at / 0.00110) ** 2))
                * (best < 0.0035)
                * (1 if thumb_ else R(1.9, 1.1, abs(turn)))
                * (down < -0.004)
                * (1 - woven)
            )
            cut = cut * R(0.12, 0.50, noise(place * 105 + 7 * joint))
            tone *= 1 - 0.42 * cut
            height -= 0.00066 * cut
# Each finger is sewn of a back and a front: a seam runs down both its sides, with stitches on the back's edge. The knuckles are
# rubbed dark by what they knock against, and pale again on the very top.
for joints in FINGERS:
    best, turn, wide, along = beside_bone(joints)
    reach = np.cumsum([0, *(np.linalg.norm(b[0] - a[0]) for a, b in itertools.pairwise(joints))])
    here = (best < 0.0035) * (1 - woven) * R(reach[1] + 0.002, reach[1] + 0.008, along)
    sewn_at = (abs(turn) - 1.25 - 0.05 * np.sin(along * 260 + joints[0][0][1] * 900)) * wide
    # The hides' edges stand up together, with a shadow on either side.
    line = here * np.exp(-(((abs(sewn_at) - 0.00125) / 0.00085) ** 2))
    ink = here * thread(sewn_at + 0.0028, along) * (0.60 + 0.40 * noise(place * 90 + 11))
    tone *= 1 - 0.58 * line
    tone = tone * (1 - 0.60 * ink) + 0.60 * ink * np.clip(tone * 1.5 + 0.05, 0, 0.62)
    height -= 0.00080 * line
    # What the seam gathers stands up in small folds beside it.
    gather = here * np.exp(-(((abs(sewn_at) - 0.0036) / 0.0022) ** 2)) * np.maximum(np.cos((along + 0.002 * wobble) * 2 * np.pi / 0.0046), 0)
    tone *= 1 - 0.07 * gather
    height -= 0.00012 * gather
    for joint in (2, 4):
        off = np.hypot((along - reach[joint]) / 0.0085, turn / 0.95)
        rough_ = 0.6 * noise(place * 150 + 9) + 0.4 * noise(place * 420 + 2)
        knock = (best < 0.0035) * (1 - woven) * R(1.25, 0.55, off + 0.7 * (rough_ - 0.5))
        crest = (best < 0.0035) * (1 - woven) * R(0.42, 0.10, off + 0.5 * (rough_ - 0.5))
        tone *= (1 - 0.30 * knock) * (1 + 0.14 * crest)
# The hide over the big knuckles, which the driver sees of a hand on the lever: drawn tight and slack again with every grip, so broken
# lines lie across each, the tops are rubbed dark round a pale crest, and dirt stays in the dips from finger to finger.
bare = R(0.018, 0.026, p[:, 0]) * (1 - woven) * R(12, 8, s_)
# They stand in the full light of the glass, where clean hide would go white.
tone *= 1 - 0.44 * R(0.062, 0.034, p[:, 2]) * R(-0.2, 0.4, q[:, 0]) * R(0.002, 0.014, p[:, 0]) * (1 - woven) * (down < 0)
roots = [((finger[0][0] - SEWN_AT) @ BACK * 1000, (finger[0][0] - SEWN_AT) @ ALONG * 1000) for finger in FINGERS]
rough_ = 0.6 * noise(place * 130 + 5) + 0.4 * noise(place * 400 + 14)
# The fifth place is the first finger's flank towards the thumb, the nearest to his eye.
flank = (-2.0, 46.0)
for which_, (s0, u0) in enumerate([*roots, flank]):
    ds, du = s_ - s0, (u_ - u0) / 9
    off = np.hypot(ds / 11, du)
    knock = bare * R(1.30, 0.50, off + 0.9 * (rough_ - 0.5))
    crest = bare * R(0.45, 0.10, np.hypot((ds + 1) / 11, du) + 0.6 * (rough_ - 0.5))
    tone *= (1 - 0.30 * knock) * (1 + 0.24 * crest)
    for row, (at, deep) in enumerate(((-9.5, 0.7), (-5.2, 1.0), (-1.6, 0.8), (3.4, 0.9), (6.8, 0.5))):
        line_at = ds - at - 1.6 * du**2 * np.sign(at) - 2.4 * (noise(place * 95 + 3 * row + which_) - 0.5)
        whole = R(0.30, 0.52, noise(place * 120 + 11 * row + 5 * which_)) * R(1.15, 0.65, abs(du))
        cut = bare * deep * whole * np.exp(-((line_at / 0.90) ** 2))
        tone *= 1 - 0.40 * cut
        height -= 0.00065 * cut
for (s0, u0), (s1, u1) in itertools.pairwise(roots):
    dip = bare * np.exp(-(((u_ - (u0 + u1) / 2 - 1.2 * wobble) / 2.3) ** 2)) * R(5, -6, s_ - (s0 + s1) / 2)
    tone *= 1 - 0.34 * dip
    height -= 0.00050 * dip
# The seam of the first finger's side runs on over that flank to the knitted back, and gathers the hide a little.
sewn_at = u_ - 39.5 - 0.10 * s_ - 1.5 * wobble
here = bare * R(-24, -18, s_)
line = here * np.exp(-((sewn_at / 1.10) ** 2))
ink = here * thread((sewn_at - 2.2) / 1000, s_ / 1000)
gather = here * np.exp(-(((abs(sewn_at) - 2.6) / 2.2) ** 2)) * np.maximum(np.cos((s_ + 2 * wobble) * 2 * np.pi / 4.8), 0)
tone *= (1 - 0.26 * line) * (1 - 0.07 * gather)
tone = tone * (1 - 0.2 * ink) + 0.2 * ink * np.clip(tone * 1.6 + 0.04, 0, 0.75)
height -= 0.00075 * line + 0.00024 * gather
# A finger's end is closed with a seam on each side of its pad, and the hide is gathered a little along them.
for joints in FINGERS:
    (tip, r), before = joints[-1], joints[-3][0]
    way = (tip - before) / np.linalg.norm(tip - before)
    ahead, aside, off = (p - tip) @ way, p[:, 1] - tip[1], np.linalg.norm(p - tip, axis=1)
    end = R(-0.012, -0.004, ahead) * R(r + 0.0035, r + 0.0015, off)
    line_at = abs(aside + 0.0008 * np.sin(ahead * 900)) - 0.48 * r
    cut = end * np.exp(-((line_at / 0.00070) ** 2))
    gather = end * np.exp(-((line_at / 0.0024) ** 2)) * np.maximum(np.cos(ahead * 2 * np.pi / 0.0030), 0)
    tone *= (1 - 0.55 * cut) * (1 - 0.20 * gather)
    height -= 0.00080 * cut + 0.00020 * gather
crease = np.minimum(crease * (1 - 0.6 * woven), 0) + height
# Nobody has washed what is inside the hem, and no light gets there.
outward = (q @ FR) * np.sin(ang) + (q @ AC) * np.cos(ang)
inside = cuff & ((outward < -0.2) | (outward < 0.12) & (q @ ARM > 0.5) & (rad < 0.045) & (down < last - 0.006))
# Where the fingers close round the rim no light gets between.
tone *= 1 - 0.30 * R(0.0225, 0.0163, grip) * (down < -0.005)
tone = np.where(inside, tone * 0.7, tone)
dirt = np.where(inside, 0.7, dirt)
# Leather stays below what the shader takes for cloth, or its dirtiest places would turn into pale cloth.
dirt = np.clip(dirt * (0.8 + 0.4 * noise(place * 300)) * (1 - 0.15 * cord), 0, 0.84 + 0.16 * woven) * (1 - on_pad)
tone = np.clip(tone, 0, 1)
paint(
    f"{out}/image/glove-cloth-{which}.png",
    spread(
        on, np.stack([tone, 0.5 * dirt + 0.5 * woven, OPEN * ao + (1 - OPEN) * rubs * R(0.8, 1.0, ao), 1 + crease / DEEP], 1)
    ),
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
x, m = placed(p, q, side, slot)
# How deep the skin lies in the pad that is pressed on the rim, and the blind ends as if they did. It sees no window here, but the hand rolls on the rim as it drives,
# and then the pads of the fingers look out beside it.
sunk = np.maximum(0.0200 - np.hypot(p[:, 0], p[:, 2]), 0.004 * (blind_ends(p, rays(alone, p, q, 64, 0.030)) - 0.10))
print(which, "share of the skin on the rim", (sunk > 0).mean().round(3))
grip = np.hypot(p[:, 0], p[:, 2])
closed = R(0.044, 0.036, grip) * R(0.0, 0.5, -(q[:, 0] * p[:, 0] + q[:, 2] * p[:, 2]) / grip) * ((p - W) @ ARM < -0.015)
paint_light(f"{out}/image/glove-light-{which}.png", scene, x, m, on, sunk, closed)

# ---- the meshes: a vertex for every place in the pictures
flat, places = f.reshape(-1), uv.reshape(-1, 2)
same = np.concatenate([flat[:, None], np.round(places * 16384).astype(int)], 1)
_, first, order = np.unique(same, axis=0, return_index=True, return_inverse=True)
v, n, uv, f = v[flat[first]], n[flat[first]], places[first] * [1, -1] + [0, 1], order.reshape(-1, 3)


def min_over(joints):
    """How far every point of the mesh lies from the skin of these bones."""
    return np.min([cone(v, a, b, r0, r1) for (a, r0), (b, r1) in itertools.pairwise(joints)], 0)


BONES = shape.joints()
BONE = {name: k for k, (name, _, _) in enumerate(BONES)}
down = (v - W) @ ARM
joints, weights = bent(R(-0.012, 0.045, down), 0, 1, 2)
hand = down < -0.015


def round_rim(x):
    """How far round the rim a place lies, in radians from its outside; the tips come round to the near side."""
    turn = np.arctan2(-x[..., 2], x[..., 0])
    return np.where(turn < -1.3, turn + 2 * np.pi, turn)


turn = round_rim(v)
# What is nearer to the thumb's bones than to a finger's goes with the thumb, wherever it lies.
thumb = min_over(THUMB_LINE[1:])
each = np.array([min_over(one[1:]) for one in FINGERS])
thumb = (thumb < np.maximum(each.min(0), APART - thumb)) * hand
finger = R(0.066, 0.058, np.hypot(v[:, 0], v[:, 2])) * hand * (1 - thumb)
# The palm reaches under the fingertips, and stays when they go.
finger = finger * ((turn < 1.6) | (each.min(0) < shape.palm(v)))


def bend(on, share, first, last):
    on = on & (share > 0)
    joints[on], weights[on] = [first, last], np.stack([1 - share, share], 1)[on]


for own, name in enumerate(("Index", "Middle", "Ring", "Little")):
    before = 0
    for joint, bone, half in ((0, name, 0.34), (2, name + "Outer", 0.30), (4, name + "Tip", 0.26)):
        at = round_rim(FINGERS[own][joint][0])
        bend(each.argmin(0) == own, R(at - half, at + half, turn) * finger, before, BONE[bone])
        before = BONE[bone]
first, last = BONE["Thumb"], BONE["ThumbTip"]
bend(hand, R(0, 0.022, (v - BONES[first][2]) @ [-0.90, 0.30, -0.31]) * thumb, 0, first)
way = THUMB_LINE[4][0] - THUMB_LINE[2][0]
bend(hand, R(-0.007, 0.007, (v - BONES[last][2]) @ way / np.linalg.norm(way)) * thumb, first, last)
middle = (v.max(0) + v.min(0)) / 2
v, n = shape.pressed(v, n, f)
write(f"{out}/mesh/glove-{which}.glb", v, n, uv, f, side, middle, BONES, joints, weights)
for name, parent, pivot in BONES:
    print(which, name, parent + 1, pivot.round(4).tolist())
if len(sys.argv) > 7:
    # The hand at the wheel is for the shade it throws on the sleeves.
    np.savez(sys.argv[7], middle=middle, f=f, at=placed(v, n, side, slot)[0])
