# /// script
# requires-python = ">=3.11"
# dependencies = ["numpy", "scipy", "pillow", "embreex"]
# ///
"""Bakes how much of its light the wheel keeps under the two hands that hold it: wheel-hold.png.

    uv run hold.py <the two out.npz of ../glove/tex.py, right first> <builtin_demos/Rally/assets>

The top quarter is the rim unrolled: across, once round the wheel from its foot, clockwise as the driver sees it; down, once
round the rim itself from its far side. The square below at the left is the face of the spokes, SPAN metres each way from the
hub. Red is what the right hand leaves, green the left. RallyCockpit/Shaders.luau reads it.
"""

import sys
from pathlib import Path

import numpy as np
from PIL import Image
from scipy.ndimage import gaussian_filter

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from pack import rays, scene_of

SIZE, RADIUS, GIRTH, SPAN = 512, 0.165, 0.0158, 0.19
HUB = np.array([-0.36, 0.83, -0.36])
LEAN = np.radians(-24)
TURN = np.array([[1, 0, 0], [0, np.cos(LEAN), -np.sin(LEAN)], [0, np.sin(LEAN), np.cos(LEAN)]])


def rim():
    rows, y, x = SIZE // 4, *np.mgrid[0 : SIZE // 4, 0:SIZE]
    a, b = (x + 0.5) / SIZE * 2 * np.pi - np.pi, (y + 0.5) / rows * 2 * np.pi - np.pi
    out = np.stack([np.sin(a), np.cos(a), 0 * a], -1)
    n = out * np.cos(b)[..., None] + [0, 0, 1] * np.sin(b)[..., None]
    return out * RADIUS + n * GIRTH, n


def face():
    wide = SIZE * 3 // 4
    y, x = np.mgrid[0:wide, 0:wide]
    p = np.stack([(x + 0.5) / wide * 2 - 1, 1 - (y + 0.5) / wide * 2, 0 * x], -1) * SPAN
    p[..., 2] = -0.004
    return p, np.broadcast_to([0.0, 0.0, 1.0], p.shape)


picture = np.ones((SIZE, SIZE, 3))
for hand, name in enumerate(sys.argv[1:3]):
    glove = np.load(name)
    scene = scene_of(((glove["at"] - HUB) @ TURN)[glove["f"]])
    # What touches is black in a line; a hand's breadth away its shade on the spoke is gone.
    for (p, n), far, top, soft in ((rim(), 0.040, 0, 1.0), (face(), 0.075, SIZE // 4, 2.0)):
        left = rays(scene, p.reshape(-1, 3), n.reshape(-1, 3), 96, far).reshape(p.shape[:2])
        left = gaussian_filter(left, soft, mode=("nearest", "wrap") if top == 0 else "nearest")
        picture[top : top + p.shape[0], : p.shape[1], hand] = left
Image.fromarray((picture * 255 + 0.5).astype("u1")).save(sys.argv[3] + "/image/wheel-hold.png")
