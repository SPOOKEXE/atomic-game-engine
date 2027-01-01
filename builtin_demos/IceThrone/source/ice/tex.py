#!/usr/bin/env python3
"""Draws every `tex-*.png` of the ice pack. All tile, all are seeded, nothing is downloaded.

usage: nice -n 19 uv run --with numpy --with pillow python builtin_demos/IceThrone/source/ice/tex.py [name ...]

A picture holding numbers (normals, packed channels) has to be named by `tex-*.mat`, or assetc
bakes it as sRGB colour. `mats()` writes those files.
"""
import math
import sys
from pathlib import Path

import numpy as np
from PIL import Image

OUT = Path(__file__).resolve().parents[2] / "assets/image/ice"


# --- tools -------------------------------------------------------------------


def save(name, *channels):
    """Channels 0 to 1, each an (h, w) or (h, w, n) array, to `tex-<name>.png`."""
    planes = [c[..., None] if c.ndim == 2 else c for c in channels]
    image = np.clip(np.concatenate(planes, axis=2), 0, 1)
    path = OUT / f"tex-{name}.png"
    Image.fromarray((image * 255 + 0.5).astype(np.uint8)).save(path, optimize=True)
    print(f"{path.name}: {image.shape[1]}x{image.shape[0]}x{image.shape[2]}, {path.stat().st_size // 1024} KB")


def norm(a, low=0.0, high=1.0):
    a = a - a.min()
    return low + (high - low) * a / max(a.max(), 1e-9)


def step(low, high, x):
    t = np.clip((x - low) / (high - low), 0, 1)
    return t * t * (3 - 2 * t)


def noise(size, slope, seed, wide=(1.0, 1.0), lowest=1, highest=None):
    """Periodic noise with a power spectrum of f^-slope, mean 0.5 and even spread. `wide` stretches it."""
    rng = np.random.default_rng(seed)
    fy = np.fft.fftfreq(size)[:, None] * size * wide[1]
    fx = np.fft.rfftfreq(size)[None, :] * size * wide[0]
    f = np.hypot(fx, fy)
    gain = np.where(f >= lowest, np.maximum(f, 1e-6) ** -slope, 0)
    if highest:
        gain = gain * np.exp(-((f / highest) ** 2))
    field = np.fft.irfft2(np.fft.rfft2(rng.normal(size=(size, size))) * gain, s=(size, size))
    field = (field - field.mean()) / field.std()
    return 0.5 + 0.5 * np.tanh(field * 0.6)


def blur(a, radius):
    size = a.shape[0]
    fy = np.fft.fftfreq(size)[:, None]
    fx = np.fft.rfftfreq(size)[None, :]
    return np.fft.irfft2(np.fft.rfft2(a) * np.exp(-2 * (math.pi * radius) ** 2 * (fx**2 + fy**2)), s=a.shape)


def normal_map(height, strength):
    """OpenGL tangent normals of a periodic height field. `strength` is texels of rise at height 1."""
    dx = (np.roll(height, -1, 1) - np.roll(height, 1, 1)) * 0.5 * strength
    dy = (np.roll(height, 1, 0) - np.roll(height, -1, 0)) * 0.5 * strength
    n = np.dstack([-dx, -dy, np.ones_like(height)])
    return n / np.linalg.norm(n, axis=2, keepdims=True) * 0.5 + 0.5


def warp(a, dx, dy):
    """Samples a periodic field at shifted texels, bilinear."""
    size = a.shape[0]
    y, x = np.mgrid[0:size, 0:size]
    x, y = x + dx, y + dy
    x0, y0 = np.floor(x).astype(int), np.floor(y).astype(int)
    fx, fy = x - x0, y - y0
    g = lambda j, i: a[j % size, i % size]
    return (g(y0, x0) * (1 - fx) + g(y0, x0 + 1) * fx) * (1 - fy) + (g(y0 + 1, x0) * (1 - fx) + g(y0 + 1, x0 + 1) * fx) * fy


