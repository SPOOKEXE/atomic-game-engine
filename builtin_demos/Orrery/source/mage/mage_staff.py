"""Her staff: blender.sh mage_staff.py [picture size]. Old oak as tall as her brow, grown from four twisted stems that open
at the top into a cage of roots, with a rough blue stone caught in it. The pivot is where her hand holds it, the top is +Z.
"""
import os
import sys

sys.dont_write_bytecode = True
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import numpy as np  # noqa: E402

import mage_base as base  # noqa: E402
import icelib  # noqa: E402
import queen_look as look  # noqa: E402
from mage_base import glb, rig  # noqa: E402
from queen_bind import step  # noqa: E402
from queen_dress import sheet, smooth_normals  # noqa: E402
from queen_hair import path  # noqa: E402
from queen_paint import noise, rgb, save  # noqa: E402

LOW, TOP = -1.02, 0.56  # the foot of the wood, and where the stems part
STONE = np.array([0.012, 0.0, 0.690])
rng = np.random.default_rng(12)


def crook(z):
    """The middle line of the wood at a height: old oak is never straight, but it is where she grips it."""
    free = step(0.10, 0.45, np.abs(z))
    return np.stack([(0.013 * np.sin(z * 5.2 + 0.4) + 0.006 * np.sin(z * 11)) * free, (0.010 * np.sin(z * 4.1 + 2.0) + 0.005 * np.sin(z * 13 + 1)) * free, z], -1)


def grown(points, radius, rows, around=13, rough=0.10, seed=0.0, wide=0.07):
    """A stem along points. `radius` is told for shares of its length. Its frame is carried along, so it never flips."""
    line, long = path(points, rows)
    ahead = np.gradient(line, axis=0)
    ahead /= np.linalg.norm(ahead, axis=1, keepdims=True)
    side = np.empty_like(ahead)
    now = np.cross(ahead[0], [0.31, 0.9, 0.2])
    for k, way in enumerate(ahead):
        now = now - way * (now @ way)
        now = now / np.linalg.norm(now)
        side[k] = now
    up = np.cross(ahead, side)
    a = np.linspace(0, 2 * np.pi, around)[None]
    s = np.linspace(0, 1, rows)[:, None]
    far = s * long
    r = np.interp(s, np.linspace(0, 1, len(radius)), radius)
    # Bark: ridges that wander along the stem, and swellings.
    r = r * (1 + rough * np.sin(a * 5 + 9 * np.sin(far * 9 + seed)) + rough * 0.8 * np.sin(a * 2 + far * 31 + seed) + rough * 0.9 * np.sin(far * 47 + seed * 3) * np.sin(a + seed))
    out = np.cos(a)[..., None] * side[:, None] + np.sin(a)[..., None] * up[:, None]
    grid = line[:, None] + out * r[..., None]
    grid[:, -1] = grid[:, 0]
    n = smooth_normals(grid, True)
    n = n * np.sign((n * out).sum())
    uv = np.stack(np.broadcast_arrays(a / (2 * np.pi) * wide / 0.07 * 0.5 + seed * 0.37, far * 1.6 + seed * 0.21), -1)
    p = grid.reshape(-1, 3)
    return glb.Mesh(p, n.reshape(-1, 3), uv.reshape(-1, 2), sheet(*grid.shape[:2]), np.zeros((len(p), 4), int), np.tile([1.0, 0, 0, 0], (len(p), 1)))


