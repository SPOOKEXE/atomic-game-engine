# /// script
# requires-python = ">=3.11"
# dependencies = ["numpy", "scipy", "pillow", "embreex"]
# ///
"""Paints the sleeves, bakes the light of the windows on them and writes both as .glb.

    uv run tex.py <sleeve.npz> <folder of ../dump.luau> <body.npy, as for ../light.py> <the two out.npz of ../glove/tex.py>
        <DemoAssets/rally> [out.npz]

sleeve-cloth.png has the cloth's tone, how much of it is the coloured bar under the name, and how open the place is;
sleeve-light-<arm>.png is as the gloves' own. Across a picture runs once round the arm, down it from the shoulder to the
gauntlet. The bones are those that RallyCockpit/Worn.luau turns; it prints the middle of the right mesh, which stands there too.
"""

import json
import sys
from pathlib import Path

import numpy as np
from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from pack import R, bent, cabin, noise, paint, paint_light, posed, quat, raster, rays, scene_of, spread, write

cloth, folder, body, right, left, out = sys.argv[1:7]
UPPER, BEND = 0.285, np.radians(75)
ELBOW = np.array([0, 0, -UPPER])
WAY = np.array([0, np.sin(BEND), -np.cos(BEND)])
MIDWAY = (WAY + [0, 0, -1]) / np.linalg.norm(WAY + [0, 0, -1])
data = np.load(cloth)
grid, downs = data["v"], data["down"]
# Lines of the solver's own grid show as a fine twill in glancing light: evened out, the folds stay.
for _ in range(6):
    for step in (0.5, -0.52):
        near = (np.roll(grid, 1, 1) + np.roll(grid, -1, 1)) / 4
        near[1:-1] += (grid[2:] + grid[:-2]) / 4
        near[[0, -1]] *= 2
        grid = grid + step * (near - grid)
rows, around, _ = grid.shape
face = np.cross(np.gradient(grid, axis=0), np.roll(grid, -1, 1) - np.roll(grid, 1, 1))
face /= np.linalg.norm(face, axis=2, keepdims=True)
if (face * (grid - grid.mean(1, keepdims=True))).sum() < 0:
    face = -face
# The first column comes again at the other edge of the picture.
grid, face = (np.concatenate([a, a[:, :1]], 1) for a in (grid, face))
v, n = grid.reshape(-1, 3), face.reshape(-1, 3)
START, LONG = downs[0], downs[-1] - downs[0]
u, d = np.meshgrid(np.arange(around + 1) / around, (downs - START) / LONG)
uv = np.stack([u, d], -1).reshape(-1, 2)
i, j = np.meshgrid(np.arange(rows - 1), np.arange(around), indexing="ij")
a, b, c, e = (
    k.reshape(-1)
    for k in (i * (around + 1) + j, i * (around + 1) + j + 1, (i + 1) * (around + 1) + j + 1, (i + 1) * (around + 1) + j)
)
f = np.concatenate([np.stack([a, e, c], 1), np.stack([a, c, b], 1)])
corners = uv[f] * [1, -1] + [0, 1]

# ---- cloth
SIZE = 1024
p, q, on = raster(v, n, f, corners, SIZE)
y, x = np.nonzero(on)
turn, down = (x + 0.5) / SIZE, (y + 0.5) / SIZE * LONG + START
own = scene_of(v[f])
ao, fine = rays(own, p, q, 64, 0.05), rays(own, p, q, 48, 0.012)
# Matt and plain: what is to be seen of it are the folds. Half of the scale is the cloth, the rest is for what is sewn on.
tone = 0.40 * (1 + 0.08 * (noise(p * 210) - 0.5) + 0.10 * (noise(p * 22 + 9) - 0.5))
tone *= 0.62 + 0.38 * R(0.3, 0.95, fine)


def seam(away, width=0.0016, depth=0.38):
    global tone
    tone = tone * (1 - depth * np.exp(-((away / width) ** 2)))


def thread(away, pale, width=0.0006):
    global tone
    ink = np.exp(-((away / width) ** 4)) * (0.75 + 0.25 * noise(p * 500))
    tone = tone * (1 - ink) + pale * ink


def beside(angle):
    """Metres round the arm from a line down it."""
    return ((turn - angle + 0.5) % 1 - 0.5) * 0.36