class Sheet:
    """A periodic canvas that strokes are drawn on by distance, brightest wins."""

    def __init__(self, size):
        self.size, self.a = size, np.zeros((size, size))

    def window(self, x0, y0, x1, y1, pad):
        xs = np.arange(int(min(x0, x1) - pad), int(max(x0, x1) + pad) + 2)
        ys = np.arange(int(min(y0, y1) - pad), int(max(y0, y1) + pad) + 2)
        return xs, ys, np.ix_(ys % self.size, xs % self.size)

    def stroke(self, a, b, width, power=1.0, soft=1.0):
        (x0, y0), (x1, y1) = a, b
        xs, ys, at = self.window(x0, y0, x1, y1, width * 2 + soft * 3 + 2)
        X, Y = np.meshgrid(xs, ys)
        dx, dy = x1 - x0, y1 - y0
        t = np.clip(((X - x0) * dx + (Y - y0) * dy) / max(dx * dx + dy * dy, 1e-9), 0, 1)
        d = np.hypot(X - x0 - t * dx, Y - y0 - t * dy)
        self.a[at] = np.maximum(self.a[at], power * np.clip((width + soft - d) / soft, 0, 1))

    def veil(self, a, b, wide, power, side):
        """The sheet of a fracture that dips away to one side of its line."""
        (x0, y0), (x1, y1) = a, b
        xs, ys, at = self.window(x0, y0, x1, y1, wide * 1.2)
        X, Y = np.meshgrid(xs, ys)
        length = max(math.hypot(x1 - x0, y1 - y0), 1e-6)
        dx, dy = (x1 - x0) / length, (y1 - y0) / length
        along = ((X - x0) * dx + (Y - y0) * dy) / length
        out = ((X - x0) * -dy + (Y - y0) * dx) * side / wide
        fade = np.clip(np.minimum(along, 1 - along) * length / (wide * 0.3) + 0.5, 0, 1)
        value = np.where((out >= 0) & (out < 1), np.clip(1 - out, 0, 1) ** 1.6, 0) * fade
        self.a[at] = np.maximum(self.a[at], power * value)

    def dot(self, x, y, radius, power, ring=0.0):
        xs, ys, at = self.window(x, y, x, y, radius + 2)
        X, Y = np.meshgrid(xs, ys)
        d = np.hypot(X - x, Y - y)
        body = np.clip(radius + 0.7 - d, 0, 1)
        if ring:
            body = body * ((1 - ring) + ring * np.clip(d / max(radius, 1), 0, 1) ** 3)
        self.a[at] = np.maximum(self.a[at], power * body)


def crack(rng, start, angle, length, step_size, turn, split, depth=0):
    """A crack as straight runs with sudden small turns, and thinner cracks that leave it at an angle.
    Yields (a, b, strength)."""
    x, y = start
    strength, gone = 1.0 / (1 + depth), 0.0
    while gone < length:
        run = step_size * rng.uniform(0.4, 1.6)
        nx, ny = x + math.cos(angle) * run, y + math.sin(angle) * run
        yield (x, y), (nx, ny), strength * (1 - 0.7 * gone / length)
        x, y, gone = nx, ny, gone + run
        angle += rng.normal(0, turn)
        if depth < 2 and rng.random() < split:
            side = rng.choice((-1, 1)) * rng.uniform(0.5, 1.1)
            yield from crack(rng, (x, y), angle + side, (length - gone) * rng.uniform(0.2, 0.6), step_size * 0.7, turn, split, depth + 1)


def cells(size, count, seed):
    """Periodic Voronoi: distance to the nearest and the second nearest seed in texels, and the nearest's index."""
    rng = np.random.default_rng(seed)
    seeds = rng.random((count, 2)) * size
    near, second = np.full((size, size), 1e9), np.full((size, size), 1e9)
    which = np.zeros((size, size), int)
    axis = np.arange(size)
    for index, (sx, sy) in enumerate(seeds):
        dx = np.abs(axis - sx)
        dy = np.abs(axis - sy)
        d = np.hypot(np.minimum(dx, size - dx)[None, :], np.minimum(dy, size - dy)[:, None])
        closer = d < near
        second = np.where(closer, near, np.minimum(second, d))
        which = np.where(closer, index, which)
        near = np.where(closer, d, near)
    return near, second, which


# --- ice ---------------------------------------------------------------------


