"""Her hair: white, straight and loose to the waist, parted in the middle, with a lock before each ear. The hat sits on it."""
import numpy as np

import mage_base as base
import queen_bind as bind
from mage_base import glb, rig
from queen_bind import step
from queen_dress import sheet, smooth_normals
from queen_hair import RADII, SKULL, Hair, away_from_skull, on_skull, path, weigh_head
from queen_paint import noise, rgb, save
from queen_sculpt import Curve

FALL = Curve([*[(z, back, wide) for z, back, wide in base.HAIR_ROWS], (base.HAIR_LOW, 0.162, 0.128)])


def weigh(p):
    """With the head above the nape, then down three chains, shared by how far to the side a point hangs."""
    back, wide = np.moveaxis(FALL(p[:, 2]), -1, 0)
    side = p[:, 0] / (wide * 0.8)
    left, right = np.clip(side, 0, 1), np.clip(-side, 0, 1)
    knots = [base.HAIR_ROWS[0][0] - row[0] for row in base.HAIR_ROWS]
    table = np.zeros((len(p), len(rig.JOINTS)))
    for name, share in (("HairLeft", left), ("HairMiddle", 1 - left - right), ("HairRight", right)):
        table += bind.along(base.HAIR_ROWS[0][0] - p[:, 2], [f"{name}{k}" for k in range(1, 6)], knots) * share[:, None]
    return bind.mix(table, bind.one(len(p), "Head"), step(1.53, 1.64, p[:, 2]))


def cap(hair):
    """What lies on the skull: one shell, combed from the parting."""
    a, s = np.meshgrid(np.radians(np.linspace(-180, 180, 97)), np.linspace(0, 1, 30), indexing="xy")
    front = np.abs(np.degrees(a))  # 180 is the face
    low = np.interp(front, [0, 60, 92, 108, 125, 145, 180], [-56, -50, -36, -2, 14, 26, 32])
    b = np.radians(90 + (low - 90) * s)
    n = np.stack([np.sin(a) * np.cos(b), np.cos(a) * np.cos(b), np.sin(b)], -1)
    lift = 0.0085 * step(1.0, 0.80, s) + 0.0010
    grid = SKULL + n * (RADII + lift[..., None])
    m = smooth_normals(grid, True)
    m = m * np.sign((m * (grid - SKULL)).sum())
    m[0] = [0, 0, 1]
    uv = np.stack([0.15 + (a / (2 * np.pi) + 0.5) * 0.7, s * 0.4], -1)
    p = grid.reshape(-1, 3)
    joints, weights = glb.top_four(weigh(p))
    hair.parts.append(glb.Mesh(p, m.reshape(-1, 3), uv.reshape(-1, 2), sheet(*a.shape), joints, weights))


def fallen(f, z, lift):
    """A place of the back hair: `f` is -1 at her right edge and 1 at her left, `lift` how far out of the sheaf it lies."""
    back, wide = FALL(np.array([z]))[0]
    loose = step(1.55, 1.10, z)
    round_ = 0.055 * f * f * (1 - 0.5 * loose)
    return np.array([f * wide + 0.010 * loose * np.sin(z * 11 + f * 4 + lift * 30), back - round_ + lift * (0.5 + 0.7 * loose) * (1 - 0.7 * f * f) + 0.010 * loose * np.sin(z * 9 + f * 3), z])


def back(hair):
    rng = hair.rng
    layers = ((0.000, 16, 0.0330, 0.22), (0.016, 15, 0.0290, 0.50), (0.032, 14, 0.0240, 0.80))
    for lift, count, wide, shade in layers:
        for k in range(count):
            f = np.clip(-1 + 2 * (k + 0.5) / count + rng.normal(0, 0.03), -1, 1)
            end = np.clip(f + rng.normal(0, 0.10), -1.08, 1.08)
            low = base.HAIR_LOW + rng.uniform(-0.050, 0.030) + 0.07 * abs(f) ** 3
            turn = f * 108
            near = min(lift, 0.02) * 0.5
            points = [on_skull(np.array(turn * 0.5), np.array(74.0), np.array(near + 0.003)), on_skull(np.array(turn * 0.86), np.array(46.0), np.array(near + 0.008)),
                      on_skull(np.array(turn), np.array(16.0), np.array(near + 0.012)), on_skull(np.array(turn), np.array(-10.0), np.array(near + 0.014))]
            for z in [h for h in np.arange(1.56, 0.80, -0.07) if h - low > 0.03] + [low]:
                points.append(fallen(f + (end - f) * step(1.45, 0.95, z), z, lift))
            hair.lock(points, [wide * v for v in (0.6, 0.85, 1, 1, 0.95, 0.8)], [0.0050, 0.0075, 0.0085, 0.0080, 0.0055], away_from_skull, weigh, rows=40, tone=shade + rng.uniform(-0.08, 0.08), taper=2.4, root=0.75, full=0.78, around=11, ridges=0.18)
    for _ in range(26):
        f = rng.uniform(-1, 1)
        points = [on_skull(np.array(f * 95), np.array(30.0), np.array(0.016)), on_skull(np.array(f * 104), np.array(-6.0), np.array(0.020))]
        low = rng.uniform(0.80, 1.05)
        points += [fallen(np.clip(f + rng.normal(0, 0.05), -1.15, 1.15), z, 0.046 + rng.uniform(0, 0.010)) for z in np.linspace(1.52, low, 7)]
        hair.lock(points, 0.0034, 0.0022, away_from_skull, weigh, rows=34, tone=0.95, taper=1.3, root=0.7, full=0.5, around=6)