# Panels of padding: seams under and over the arm, and rings round it.
for angle in (0.02, 0.52):
    seam(beside(angle))
    thread(beside(angle) - 0.0035, 0.62, 0.0008)
for ring, slant in ((0.030, 0.007), (0.236, 0.012), (0.345, 0.021), (0.432, -0.019)):
    away = down - ring - slant * np.sin(turn * 2 * np.pi + ring * 40)
    seam(away)
    thread(away - 0.0035, 0.60, 0.0008)
# A pale tape round the upper arm.
tape = np.exp(-(((down - 0.082 - 0.010 * np.sin(turn * 2 * np.pi + 0.6)) / 0.0030) ** 6))
tone = tone * (1 - tape) + tape * (0.86 - 0.18 * noise(p * 130))
# The oil firm's name over its coloured bar, from the demo's own sheet of letters.
sheet = json.load(open(folder + "/letters.json"))
letters = np.fromfile(folder + "/letters.img", "u1").reshape(int(sheet["H"]), int(sheet["W"]), 4)[..., 0]
cell, high = int(sheet["W"]) // 8, int(sheet["H"]) // 8
word = Image.new("L", (6 * int(cell * 0.90) + cell, high))
for k, letter in enumerate("HARROW"):
    at = ord(letter) - 65 + 10
    one = letters[at // 8 * high : (at // 8 + 1) * high, at % 8 * cell : (at % 8 + 1) * cell]
    shape = Image.fromarray((np.clip((one / 255.0 - 0.36) / 0.2, 0, 1) * 255).astype("u1")).resize((cell, high))
    word.paste(shape, (int(k * cell * 0.90), 0), shape)
word = np.asarray(word.crop(word.getbbox())) / 255.0
wide, tall = 0.086, 0.0190
over = ((turn + 0.055 + 0.5) % 1 - 0.5) * 0.36  # the tops of the letters point to the shoulder
s, t = over / wide, (down - 0.132) / tall
inside = (s > 0) & (s < 1) & (t > 0) & (t < 1)
ink = np.where(
    inside, word[(np.clip(t, 0, 0.999) * word.shape[0]).astype(int), (np.clip(s, 0, 0.999) * word.shape[1]).astype(int)], 0
)
worn = 0.75 * R(0.30, 0.56, noise(p * 95) * 0.6 + noise(p * 330) * 0.4)
tone = tone * (1 - ink * worn) + ink * worn * 0.70
bar = (
    R(-0.001, 0.0002, over) * R(wide + 0.001, wide - 0.0002, over) * R(0.1552, 0.1560, down) * R(0.1645, 0.1637, down) * worn
)
paint(out + "/sleeve-cloth.png", spread(on, np.stack([tone, bar, ao], 1)))

# ---- light of the windows, with the hands at the wheel
frames, solid = cabin(folder, body, range(2, 20))


def placed(x, m, side, upper):
    frame, fore = frames[f"Piece{upper}"], frames[f"Piece{upper + 1}"]
    flip = np.array([side, 1, 1])
    rest = np.array([[1, 0, 0], [0, np.cos(BEND), -np.sin(BEND)], [0, np.sin(BEND), np.cos(BEND)]])
    return posed(x * flip, m * flip, frame, ELBOW, R(-0.05, 0.05, (x - ELBOW) @ MIDWAY), quat(frame[0].T @ fore[0] @ rest.T))


for side, upper, glove in ((1, 16, np.load(right)), (-1, 18, np.load(left))):
    solid += [placed(v, n, side, upper)[0][f], glove["at"][glove["f"]]]
scene = scene_of(np.concatenate(solid))
p, q, on = raster(v, n, f, corners, 256)
for side, upper, name in ((1, 16, "right"), (-1, 18, "left")):
    paint_light(f"{out}/sleeve-light-{name}.png", scene, *placed(p, q, side, upper), on)
joints, weights = bent(R(-0.05, 0.05, (v - ELBOW) @ MIDWAY), 0, 1, 2)
BONES = [("Upper", -1, ELBOW), ("Half", 0, ELBOW), ("Fore", 0, ELBOW)]
middle = (v.max(0) + v.min(0)) / 2
write(out + "/sleeve-right.glb", v, n, uv, f, 1, middle, BONES, joints, weights)
write(out + "/sleeve-left.glb", v, n, uv, f, -1, middle, BONES, joints, weights)
if len(sys.argv) > 7:
    np.savez(sys.argv[7], v=v, n=n, uv=uv, f=f)