def ice_depth(size=1024):
    """What hangs inside the ice, seen at several depths by the shader. One tile is about two metres.
    R fracture sheets, G bubbles, B milky cloud, A crack lines."""
    rng = np.random.default_rng(11)
    sheets, lines, bubbles = Sheet(size), Sheet(size), Sheet(size)
    for index in range(11):
        start, angle = rng.random(2) * size, rng.uniform(0, math.tau)
        side, wide = rng.choice((-1, 1)), rng.uniform(40, 170)
        for a, b, strength in crack(rng, start, angle, size * rng.uniform(0.25, 0.7), 84, 0.13, 0.2):
            lines.stroke(a, b, 0.3 + 1.0 * strength, (0.2 + 0.8 * strength) * rng.uniform(0.5, 1), 1.1)
            if index % 4 != 3:
                sheets.veil(a, b, wide * (0.4 + 0.6 * strength), 0.3 + 0.6 * strength, side)
    for _ in range(26):
        # Bubbles rise in strings while the water freezes round them.
        x, y = rng.random(2) * size
        angle = rng.normal(math.pi / 2, 0.25)
        for _ in range(rng.integers(6, 26)):
            bubbles.dot(x, y, rng.gamma(2.0, 0.9) + 0.6, rng.uniform(0.35, 1), 0.75)
            x += math.cos(angle) * rng.uniform(5, 24) + rng.normal(0, 3)
            y += math.sin(angle) * rng.uniform(5, 24)
    for _ in range(700):
        bubbles.dot(*(rng.random(2) * size), rng.uniform(0.4, 1.3), rng.uniform(0.2, 0.7))
    grain = noise(size, 1.3, 5)
    streak = noise(size, 1.5, 6, wide=(0.35, 2.2))
    cloud = step(0.35, 0.95, noise(size, 1.9, 7) * 0.7 + grain * 0.3)
    sheet = blur(sheets.a, 1.0) * (0.45 + 0.75 * streak)
    save("ice-depth", sheet, bubbles.a, cloud, blur(lines.a, 0.5))


def ice_surface(size=1024):
    """The skin of the ice. RG the slope of its normal, B roughness, A frost that grips it."""
    rng = np.random.default_rng(21)
    waves = noise(size, 2.6, 22, highest=40)
    pits = noise(size, 1.6, 23)
    scratches = Sheet(size)
    for _ in range(170):
        x, y = rng.random(2) * size
        angle, length = rng.uniform(0, math.tau), rng.gamma(2, 50)
        bend = rng.normal(0, 0.12)
        for _ in range(3):
            nx, ny = x + math.cos(angle) * length / 3, y + math.sin(angle) * length / 3
            scratches.stroke((x, y), (nx, ny), 0.2, rng.uniform(0.2, 0.9), 1.0)
            x, y, angle = nx, ny, angle + bend
    height = waves * 1.0 + pits * 0.06 - scratches.a * 0.05
    slope = normal_map(height, 16)
    frost = step(0.52, 0.95, noise(size, 1.7, 24) * 0.75 + noise(size, 0.9, 25) * 0.25)
    rough = np.clip(0.10 + 0.16 * noise(size, 1.4, 26) + 0.30 * scratches.a * 0.6 + 0.5 * frost, 0, 1)
    save("ice-surface", slope[..., :2], rough, frost)


def frost(size=1024):
    """Hoar frost: feathers that grow from seeds along sixfold twigs. RG slope, B how thick, A roughness seen from far."""
    rng = np.random.default_rng(31)
    sheet = Sheet(size)

    def twig(x, y, angle, length, power, depth):
        steps = max(int(length / 7), 2)
        for index in range(steps):
            nx, ny = x + math.cos(angle) * length / steps, y + math.sin(angle) * length / steps
            left = 1 - index / steps
            sheet.stroke((x, y), (nx, ny), (0.5 + 1.2 * left) / (1 + depth * 0.6), power * (0.55 + 0.45 * left), 1.6)
            x, y = nx, ny
            angle += rng.normal(0, 0.035)
            if depth < 2 and index > 0:
                for side in (-1, 1):
                    twig(x, y, angle + side * math.pi / 3, length * 0.34 * left * rng.uniform(0.6, 1.1), power * 0.85, depth + 1)

    for _ in range(150):
        twig(*(rng.random(2) * size), rng.uniform(0, math.tau), 45 + rng.gamma(2.2, 38), rng.uniform(0.3, 1), 0)
    snow = noise(size, 1.25, 32)
    grain = noise(size, 0.35, 33)
    height = blur(sheet.a, 0.9) * 0.55 + snow * 0.75 + grain * 0.10
    slope = normal_map(height, 6)
    save("frost", slope[..., :2], norm(blur(sheet.a, 0.5) * 0.7 + snow * 0.4), 0.72 + 0.25 * grain)


