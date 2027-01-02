"""The particle and decal images of the ice pack: white, the shape lives in the alpha.

uv run --no-project --with numpy --with pillow python crystal_images.py [name ...]
"""
import math
import random
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageChops, ImageDraw, ImageFilter

OUT = Path(__file__).resolve().parents[2] / "assets/image/ice"
FINE = 4  # Everything drawn with lines is drawn this much larger and scaled down.


def save(name, alpha):
    """`alpha` is an array 0..1 or a greyscale picture."""
    if isinstance(alpha, Image.Image):
        alpha = np.asarray(alpha, dtype=np.float32) / 255
    solid = np.full((*alpha.shape, 4), 255, np.uint8)
    solid[..., 3] = np.clip(alpha * 255 + 0.5, 0, 255).astype(np.uint8)
    path = OUT / f"{name}.png"
    Image.fromarray(solid).save(path, optimize=True)
    edge = max(solid[0, :, 3].max(), solid[-1, :, 3].max(), solid[:, 0, 3].max(), solid[:, -1, 3].max())
    print(f"IMAGE {name}: {alpha.shape[0]} px, {path.stat().st_size} bytes, mean alpha {alpha.mean():.3f}, edge {edge}")


def grid(size):
    """Coordinates from -1 to 1 across the picture, y up, and the distance from the middle."""
    line = (np.arange(size, dtype=np.float32) + 0.5) / size * 2 - 1
    x, y = np.meshgrid(line, -line)
    return x, y, np.hypot(x, y)


def noise(size, cells, seed, octaves=5):
    """Smooth value noise 0..1 that repeats at the edges."""
    rng = np.random.default_rng(seed)
    total, weight, scale = np.zeros((size, size), np.float32), 0.0, 1.0
    for _ in range(octaves):
        if cells > size:
            break
        values = rng.random((cells, cells), np.float32)
        at = np.arange(size) / size * cells
        low = at.astype(int)
        part = at - low
        part = (part * part * (3 - 2 * part)).astype(np.float32)
        high = (low + 1) % cells
        rows = values[low] * (1 - part[:, None]) + values[high] * part[:, None]
        total += scale * (rows[:, low] * (1 - part) + rows[:, high] * part)
        weight, scale, cells = weight + scale, scale * 0.5, cells * 2
    return total / weight


def smooth(low, high, value):
    t = np.clip((value - low) / (high - low), 0, 1)
    return t * t * (3 - 2 * t)


class Pen:
    """Draws on a picture whose middle is (0, 0) and whose half side is 1, y up."""

    def __init__(self, size):
        self.size, self.big = size, size * FINE
        self.image = Image.new("L", (self.big, self.big), 0)
        self.draw = ImageDraw.Draw(self.image)

    def at(self, p):
        return ((p[0] + 1) / 2 * self.big, (1 - p[1]) / 2 * self.big)

    def poly(self, points, shade=1.0):
        self.draw.polygon([self.at(p) for p in points], fill=round(shade * 255))

    def bar(self, a, b, wide, narrow=None, shade=1.0, tip=0.8):
        """A straight bar with pointed ends, `narrow` wide at b."""
        narrow = wide if narrow is None else narrow
        dx, dy = b[0] - a[0], b[1] - a[1]
        size = math.hypot(dx, dy) or 1
        dx, dy = dx / size, dy / size
        w, n = wide / 2, narrow / 2
        self.poly([(a[0] - dx * w * tip, a[1] - dy * w * tip), (a[0] - dy * w, a[1] + dx * w), (b[0] - dy * n, b[1] + dx * n),
                   (b[0] + dx * narrow * tip, b[1] + dy * narrow * tip), (b[0] + dy * n, b[1] - dx * n), (a[0] + dy * w, a[1] - dx * w)], shade)

    def ring(self, radius, wide, shade=1.0, sides=0, turn=0.0):
        """A circle, or with `sides` the outline of a regular shape."""
        if sides:
            corners = [polar(radius, turn + k * math.tau / sides) for k in range(sides)]
            for p, q in zip(corners, corners[1:] + corners[:1]):
                self.bar(p, q, wide, shade=shade, tip=0.5)
            return
        # Two filled discs would wipe what lies inside, so the ring is a closed line.
        outer = radius + wide / 2
        a, b = self.at((-outer, outer)), self.at((outer, -outer))
        self.draw.ellipse([*a, *b], outline=round(shade * 255), width=max(1, round(wide / 2 * self.big)))

    def small(self):
        return self.image.resize((self.size, self.size), Image.LANCZOS)