def wood():
    z = np.linspace(LOW, TOP, 60)
    parts = [grown(crook(z), [0.0105, 0.0125, 0.0125, 0.0125, 0.0120, 0.0120, 0.0130, 0.0165, 0.0190, 0.0020], 150, 25, 0.07, 1.0, 0.09)]
    # Four stems wind round the core. They lie close where she holds it, and part at the top to hold the stone.
    for k in range(4):
        turn = k * np.pi / 2 + 0.3
        first = LOW + (0.03, 0.30, 0.10, 0.42)[k]
        points = []
        for h in np.arange(first, TOP + 0.01, 0.075):
            around = turn + h * 7.5 + 0.35 * np.sin(h * 7 + k)
            off = 0.0150 + 0.0060 * step(0.25, 0.55, h) + 0.0020 * step(-0.55, -0.95, h)
            points.append(crook(np.array(h)) + np.array([np.cos(around), np.sin(around), 0]) * off)
        a = turn + TOP * 7.5 + 0.35 * np.sin(TOP * 7 + k)
        reach = (0.098, 0.086, 0.104, 0.090)[k]
        for t, (share, up) in enumerate(((0.62, 0.050), (1.0, 0.115), (0.98, 0.175), (0.62, 0.235), (0.22, 0.262 + 0.012 * k), (-0.18, 0.250 + 0.018 * k))):
            b = a + 0.30 * (t + 1) + 0.10 * np.sin(t * 2.0 + k)
            points.append(np.array([0.010 + np.cos(b) * reach * share, np.sin(b) * reach * share, TOP + up]))
        parts.append(grown(points, [0.0045, 0.0085, 0.0090, 0.0085, 0.0088, 0.0095, 0.0100, 0.0090, 0.0062, 0.0020], 190, 13, 0.11, 2.0 + k * 1.7))
        # Rootlets leave the stem and curl toward the stone or away from it.
        stem, _ = path(points, 400)
        for j, (at, way) in enumerate(((0.060, 1), (0.115, -1), (0.175, 1))):
            root = stem[len(stem) // 2 :][np.argmin(np.abs(stem[len(stem) // 2 :, 2] - TOP - at))]
            b = np.arctan2(root[1], root[0] - 0.010)
            out = np.array([np.cos(b), np.sin(b), 0])
            side = np.array([-np.sin(b), np.cos(b), 0]) * (1 if (j + k) % 2 else -1)
            long = rng.uniform(0.045, 0.080)
            tip = root + side * long + out * (0.012 if way < 0 else -0.030) + [0, 0, long * rng.uniform(0.3, 0.9)]
            curl = tip + side * long * 0.15 + out * 0.012 * way + [0, 0, 0.022]
            parts.append(grown([root, root + side * long * 0.45 + out * 0.010 + [0, 0, long * 0.1], tip, curl], [0.0050, 0.0036, 0.0024, 0.0008], 26, 9, 0.12, 5.0 + j + k * 3))
    # A dead twig, a knot, and the worn foot.
    parts.append(grown([crook(np.array(0.31)), crook(np.array(0.33)) + [0.028, -0.010, 0.010], crook(np.array(0.36)) + [0.062, -0.016, 0.022], crook(np.array(0.40)) + [0.080, -0.030, 0.050]], [0.0090, 0.0052, 0.0036, 0.0010], 34, 9, 0.12, 8.0))
    parts.append(grown([crook(np.array(0.33)) + [0.040, -0.012, 0.014], crook(np.array(0.33)) + [0.062, 0.010, 0.020], crook(np.array(0.33)) + [0.070, 0.024, 0.048]], [0.0036, 0.0026, 0.0008], 20, 9, 0.12, 9.0))
    for h, a in ((-0.36, 1.1), (0.20, 4.0), (-0.70, 2.7)):
        m = crook(np.array(h))
        out = np.array([np.cos(a), np.sin(a), 0.1])
        parts.append(grown([m + out * 0.004, m + out * 0.016, m + out * 0.0245], [0.016, 0.0125, 0.0030], 12, 11, 0.10, h * 9))
    return glb.Mesh.join(parts)


def stone():
    """A rough point of blue stone with flat faces: a long shape cut by many planes."""
    a, b = np.meshgrid(np.linspace(0, np.pi, 60), np.linspace(0, 2 * np.pi, 91), indexing="ij")
    way = np.stack([np.sin(a) * np.cos(b), np.sin(a) * np.sin(b), np.cos(a)], -1)
    planes = [np.array([np.cos(t), np.sin(t), rng.uniform(-0.12, 0.12)]) / rng.uniform(0.032, 0.038) for t in np.arange(6) * np.pi / 3 + rng.uniform(-0.12, 0.12, 6)]
    planes += [np.array([np.cos(t) * 0.80, np.sin(t) * 0.80, 0.60 * s]) / rng.uniform(0.045, 0.053) for s in (1, -1) for t in np.arange(5) * np.pi * 0.4 + rng.uniform(-0.2, 0.2, 5) + s]
    reach = 1 / np.max([way @ q for q in planes], axis=0)
    grid = STONE + way * reach[..., None]
    corners = sheet(*a.shape)
    p = grid.reshape(-1, 3)[corners]
    n = np.cross(p[:, 1] - p[:, 0], p[:, 2] - p[:, 0])
    keep = np.linalg.norm(n, axis=1) > 1e-12
    p, n = p[keep], rig_rows(n[keep])
    n = n * np.sign((n * (p.mean(1) - STONE)).sum(1))[:, None]
    # Every triangle has the normal of its cut, so the faces stay flat.
    flat = np.array([q / np.linalg.norm(q) for q in planes])
    n = flat[np.argmax(n @ flat.T, axis=1)]
    p = p.reshape(-1, 3)
    return glb.Mesh(p, np.repeat(n, 3, 0), np.repeat([[0.5, 0.5]], len(p), 0), np.arange(len(p)).reshape(-1, 3), np.zeros((len(p), 4), int), np.tile([1.0, 0, 0, 0], (len(p), 1)))


def rig_rows(v):
    return v / np.linalg.norm(v, axis=1, keepdims=True)


def silver():
    """Two bound rings of silver wire under the cage and one over the foot, and a shoe on the end."""
    parts = []
    for middle, turns, r in ((0.490, 7, 0.0330), (0.135, 5, 0.0268), (-0.140, 5, 0.0268)):
        t = np.linspace(0, turns * 2 * np.pi, turns * 26)
        h = middle + (t / (2 * np.pi) - turns / 2) * 0.0042
        line = crook(h) + np.stack([np.cos(t) * r, np.sin(t) * r, 0 * t], -1)
        parts.append(grown(line[::4], [0.0021] * 3, turns * 26, 8, 0.0))
    z = np.array([LOW - 0.020, LOW - 0.010, LOW + 0.02, LOW + 0.055, LOW + 0.060])
    parts.append(grown(np.stack([crook(z)[:, 0] * 0 + crook(np.array(LOW))[0], crook(z)[:, 1] * 0 + crook(np.array(LOW))[1], z], -1), [0.004, 0.0150, 0.0210, 0.0270, 0.0262], 30, 25, 0.0))
    return glb.Mesh.join(parts)


def paint_wood(size=1024):
    """Oak without its bark: long grain along v, dark in the cracks, a little moss."""
    grain = sum(k * noise((size, size), (max(c // 14, 2), c), 40 + c) for c, k in ((20, 0.5), (60, 0.7), (150, 0.8), (380, 0.5)))
    grain /= np.abs(grain).max()
    crack = np.clip(1 - np.abs(noise((size, size), (5, 34), 3) + 0.35 * noise((size, size), (12, 90), 4)) * 7, 0, 1)
    blot = noise((size, size), (9, 9), 6) * 0.6 + noise((size, size), (28, 28), 7) * 0.4
    tone = np.clip(0.5 + 0.55 * grain, 0, 1)[..., None]
    colour = rgb(84, 58, 38) * (1 - tone) + rgb(156, 118, 80) * tone
    colour = colour * (1 - 0.72 * crack[..., None]) * (0.92 + 0.16 * blot[..., None])
    moss = np.clip(blot * 1.8 - 0.55, 0, 1)[..., None] * 0.5
    save("staff-color.png", colour * (1 - moss) + rgb(84, 92, 58) * moss * (0.6 + 0.6 * tone))
    h = grain * 2.2 - crack * 5
    dx, dy = (np.roll(h, -1, 1) - np.roll(h, 1, 1)) / 2, (np.roll(h, -1, 0) - np.roll(h, 1, 0)) / 2
    n = np.stack([-dx, dy, np.ones_like(dx)], -1)
    save("staff-normal.png", n / np.linalg.norm(n, axis=-1, keepdims=True) * 0.5 + 0.5, "normal")


def main():
    args = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    os.makedirs(glb.IMAGES, exist_ok=True)
    look.bpy.ops.wm.read_factory_settings(use_empty=True)
    paint_wood()
    at = lambda name: os.path.join(glb.IMAGES, name + ".png")
    looks = {
        "Wood": look.paint("Wood", rough=0.75, maps={"Base Color": at("staff-color"), "Normal": at("staff-normal")}),
        "Stone": look.paint("Stone", (0.10, 0.35, 1.0), 0.15), "Silver": look.paint("Silver", (0.72, 0.75, 0.82), 0.25, metal=1.0),
    }
    glow = next(n for n in looks["Stone"].node_tree.nodes if n.type == "BSDF_PRINCIPLED")
    glow.inputs["Emission Color"].default_value, glow.inputs["Emission Strength"].default_value = (0.05, 0.22, 1.0, 1), 1.6
    made = [look.mesh(name, m.places, m.triangles, m.normals, m.uvs, looks[name]) for name, m in (("Wood", wood()), ("Stone", stone()), ("Silver", silver()))]
    icelib.MESHES = os.path.join(base.DEMO, "assets/mesh")
    for obj in made:
        p = np.array([v.co for v in obj.data.vertices])
        print("BOX", obj.name, (p.min(0) @ rig.TO_ENGINE.T).round(4), (p.max(0) @ rig.TO_ENGINE.T).round(4))
    icelib.export("staff", made, pack="mage")
    if args:
        look.SHOTS = os.path.expanduser("~/.cache/orrery-demo/shots/mage")
        for obj in made:
            obj.location = (0, 0, 1.04)
        # The export let go of the materials on copies only, so the pictures still have them.
        look.VIEWS = {"front": ((0.6, -3.6, 1.2), (0, 0, 0.88), 62), "top": ((0.35, -0.95, 1.80), (0.01, 0, 1.68), 80), "grip": ((-0.4, -0.9, 1.30), (0, 0, 1.15), 70)}
        look.shoot("staff", ["front", "top", "grip"], int(args[0]), 32, day=True)


main()
