# /// script
# requires-python = ">=3.11"
# dependencies = ["numpy", "scikit-image"]
# ///
"""The right glove closed round the rim, before its cloth is laid: a smooth outer shell, and the hand inside it.

    uv run shape.py <shape.npz>            the shapes, from round cones melted together
    blender.sh cloth.py <shape.npz> <cloth.npz>      cloth drawn tight over the hand (DemoAssets/tools)
    blender.sh finish.py <shape.npz> <cloth.npz> <low.npz>   hem, fewer triangles, places in the pictures
    uv run tex.py ...                      pictures, baked light and the two .glb files

Metres in the rim's own frame, as Hand.luau has it: Y along the rim, X away from the wheel's middle.
"""

import sys
import numpy as np
from skimage import measure


def V(*a):
    return np.array(a, float)


WRIST = V(0.033, -0.031, 0.072)
ARM = V(0.375, -0.783, 0.496)
ARM /= np.linalg.norm(ARM)
RIM = 0.0158


def around(deg, reach, y):
    a = np.radians(deg)
    return V(np.cos(a) * reach, y, -np.sin(a) * reach)


def cone(P, a, b, r0, r1):
    ab = b - a
    l = ab @ ab
    t = np.clip(((P - a) @ ab) / l, 0, 1)
    return np.linalg.norm(P - a - t[..., None] * ab, axis=-1) - (r0 + (r1 - r0) * t)


def melt(d, e, k):
    h = np.clip(k - abs(d - e), 0, None) / k
    return np.minimum(d, e) - h * h * k / 4


ACROSS = V(0, 1, 0) - ARM * ARM[1]
ACROSS /= np.linalg.norm(ACROSS)
FRONT = np.cross(ACROSS, ARM)


def cones(fat):
    """`fat` metres of cloth over the bare hand."""
    c = []
    kn = [0.0372, 0.0130, -0.0112, -0.0345]
    g = [0.0098, 0.0102, 0.0098, 0.0090]
    for f in range(4):
        y, r = kn[f], g[f] + fat
        short = 0.94 if f == 3 else 1
        off = RIM + r + 0.0004
        root = around(6 + f, 0.0385 + [-0.001, 0.001, 0, -0.002][f], y)
        mid = around(80 * short + f, off + 0.0105, y - 0.001)
        last = around(136 * short + 2 * f, off + 0.0035, y - 0.002)
        tip = around(186 * short + f, off, y - 0.003)
        c += [(root, mid, r * 1.10, r * 1.05, 0.004), (mid, last, r * 1.07, r * 1.0, 0.004), (last, tip, r, r * 0.94, 0.004)]
        c.append(
            (root + V(-0.002, 0, 0.002), WRIST + V(0.001, (1.5 - f) * 0.0085 + 0.004, -0.012), r * 1.12, 0.0168 + fat, 0.010)
        )
    c.append((V(0.027, 0.016, 0.022), V(0.026, -0.03, 0.036), 0.0150 + fat * 0.6, 0.0165 + fat * 0.6, 0.012))
    root = V(0.012, 0.004, 0.046)
    j = V(-0.0045, 0.0225, 0.0375)
    t = V(-0.0345, 0.0290, 0.0295)
    c += [
        (WRIST + V(-0.006, 0.006, -0.01), root, 0.0195 + fat, 0.0155 + fat, 0.012),
        (root, j, 0.0145 + fat, 0.0112 + fat, 0.008),
        (j, t, 0.0114 + fat, 0.0096 + fat, 0.004),
        (V(0.014, 0.014, 0.036), V(0.027, 0.03, 0.014), 0.0100 + fat * 0.6, 0.0095 + fat * 0.6, 0.014),
    ]
    return c


def field(P, fat, cuff):
    d = None
    for a, b, r0, r1, k in cones(fat):
        e = cone(P, a, b, r0, r1)
        d = e if d is None else melt(d, e, k)
    down = (P - WRIST) @ ARM
    x = (P - WRIST) @ ACROSS
    z = (P - WRIST) @ FRONT
    if cuff:  # the gauntlet: narrow at the wrist, wide at the hem
        s = np.clip((down + 0.012) / 0.165, 0, 1)
        r = 0.0305 + 0.0235 * s**1.15
        e = np.sqrt((x / 1.16) ** 2 + (z / 0.90) ** 2) - r
        e = np.maximum(e, -down - 0.010)
        d = melt(d, e, 0.034)
    else:  # wrist and forearm
        s = np.clip((down - 0.01) / 0.11, 0, 1)
        e = np.sqrt((x / 1.16) ** 2 + (z / 0.88) ** 2) - (0.0245 + 0.0185 * s)
        e = np.maximum(e, -down - 0.02)
        d = melt(d, e, 0.016)
    # nothing goes into the rim
    return np.maximum(d, (RIM + (0.0006 if cuff else 0.0035)) - np.hypot(P[..., 0], P[..., 2]))


def mesh(fat, cuff, step, end):
    lo = np.minimum(V(-0.065, -0.075, -0.065), WRIST + ARM * (end + 0.02) - 0.07)
    hi = np.maximum(V(0.09, 0.075, 0.12), WRIST + ARM * (end + 0.02) + 0.07)
    ax = [np.arange(l, h, step) for l, h in zip(lo, hi)]
    P = np.stack(np.meshgrid(*ax, indexing="ij"), -1)
    d = np.concatenate([field(p, fat, cuff) for p in np.array_split(P, 12)])
    v, f, _, _ = measure.marching_cubes(d, 0, spacing=(step,) * 3)
    v = v + lo
    keep = ((v - WRIST) @ ARM)[f].max(1) < end
    f = f[keep]
    u, inv = np.unique(f, return_inverse=True)
    v = v[u]
    f = inv.reshape(-1, 3)
    e = np.concatenate([f[:, [0, 1]], f[:, [1, 2]], f[:, [2, 0]]])
    k, c = np.unique(np.sort(e, 1), axis=0, return_counts=True)
    b = np.unique(k[c == 1])
    b = b[((v[b] - WRIST) @ ARM) > end * 0.8]
    v[b] += ARM * (end - (v[b] - WRIST) @ ARM)[:, None]
    return v, f


if __name__ == "__main__":
    v, f = mesh(0.0032, True, float(sys.argv[2]) if len(sys.argv) > 2 else 0.004, 0.128)
    w, g = mesh(0.0012, False, 0.0025, 0.20)
    np.savez(sys.argv[1], v=v, f=f, hv=w, hf=g)
    print(len(v), len(f), len(w))