def polar(radius, angle):
    """A point at that angle, clockwise from straight up."""
    return (radius * math.sin(angle), radius * math.cos(angle))


def arm(u, v, angle):
    return (u * math.sin(angle) + v * math.cos(angle), u * math.cos(angle) - v * math.sin(angle))


# Side branches (start, length, width), rings (radius, width, sides), diamonds (middle, long, wide).
FLAKES = [
    dict(spine=0.05, twigs=[(0.26, 0.17, 0.04), (0.42, 0.30, 0.045), (0.59, 0.25, 0.04), (0.74, 0.15, 0.034), (0.85, 0.08, 0.028)], rings=[(0.2, 0.036, 6)], gems=[], heart=0.13),
    dict(spine=0.055, twigs=[(0.5, 0.27, 0.05), (0.66, 0.16, 0.04)], rings=[(0.33, 0.045, 6), (0.45, 0.026, 6)], gems=[(0.86, 0.22, 0.13), (0.33, 0.17, 0.12)], heart=0.16),
    dict(spine=0.08, twigs=[(0.24, 0.23, 0.07), (0.47, 0.31, 0.07), (0.7, 0.21, 0.062)], rings=[], gems=[], heart=0.15),
    dict(spine=0.05, twigs=[(0.2, 0.12, 0.036), (0.36, 0.36, 0.045), (0.66, 0.2, 0.04), (0.8, 0.1, 0.03)], rings=[(0.14, 0.036, 6)], gems=[(0.9, 0.12, 0.08)], heart=0.1, fern=True),
]


def flake(design, size=256):
    pen = Pen(size)
    for k in range(6):
        angle = k * math.pi / 3
        pen.bar((0, 0), polar(0.93, angle), design["spine"], design["spine"] * 0.6)
        for start, long, wide in design["twigs"]:
            for hand in (1, -1):
                end = (start + long * 0.5, hand * long * 0.866)
                pen.bar(arm(start, 0, angle), arm(*end, angle), wide, wide * 0.55)
                if design.get("fern") and long > 0.18:
                    for share in (0.42, 0.72):
                        root = (start + long * 0.5 * share, hand * long * 0.866 * share)
                        pen.bar(arm(*root, angle), arm(root[0] + long * 0.3 * (1.2 - share), root[1], angle), wide * 0.7, wide * 0.4)
        for middle, long, wide in design["gems"]:
            pen.poly([arm(middle + long / 2, 0, angle), arm(middle, wide / 2, angle), arm(middle - long / 2, 0, angle), arm(middle, -wide / 2, angle)])
    for radius, wide, sides in design["rings"]:
        pen.ring(radius, wide, sides=sides)
    pen.poly([polar(design["heart"], k * math.pi / 3 + math.pi / 6) for k in range(6)])
    pen.poly([polar(design["heart"] * 0.55, k * math.pi / 3) for k in range(6)], 0.45)
    crisp = pen.small()
    # A faint halo keeps the flake alive when it is a few pixels wide.
    halo = crisp.filter(ImageFilter.GaussianBlur(size / 42)).point(lambda v: int(v * 0.3))
    rim = 1 - smooth(0.93, 1.0, grid(size)[2])
    return np.maximum(np.asarray(crisp, np.float32), np.asarray(halo, np.float32) * rim) / 255


def snow(size=64):
    x, y, r = grid(size)
    lumps = noise(size, 4, 3, 3) - 0.5
    return (1 - smooth(0.25, 0.92, r * (1 + 0.45 * lumps))) ** 1.3 * 0.95