def front(hair):
    """A fringe parted in the middle and swept to both sides, and long locks that hang before her ears to her breast."""
    rng = hair.rng
    face = lambda line, s: np.stack([line[:, 0] * 12, -np.ones(len(s)), 0.3 + 0 * s], 1)
    before = lambda x, z, lift: np.array([x, -(np.sqrt(max(1 - (x / 0.082) ** 2, 0.03)) ** 0.8) * 0.0900 + 0.010 - lift, z])
    for m in (1, -1):
        flip = np.array([m, 1, 1])
        for reach, low, wide, lift, shade in ((0.074, 1.628, 0.0150, 0.009, 0.45), (0.063, 1.652, 0.0155, 0.012, 0.70), (0.046, 1.668, 0.0140, 0.015, 0.88), (0.026, 1.676, 0.0105, 0.017, 0.80)):
            low, reach = low + rng.uniform(-0.004, 0.004), reach + rng.uniform(-0.003, 0.003)
            points = [np.array([0.004 + reach * 0.10, -0.030, 1.7830]), before(0.006 + reach * 0.32, 1.757, lift * 0.7), before(reach * 0.66, 1.727, lift), before(reach * 0.93, 1.697, lift), before(reach, low, lift - 0.004)]
            hair.lock([q * flip for q in points], [wide * v for v in (0.7, 1, 1, 0.8, 0.5)], [0.0040, 0.0055, 0.0050, 0.0035], face, weigh_head, rows=24, tone=shade, taper=1.6, root=0.7, full=0.5, around=11, ridges=0.12, hollow=0.4)
        out = lambda line, s, m=m: np.stack([m * (0.8 + 0 * s), -0.75 + 0 * s, 0.05 + 0 * s], 1)
        for k, (x, y, low, wide, shade) in enumerate(((0.0790, -0.034, 1.330, 0.0150, 0.60), (0.0850, -0.018, 1.290, 0.0165, 0.35), (0.0800, -0.046, 1.420, 0.0085, 0.90))):
            low += rng.uniform(-0.03, 0.02)
            points = [np.array([0.030, -0.018, 1.7850]), np.array([0.062, y, 1.7520]), np.array([x - 0.001, y - 0.006, 1.700]), np.array([x + 0.001, y - 0.010, 1.640]), np.array([x - 0.002, y - 0.020, 1.570]),
                      np.array([x + 0.010, y - 0.050, 1.490]), np.array([x + 0.010, y - 0.075, (1.490 + low) / 2]), np.array([x - 0.004, y - 0.080, low])]
            hair.lock([q * flip for q in points], [wide * v for v in (0.7, 1, 1, 1, 0.9, 0.7)], [0.0045, 0.0060, 0.0060, 0.0045], out, weigh_head, rows=40, tone=shade, taper=1.8, root=0.7, full=0.6, around=11, ridges=0.15)


def paint():
    """Strands along v: cool shade at u 0, near white at u 1."""
    size = 1024
    rng = np.random.default_rng(9)
    grain = sum(amount * noise((size, size), (max(cells // 30, 2), cells), int(rng.integers(1e6))) for cells, amount in ((24, 0.5), (70, 0.7), (180, 0.8), (420, 0.6)))
    grain /= np.abs(grain).max()
    u = np.linspace(0, 1, size)[None, :, None]
    deep, mid, pale = rgb(158, 162, 182), rgb(210, 212, 224), rgb(244, 243, 246)
    tone = np.where(u < 0.5, deep + (mid - deep) * u * 2, mid + (pale - mid) * (u * 2 - 1))
    save("hair-color.png", np.clip(tone * (0.80 + 0.26 * np.clip(0.5 + 0.62 * grain, 0, 1)[..., None]), 0, 1))
    h = grain * 1.6
    dx, dy = (np.roll(h, -1, 1) - np.roll(h, 1, 1)) / 2, (np.roll(h, -1, 0) - np.roll(h, 1, 0)) / 2
    n = np.stack([-dx, dy, np.ones_like(dx)], -1)
    save("hair-normal.png", n / np.linalg.norm(n, axis=-1, keepdims=True) * 0.5 + 0.5, "normal")


def make():
    hair = Hair(31)
    cap(hair)
    back(hair)
    front(hair)
    paint()
    return glb.Mesh.join(hair.parts)