# --- stone and metal ---------------------------------------------------------


def marble(size=1024):
    """Snow stone: pale blue-grey with soft drifts, darker veins and thin silver ones. Colour, then its slope and roughness."""
    rng = np.random.default_rng(41)
    drift, fine = noise(size, 2.1, 42), noise(size, 1.2, 43)
    dx, dy = (noise(size, 2.2, 44) - 0.5) * 150, (noise(size, 2.2, 45) - 0.5) * 150
    veins, bright = Sheet(size), Sheet(size)
    for index in range(16):
        sheet = bright if index % 4 == 0 else veins
        for a, b, strength in crack(rng, rng.random(2) * size, rng.normal(0.7, 0.4), size * rng.uniform(0.6, 1.3), 46, 0.24, 0.2):
            sheet.stroke(a, b, 0.4 + 3.2 * strength * rng.uniform(0.4, 1), 0.25 + 0.7 * strength, 2.5)
    vein = warp(blur(veins.a, 1.6) * 0.5 + blur(veins.a, 12) * 1.6, dx, dy)
    shine = warp(blur(bright.a, 0.7), dx, dy)
    tone = np.clip(0.76 + 0.26 * (drift - 0.5) + 0.10 * (fine - 0.5) - 0.17 * vein, 0, 1)[..., None]
    colour = tone * np.array([0.88, 0.97, 1.08]) + shine[..., None] * np.array([0.22, 0.28, 0.32])
    save("marble-colour", colour)
    rough = np.clip(0.26 + 0.22 * fine + 0.12 * vein - 0.16 * shine, 0, 1)
    slope = normal_map(blur(drift, 2) * 0.5 - vein * 0.10 + fine * 0.05, 6)
    save("marble-surface", slope[..., :2], rough, np.clip(1 - vein * 0.25, 0, 1))


def silver(size=512):
    """Old silver, hammered and rubbed. RG slope, B roughness, A tarnish."""
    near, second, _ = cells(size, 260, 51)
    dent = blur(np.minimum(near / 22, 1) ** 2, 2)
    rub = noise(size, 0.9, 52, wide=(0.12, 3))
    tarnish = step(0.5, 0.95, noise(size, 1.7, 53) * 0.8 + 0.2 * rub)
    slope = normal_map(dent * 0.6 + rub * 0.05, 7)
    save("silver", slope[..., :2], np.clip(0.18 + 0.20 * rub + 0.35 * tarnish, 0, 1), tarnish)


# --- cloth, hair, glass ------------------------------------------------------


def weave(size=512):
    """Twill of a fine cloth. RG slope, B how high the thread lies, A uneven dye. One tile is 16 threads a side of 32 texels."""
    y, x = np.mgrid[0:size, 0:size]
    thread = 32
    u, v = x / (size / thread), y / (size / thread)
    over = ((np.floor(u) + np.floor(v)) % 4) < 2
    warp_way = np.sin(math.pi * (u % 1)) * (0.75 + 0.25 * np.sin(math.pi * ((v + np.floor(u)) % 2) / 2))
    weft_way = np.sin(math.pi * (v % 1)) * (0.75 + 0.25 * np.sin(math.pi * ((u + np.floor(v)) % 2) / 2))
    height = np.where(over, warp_way, weft_way * 0.85)
    height = blur(height, 0.8) + 0.18 * (noise(size, 0.5, 61) - 0.5)
    slope = normal_map(height, 3.2)
    save("weave", slope[..., :2], norm(height), noise(size, 1.6, 62))