def mist(size=512):
    x, y, r = grid(size)
    # The noise bends its own coordinates, which draws it out into wisps.
    a, b = noise(size, 3, 41, 5), noise(size, 3, 42, 5)
    rows, columns = np.mgrid[0:size, 0:size]
    bend = size * 0.34
    detail = noise(size, 4, 43, 7)
    wisps = detail[(rows + (a - 0.5) * bend * 2).astype(int) % size, (columns + (b - 0.5) * bend * 2).astype(int) % size]
    body = 1 - smooth(0.12, 0.96, np.hypot(x * 0.96, y * 1.12) * (1 + 0.5 * (a - 0.5)))
    return np.clip(body ** 1.15 * smooth(0.12, 0.8, wisps) * (1 - smooth(0.8, 0.98, r)), 0, 1) * 0.85


def glint(size=128):
    x, y, r = grid(size)
    x, y = np.abs(x), np.abs(y)

    def ray(along, across, long, wide):
        reach = np.clip(1 - along / long, 0, 1)
        return reach ** 1.6 * np.exp(-((across / (wide * (0.25 + reach))) ** 2))

    slant, other = np.abs(x - y) / math.sqrt(2), (x + y) / math.sqrt(2)
    total = np.maximum(ray(y, x, 0.97, 0.028), ray(x, y, 0.8, 0.028)) + 0.55 * ray(other, slant, 0.36, 0.03)
    return np.clip(total + np.exp(-((r / 0.09) ** 2)) + 0.28 * np.exp(-((r / 0.26) ** 2)) * (1 - smooth(0.6, 0.95, r)), 0, 1)


def shard(size=128):
    """A cut shard: four facets of unequal strength and a bright rim."""
    pen = Pen(size)
    top, low, left, right, belt = (0.12, 0.94), (-0.1, -0.94), (-0.36, 0.12), (0.34, -0.06), (-0.04, 0.2)
    for points, shade in (((top, left, belt), 0.62), ((top, belt, right), 0.9), ((low, left, belt), 0.4), ((low, belt, right), 0.7)):
        pen.poly(points, shade)
    for p, q in ((top, left), (left, low), (low, right), (right, top), (top, belt), (belt, low), (left, belt), (belt, right)):
        pen.bar(p, q, 0.035, shade=1.0, tip=0.3)
    return np.asarray(pen.small(), np.float32) / 255


def mote(size=64):
    _, _, r = grid(size)
    return np.clip(np.exp(-((r / 0.16) ** 2)) + 0.5 * np.exp(-((r / 0.38) ** 2)), 0, 1) * (1 - smooth(0.75, 0.98, r))


def ring(size=512):
    """A shock of frost: a sharp front, needles that shoot out of it, and a trail of mist inside."""
    x, y, r = grid(size)
    pen = Pen(size)
    rng = random.Random(5)
    for k in range(150):
        angle = k * math.tau / 150 + rng.uniform(-0.02, 0.02)
        long = 0.05 + 0.15 * rng.random() ** 2.2
        way = angle + rng.uniform(-0.05, 0.05)
        pen.bar(polar(0.735, angle), polar(0.735 + long, way), rng.uniform(0.010, 0.024), 0.003, rng.uniform(0.55, 1.0))
        if long > 0.12:
            for hand in (1, -1):
                root = polar(0.735 + long * 0.45, (angle + way) / 2)
                tip = (root[0] + 0.045 * math.sin(way + hand * 1.05), root[1] + 0.045 * math.cos(way + hand * 1.05))
                pen.bar(root, tip, 0.008, 0.003, 0.8)
    needles = np.asarray(pen.small(), np.float32) / 255
    grain = noise(size, 12, 7, 5)
    front = np.exp(-(((r - 0.735) / 0.012) ** 2)) + 0.5 * np.exp(-(((r - 0.735) / 0.045) ** 2))
    trail = smooth(0.34, 0.735, r) ** 2.2 * (r < 0.745) * smooth(0.25, 0.75, grain) * 0.6
    return np.clip(np.maximum(needles, front * (0.65 + 0.5 * grain)) + trail, 0, 1) * (1 - smooth(0.96, 1.0, r))


