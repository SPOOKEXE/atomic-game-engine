# /// script
# dependencies = ["numpy", "pillow"]
# ///
"""The pictures of the particles: white with their shape in alpha, so an emitter gives them their colour.

    uv run builtin_demos/Orrery/source/fx/fx.py
"""
from pathlib import Path

import numpy as np
from PIL import Image

IMAGES = Path(__file__).resolve().parents[2] / "assets/image/fx"
rng = np.random.default_rng(4)
step = lambda a, b, v: (lambda t: t * t * (3 - 2 * t))(np.clip((v - a) / (b - a), 0, 1))


def grid(n):
    c = (np.arange(n) + 0.5) / n * 2 - 1
    x, y = np.meshgrid(c, -c)
    return x, y


def save(name, alpha, light=None):
    a = np.clip(alpha, 0, 1)
    l = np.ones_like(a) if light is None else np.clip(light, 0, 1)
    Image.fromarray((np.stack([l, l, l, a], -1) * 255 + 0.5).astype(np.uint8)).save(IMAGES / f"{name}.png")


def noise(n, cells, seed):
    """Smooth noise from 0 to 1 over a square, which meets itself at the edges."""
    g = np.random.default_rng(seed).uniform(0, 1, (cells + 1, cells + 1))
    g[-1] = g[0]
    g[:, -1] = g[:, 0]
    c = np.linspace(0, cells, n, endpoint=False)
    i = c.astype(int)
    f = c - i
    f = f * f * (3 - 2 * f)
    a, b = f[:, None], f[None]
    return (g[np.ix_(i, i)] * (1 - b) + g[np.ix_(i, i + 1)] * b) * (1 - a) + (g[np.ix_(i + 1, i)] * (1 - b) + g[np.ix_(i + 1, i + 1)] * b) * a


def cloud(n, seed, first=3, octaves=5):
    return sum(noise(n, first * 2**k, seed * 31 + k) * 0.55**k for k in range(octaves)) / sum(0.55**k for k in range(octaves))


def sheet(cells, size, draw):
    out = [np.zeros((cells * size, cells * size)) for _ in range(2)]
    for k in range(cells * cells):
        for page, picture in zip(out, draw(k, size)):
            page[k // cells * size : (k // cells + 1) * size, k % cells * size : (k % cells + 1) * size] = picture
    return out


def puff(k, n):
    x, y = grid(n)
    r = np.hypot(x, y)
    c, d = cloud(n, 100 + k), cloud(n, 300 + k, 4)
    a = step(0.95, 0.25, r + (c - 0.5) * 1.1) * step(1.0, 0.8, r)
    light = 0.62 + 0.5 * (d - 0.5) + 0.22 * y
    return a * (0.45 + 0.55 * step(0.25, 0.7, c)), light


def flame(k, n):
    """Sixteen moments of a tongue of fire that is born, tears and goes out."""
    x, y = grid(n)
    t = k / 15
    up = (y + 1) / 2
    shift = int(t * n * 0.8)
    c = np.roll(cloud(n, 7, 4), -shift, 0) * 0.6 + np.roll(noise(n, 9, 8), -int(t * n * 1.3), 0) * 0.4
    sway = 0.22 * np.sin(up * 4 + t * 5) * up
    wide = 0.62 * np.sqrt(np.clip(up * 5, 0, 1)) * (1 - up) ** 0.7 * (0.65 + 0.5 * np.sin(np.pi * min(t * 1.3 + 0.15, 1)))
    heat = 1 - np.abs(x - sway) / np.maximum(wide, 1e-3) + (c - 0.5) * 2.2 - t * t * 1.5
    a = step(0.0, 0.5, heat) * step(0.0, 0.10, up) * step(1.0, 0.92, up) * step(1, 0.9, np.abs(x))
    return a, 0.35 + 0.65 * step(0.1, 1.3, heat)


def moth(k, n):
    """Four beats of a moth's wings, seen from above, its head up."""
    x, y = grid(n)
    fold = (1.0, 0.72, 0.34, 0.68)[k]
    u = np.abs(x) / fold
    fore = np.hypot((u - 0.42) * 1.0 + (y - 0.25) * -0.45, (y - 0.25) * 1.5 + (u - 0.42) * 0.55)
    hind = np.hypot((u - 0.30) * 1.25, (y + 0.32) * 1.25)
    a = np.maximum(step(0.46, 0.40, fore), step(0.34, 0.29, hind))
    veins = 0.5 + 0.5 * np.cos(np.arctan2(y - 0.05, u + 0.02) * 26)
    spot = step(0.10, 0.06, np.hypot(u - 0.48, y - 0.30)) + step(0.08, 0.05, np.hypot(u - 0.32, y + 0.36))
    edge = np.minimum(step(0.33, 0.44, fore) + step(0.22, 0.31, hind), 1)
    body = step(0.055, 0.035, np.hypot(x, np.maximum(np.abs(y - 0.02) - 0.30, 0)))
    feelers = step(0.016, 0.006, np.abs(np.abs(x) - 0.05 - (y - 0.32) * 0.35 - (y - 0.32) ** 2)) * (y > 0.32) * (y < 0.66)
    light = 0.50 + 0.18 * veins + 0.35 * edge + 0.5 * spot
    return np.maximum(np.maximum(a * (0.75 + 0.25 * edge), body), feelers), np.maximum(light, body)


IMAGES.mkdir(parents=True, exist_ok=True)
x, y = grid(256)
r = np.hypot(x, y)
save("glow", np.clip(1 - r, 0, 1) ** 2.4)
save("flare", np.clip(np.exp(-np.abs(x) * 34) * np.clip(1 - np.abs(y), 0, 1) ** 2.5 + np.exp(-np.abs(y) * 34) * np.clip(1 - np.abs(x), 0, 1) ** 2.5 + 1.2 * np.clip(1 - r * 1.6, 0, 1) ** 4, 0, 1) * step(1, 0.85, r))
save("streak", np.exp(-((x * 7) ** 2)) * step(-1, -0.2, y) * step(1, 0.75, y) * (0.35 + 0.65 * step(-0.5, 0.9, y)))
save("ring", np.exp(-(((r - 0.80) / 0.055) ** 2)) + 0.25 * step(0.35, 0.80, r) * step(0.86, 0.80, r))
save("wisp", step(0.16, 0.0, np.abs(x - 0.35 * np.sin(y * 2.4)) * (1.2 - 0.3 * y)) * step(1, 0.4, np.abs(y)) * (0.4 + 0.6 * cloud(256, 77)))
save("shard", step(0.02, -0.02, np.maximum(np.abs(x) * 1.9 + np.maximum(y, 0) * 0.62 - 0.55, -y * 1.05 - 0.75 + np.abs(x))), 0.55 + 0.45 * step(-0.02, 0.02, x + y * 0.18))
save("puff", *sheet(4, 128, puff))
save("flame", *sheet(4, 128, flame))
save("moth", *sheet(2, 192, moth))
# A bolt's cross section runs along V; U goes along it.
save("bolt", np.exp(-((y * 9) ** 2)) + 0.30 * np.exp(-((y * 2.6) ** 2)) * step(1, 0.7, np.abs(y)))