def hair(size=512):
    """Strands along V. R how light a strand is, G where along it the shine sits, B gaps between locks, A flyaway wisps."""
    y, x = np.mgrid[0:size, 0:size]
    strand = noise(size, 0.55, 71, wide=(1, 30))
    lock = noise(size, 1.4, 72, wide=(1, 14), highest=60)
    shift = noise(size, 0.9, 73, wide=(1, 10))
    save("hair", norm(strand * 0.65 + lock * 0.35), shift, step(0.18, 0.5, lock), noise(size, 0.3, 74, wide=(1, 40)))


def glass(size=1024):
    """Leaded panes: a lattice of pointed leaves with four-pointed stones between them. RGB the pane as light through
    it, A the lead. One tile is one metre, three leaves across and two high."""
    y, x = np.mgrid[0:size, 0:size] / size
    rng = np.random.default_rng(81)
    across, up = 3, 2
    wave = np.sin(math.tau * up / 2 * y) / (2 * across)
    middle = np.round(x * across) / across
    inside = np.abs(wave) - np.abs(x - middle)  # above 0 in a leaf
    lean = np.sqrt(1 + (math.pi * up / (2 * across) * np.cos(math.tau * up / 2 * y)) ** 2)
    distance = np.abs(inside) / lean
    leaf = inside > 0
    # A rib down each leaf and a small diamond in each stone between.
    node = np.round(y * up) / up
    gap = np.floor(x * across) / across + 0.5 / across
    rib = np.where(leaf, np.abs(x - middle) + 0.0 * y, 1)
    diamond = np.abs(x - gap) * 1.6 + np.abs(y - node)
    distance = np.minimum(distance, np.where(leaf, rib + 0.0035, np.abs(diamond - 0.10) / 1.9))
    which = np.where(leaf, (middle * across % across) * 2 + (x > middle) + 6 * (np.floor(y * up) % up), 24 + (gap * across // 1) % across + 4 * (node * up % up) + 12 * (diamond < 0.10)).astype(int)
    tint = rng.random((64, 3))
    base = np.array([0.06, 0.52, 0.62]) + (tint - 0.5) * np.array([0.08, 0.22, 0.26])
    base = np.where(tint[:, :1] < 0.2, np.array([0.05, 0.27, 0.60]) + (tint - 0.5) * 0.1, base)
    base[36:] = np.array([0.55, 0.90, 0.95])
    ripple = noise(size, 1.0, 83, wide=(3, 0.6))
    colour = base[which % 64] * (0.55 + 0.65 * noise(size, 1.8, 82)[..., None]) * (0.85 + 0.3 * ripple[..., None])
    seedy = Sheet(size)
    for _ in range(260):
        seedy.dot(*(rng.random(2) * size), rng.uniform(0.6, 2.2), rng.uniform(0.2, 0.6), 0.6)
    colour = colour + seedy.a[..., None] * 0.25
    colour = colour * (0.25 + 0.75 * step(0.004, 0.030, distance)[..., None])
    save("glass", colour, 1 - step(0.0045, 0.0068, distance))


# --- the runner --------------------------------------------------------------


def star_distance(u, v, radius):
    """A dendrite snowflake as a signed-looking mask 0 to 1, centred, sixfold."""
    r = np.hypot(u, v) / radius
    a = np.arctan2(v, u)
    a = np.abs((a + math.pi / 6) % (math.pi / 3) - math.pi / 6)
    px, py = r * np.cos(a), r * np.sin(a)
    mask = np.zeros_like(r)
    pixel = 1.2 / (radius * PIXELS)
    def bar(ax, ay, bx, by, wide):
        dx, dy = bx - ax, by - ay
        t = np.clip(((px - ax) * dx + (py - ay) * dy) / (dx * dx + dy * dy), 0, 1)
        d = np.hypot(px - ax - t * dx, py - ay - t * dy)
        return np.clip((wide - d) / pixel + 0.5, 0, 1)
    c, s = math.cos(math.pi / 3), math.sin(math.pi / 3)
    mask = np.maximum(mask, bar(0.0, 0, 0.98, 0, 0.040))
    for at, reach in ((0.34, 0.20), (0.56, 0.30), (0.76, 0.19)):
        mask = np.maximum(mask, bar(at, 0, at + reach * c, reach * s, 0.030))
    hexagon = np.abs(px * math.cos(0) - 0.0)
    ring = np.abs(hexagon - 0.22)
    mask = np.maximum(mask, np.clip((0.028 - ring) / pixel + 0.5, 0, 1) * (r < 0.36))
    tip = np.abs(px - 0.98) + np.abs(py) * 1.7
    return np.maximum(mask, np.clip((0.085 - tip) / pixel + 0.5, 0, 1))


PIXELS = 512


def runner(size=2048):
    """The long carpet. U runs once across it and V once every four metres. RGB cloth, A silver thread."""
    global PIXELS
    wide, long = 3.6, 4.0
    PIXELS = size / wide
    y, x = np.mgrid[0:size, 0:size]
    u, v = (x + 0.5) / size * wide - wide / 2, (y + 0.5) / size * long
    edge = wide / 2 - np.abs(u)
    soft = 1.2 / PIXELS
    line = lambda d, at, half: np.clip((half - np.abs(d - at)) / soft + 0.5, 0, 1)
    thread = np.zeros((size, size))
    for at, half in ((0.075, 0.012), (0.115, 0.005), (0.465, 0.005), (0.505, 0.012)):
        thread = np.maximum(thread, line(edge, at, half))
    # Snowflakes in the border, a diamond between each two.
    step_v = long / 9
    inner = edge - 0.29
    along = (v % step_v) - step_v / 2
    thread = np.maximum(thread, star_distance(inner, along, 0.135))
    between = np.abs(((v + step_v / 2) % step_v) - step_v / 2)
    diamond = np.abs(inner) * 1.0 + between * 1.0
    thread = np.maximum(thread, np.clip((0.036 - diamond) / soft + 0.5, 0, 1))
    thread = np.maximum(thread, line(diamond, 0.062, 0.004))
    # Teeth of small arches look inward from the border.
    teeth = long / 36
    tv = np.abs((v % teeth) - teeth / 2) / (teeth / 2)
    thread = np.maximum(thread, line(edge, 0.505 + 0.075 * (1 - tv**1.5), 0.0045))
    # The field: a damask of large flakes in a darker and a lighter blue, in a hexagonal order.
    field = np.zeros((size, size))
    for row in range(-1, 4):
        for column in range(-2, 3):
            cu, cv = column * 1.2 + (row % 2) * 0.6, (row + 0.5) * long / 2 - long / 4
            for wrap in (-long, 0, long):
                if abs(cv + wrap - long / 2) < long:
                    field = np.maximum(field, star_distance(u - cu, v - (cv + wrap), 0.52))
    inside = np.clip((edge - 0.62) / 0.02, 0, 1)
    field = field * inside
    lattice = np.minimum(np.abs(((u + v / math.sqrt(3)) / 0.3) % 1 - 0.5), np.abs(((u - v / math.sqrt(3)) / 0.3) % 1 - 0.5))
    worn = noise(size, 1.7, 91)
    border = np.clip((0.505 - edge) / 0.01, 0, 1)
    base = np.array([0.07, 0.27, 0.46])
    dark = np.array([0.035, 0.13, 0.26])
    light = np.array([0.15, 0.40, 0.62])
    colour = base[None, None] * np.ones((size, size, 1))
    colour = colour + (dark - base) * (border * 0.85)[..., None]
    colour = colour + (light - base) * (field * 0.75)[..., None]
    colour = colour * (0.80 + 0.40 * worn)[..., None]
    silver_thread = np.array([0.74, 0.84, 0.95])
    colour = colour * (1 - thread[..., None]) + silver_thread * thread[..., None]
    save("runner", colour, np.clip(thread * 0.8 + 0.2, 0, 1))


# --- the files that say which pictures hold numbers ---------------------------


def mats():
    for name in ("ice-depth", "ice-surface", "frost", "marble-surface", "silver", "weave", "hair"):
        # The edges of the thin cracks turn to steps in a smaller map.
        whole = "whole_maps = true\n" if name == "ice-surface" else ""
        (OUT / f"tex-{name}.mat").write_text(f"# Numbers, not colour: assetc keeps them linear.\npacked_pbr = tex-{name}.png\n{whole}")


ALL = {f.__name__.replace("_", "-"): f for f in (ice_depth, ice_surface, frost, marble, silver, weave, hair, glass, runner, mats)}
if __name__ == "__main__":
    for name in sys.argv[1:] or ALL:
        ALL[name]()