def rune(pen, middle, angle, size, seed):
    """An invented sign: a stave with two or three strokes cut from six fixed ones, so all signs share one hand."""
    rng = random.Random(seed)
    strokes = [((0, 0.5), (0.42, 0.12)), ((0.42, 0.12), (0, -0.1)), ((0, 0.1), (-0.42, 0.42)), ((0, -0.15), (0.4, -0.5)), ((0, -0.5), (-0.4, -0.12)), ((-0.42, 0.42), (-0.42, 0.0))]
    chosen = rng.sample(strokes, 3 if seed % 2 else 2)

    def place(p):
        u, v = p[1] * size, p[0] * size
        q = arm(u, v, angle)
        return (middle[0] + q[0], middle[1] + q[1])

    for a, b in [((0, 0.62), (0, -0.62)), *chosen]:
        pen.bar(place(a), place(b), size * 0.13, shade=1.0, tip=0.6)
    if seed % 3 == 0:
        pen.poly([place(p) for p in ((0.36, 0.52), (0.46, 0.4), (0.36, 0.28), (0.26, 0.4))])


def runes(size=1024):
    """The magic circle: rings, two bands of signs, a sixfold star and a snowflake heart."""
    pen = Pen(size)
    for radius, wide, shade in ((0.965, 0.012, 1), (0.935, 0.004, 0.8), (0.80, 0.006, 0.9), (0.775, 0.003, 0.7), (0.368, 0.008, 1), (0.352, 0.003, 0.8), (0.262, 0.003, 0.7)):
        pen.ring(radius, wide, shade)
    for k in range(36):
        angle = k * math.tau / 36
        if k % 6:
            rune(pen, polar(0.868, angle), angle, 0.074, k)
        else:
            # A small star marks each arm of the great one.
            for n in range(6):
                pen.bar(polar(0.868, angle), tuple(a + b for a, b in zip(polar(0.868, angle), polar(0.045, angle + n * math.pi / 3))), 0.012, 0.004)
    for k in range(180):
        angle = k * math.tau / 180
        pen.bar(polar(0.935, angle), polar(0.935 + (0.022 if k % 5 == 0 else 0.011), angle), 0.003, shade=0.85, tip=0)
    for turn, wide in ((0.0, 0.010), (math.pi / 6, 0.005)):
        for first in (0, 1):
            corners = [polar(0.775, turn + first * math.pi / 3 + k * math.tau / 3) for k in range(3)]
            inner = [polar(0.715, turn + first * math.pi / 3 + k * math.tau / 3) for k in range(3)]
            for p, q in zip(corners, corners[1:] + corners[:1]):
                pen.bar(p, q, wide, tip=0.4)
            if turn == 0:
                for p, q in zip(inner, inner[1:] + inner[:1]):
                    pen.bar(p, q, 0.0035, shade=0.75, tip=0.4)
    for k in range(6):
        angle = k * math.pi / 3
        # Diamonds hang between the points of the star.
        between = angle + math.pi / 6
        pen.poly([polar(0.70, between), arm(0.60, 0.045, between), polar(0.50, between), arm(0.60, -0.045, between)], 0.95)
        pen.poly([polar(0.675, between), arm(0.60, 0.030, between), polar(0.525, between), arm(0.60, -0.030, between)], 0.0)
        pen.bar(polar(0.555, between), polar(0.645, between), 0.012, 0.004)
        rune(pen, polar(0.307, between), between, 0.052, 40 + k)
        rune(pen, polar(0.307, angle), angle, 0.052, 50 + k)
        pen.bar((0, 0), polar(0.238, angle), 0.017, 0.008)
        for start, long, wide in ((0.075, 0.055, 0.012), (0.125, 0.08, 0.012), (0.18, 0.05, 0.010)):
            for hand in (1, -1):
                pen.bar(arm(start, 0, angle), arm(start + long * 0.5, hand * long * 0.866, angle), wide, wide * 0.5)
    pen.ring(0.056, 0.009, sides=6)
    crisp = pen.small()
    halo = crisp.filter(ImageFilter.GaussianBlur(7)).point(lambda v: int(v * 0.45))
    return ImageChops.lighter(crisp, halo)


def feather(size=128):
    """A curled down feather: barbs that sweep back from a bent quill, split in two places."""
    pen = Pen(size)
    rng = random.Random(9)

    def quill(t):
        return (-0.62 + 1.3 * t, -0.62 + 1.05 * t + 0.42 * math.sin(t * math.pi) * 0.9)

    for k in range(130):
        t = 0.14 + 0.86 * k / 129
        p = quill(t)
        way = math.atan2(quill(t)[0] - quill(t - 0.02)[0], quill(t)[1] - quill(t - 0.02)[1])
        broad = 0.40 * math.sin(math.pi * min(1, (t - 0.08) / 0.92) ** 0.75) ** 0.8 + 0.03
        for hand, reach in ((1, 0.72), (-1, 1.0)):
            split = 0.55 if (hand > 0 and 0.42 < t < 0.47) or (hand < 0 and 0.62 < t < 0.66) else 1.0
            long = broad * reach * split * rng.uniform(0.9, 1.05)
            bent = way + hand * 0.62
            middle = (p[0] + long * 0.55 * math.sin(bent), p[1] + long * 0.55 * math.cos(bent))
            tip = (middle[0] + long * 0.5 * math.sin(way + hand * 0.36), middle[1] + long * 0.5 * math.cos(way + hand * 0.36))
            shade = 0.72 if hand > 0 else 0.92
            pen.bar(p, middle, 0.022, 0.020, shade * rng.uniform(0.88, 1.0), 0.2)
            pen.bar(middle, tip, 0.020, 0.006, shade * rng.uniform(0.75, 0.95), 0.2)
    points = [quill(k / 30) for k in range(31)]
    for k, (p, q) in enumerate(zip(points, points[1:])):
        pen.bar(p, q, 0.034 * (1 - 0.8 * k / 30), shade=1.0, tip=0.2)
    return np.asarray(pen.small(), np.float32) / 255


def fern(pen, rng, at, way, long, wide, depth):
    """A frost fern: a stem that bends a little, with branches at 60 degrees that shorten towards the tip."""
    steps = max(4, int(long / 0.022))
    bend = rng.uniform(-0.05, 0.05)
    place = at
    for k in range(steps):
        t = k / steps
        way += bend / 3
        after = (place[0] + long / steps * math.sin(way), place[1] + long / steps * math.cos(way))
        pen.bar(place, after, wide * (1 - 0.75 * t), shade=1 - 0.45 * t, tip=0.3)
        if depth and k:
            for hand in (1, -1):
                fern(pen, rng, after, way + hand * math.pi / 3, long * 0.36 * (1 - 0.8 * t) * rng.uniform(0.6, 1.15), wide * 0.6, depth - 1)
        place = after


def frostedge(size=1024):
    """Frost that creeps in from all four edges and leaves the middle clear."""
    x, y, _ = grid(size)
    pen = Pen(size)
    rng = random.Random(21)
    for side in range(4):
        for k in range(26):
            along = -1 + 2 * (k + rng.random()) / 26
            corner = abs(along) ** 3
            long = 0.16 + 0.34 * rng.random() ** 2 + 0.22 * corner
            at = ((along, -1.0), (1.0, along), (along, 1.0), (-1.0, along))[side]
            way = (0, -math.pi / 2, math.pi, math.pi / 2)[side]
            fern(pen, rng, at, way + rng.uniform(-0.5, 0.5), long, 0.009, 2 if long > 0.3 else 1)
    ferns = np.asarray(pen.small(), np.float32) / 255
    depth = 1 - np.maximum(np.abs(x), np.abs(y))
    grain, fine = noise(size, 6, 31, 6), noise(size, 40, 32, 5)
    crust = (1 - smooth(0.0, 0.34, depth + (grain - 0.5) * 0.4)) * (0.45 + 0.5 * smooth(0.3, 0.7, fine))
    return np.clip(np.maximum(ferns * (1 - smooth(0.45, 0.85, depth)), crust * 0.85) + ferns * crust * 0.4, 0, 1)


IMAGES = {
    **{f"fx-flake-{k + 1}": (lambda design=design: flake(design)) for k, design in enumerate(FLAKES)},
    "fx-snow": snow, "fx-mist": mist, "fx-glint": glint, "fx-shard": shard, "fx-mote": mote, "fx-ring": ring, "fx-runes": runes,
    "fx-feather": feather, "fx-frostedge": frostedge,
}
for name in sys.argv[1:] or IMAGES:
    save(name, IMAGES[name]())
