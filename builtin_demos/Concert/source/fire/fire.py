# Fire for the flame jets and the fireballs: burning gas as a volume of noise that is carried along, seen from the side
# and kept as sheets of 64 frames, eight in a row.
# `uv run --with numpy --with scipy --with pillow --with numba python fire.py [jet blast]`
#
# Red is light, green is how much of what lies behind is hidden. A shader turns red into the colours of fire.
# The jet: frames 0 to 15 light it, 16 to 31 burn and join on to themselves, 32 to 63 let it go. 32 frames are a second.
import sys
from concurrent.futures import ProcessPoolExecutor
from functools import lru_cache
from pathlib import Path

import numba
import numpy as np
from PIL import Image
from scipy.ndimage import map_coordinates

OUT = Path(__file__).resolve().parents[2] / "assets/image/fire"
FPS = 32
SIZE = 64
CELLS = {"jet": (128, 256), "blast": (192, 192)}


@lru_cache
def volume(seed):
    """Noise that joins on to itself on every side, from -1 to 1, billowed so that it has round lumps and sharp creases."""
    random = np.random.default_rng(seed)
    out, weight = np.zeros((SIZE,) * 3), 0.0
    for octave, cells in enumerate((4, 8, 16, 32)):
        grid = random.uniform(-1, 1, (cells,) * 3)
        at = np.arange(SIZE) * cells / SIZE
        points = np.stack(np.meshgrid(at, at, at, indexing="ij"))
        layer = map_coordinates(grid, points, order=3, mode="grid-wrap")
        strength = 0.55 ** octave
        out += strength * (1 - 2 * np.abs(layer) / 0.6)
        weight += strength
    out -= out.mean()
    return np.clip(out / out.std() / 2.2, -1.2, 1.2).astype(np.float32)


@numba.njit(fastmath=True, cache=False)
def look_up(grid, x, y, z, out):
    for i in range(out.size):
        a, b, c = x[i] * SIZE, y[i] * SIZE, z[i] * SIZE
        i0, j0, k0 = int(np.floor(a)), int(np.floor(b)), int(np.floor(c))
        f, g, h = a - i0, b - j0, c - k0
        i0, j0, k0 = i0 % SIZE, j0 % SIZE, k0 % SIZE
        i1, j1, k1 = (i0 + 1) % SIZE, (j0 + 1) % SIZE, (k0 + 1) % SIZE
        near = (grid[i0, j0, k0] * (1 - h) + grid[i0, j0, k1] * h) * (1 - g) + (grid[i0, j1, k0] * (1 - h) + grid[i0, j1, k1] * h) * g
        far = (grid[i1, j0, k0] * (1 - h) + grid[i1, j0, k1] * h) * (1 - g) + (grid[i1, j1, k0] * (1 - h) + grid[i1, j1, k1] * h) * g
        out[i] = near * (1 - f) + far * f


def noise(grid, x, y, z):
    """The noise at points, one unit being a whole block of it."""
    x, y, z = (np.ascontiguousarray(part, np.float32) for part in np.broadcast_arrays(x, y, z))
    out = np.empty(x.shape, np.float32)
    look_up(grid, x.ravel(), y.ravel(), z.ravel(), out.ravel())
    return out


def gather(heat, thick, step):
    """Light and cover along the view, from the near side to the far one."""
    through = np.exp(-np.cumsum(thick, 0) * step)
    light = (heat * thick * through).sum(0) * step
    return light, 1 - through[-1]


def smooth(low, high, value):
    t = np.clip((value - low) / (high - low), 0, 1)
    return t * t * (3 - 2 * t)


def jet(frame):
    """Gas shot straight up: fast at the mouth, slower and wider above. The picture is 5 wide and 10 high."""
    wide, high = CELLS["jet"]
    grid, bend = volume(1), volume(2)
    x = (np.arange(wide) + .5) / wide * 5 - 2.5
    y = 10 - (np.arange(high) + .5) / high * 10
    z = np.linspace(-1.7, 1.7, 30)
    Z, Y, X = np.meshgrid(z, y, x, indexing="ij")
    time = frame / FPS
    loop = 16 / FPS
    # How long ago the gas at a height left the mouth, and back.
    ages = np.linspace(0, 2.4, 600)
    heights = 6.6 * (1 - np.exp(-ages / 0.30)) + 1.6 * ages
    age = np.interp(Y, heights, ages)
    began, ended = 0.0, (32 / FPS if frame >= 32 else np.inf)
    left = time - age  # when the gas here left the mouth
    radius = 0.10 + 0.135 * Y ** 0.92 + 0.35 * np.maximum(0, age - 0.35)
    # Swings about the middle line, more the longer it flies. Everything joins on after the loop.
    swing = age * 0.9
    sx = X + swing * 0.55 * noise(bend, 0.1, left / loop, 0.3 + age * 0.15)
    sz = Z + swing * 0.55 * noise(bend, 0.6, left / loop, 0.8 + age * 0.15)
    out = np.sqrt(sx ** 2 + sz ** 2) / radius
    turn = age * 0.35
    lumps = noise(grid, sx * 0.30 + 0.2, left / loop * 1.0, sz * 0.30 + turn)
    fine = noise(grid, sx * 0.8, left / loop * 2.0 + 0.4, sz * 0.8 - turn * 1.4)
    # Round ends where the gas began and where it was cut off.
    top = np.interp(max(time - began, 0), ages, heights)
    end = np.maximum(0, (Y - top + radius * 1.1) / (radius * 1.1))
    if np.isfinite(ended):
        foot = np.interp(max(time - ended, 0), ages, heights)
        end = np.maximum(end, np.maximum(0, (foot + radius * 1.3 - Y) / (radius * 1.3)))
    if frame >= 16 and frame < 32:
        end = 0 * Y
    shape = 1.05 - np.sqrt(out ** 2 + end ** 2) + (0.62 * lumps + 0.34 * fine) * np.clip(0.25 + age * 1.6, 0, 1.15)
    burnt = smooth(0.42, 1.0, age + 0.16 * lumps)
    shape -= burnt * 1.25
    thick = smooth(0.0, 0.35, shape) * 3.6
    heat = np.clip(1.25 - 0.95 * age + 0.3 * shape, 0.12, 1.5) * (1 - 0.7 * burnt)
    return gather(heat, thick, z[1] - z[0])


def blast(frame):
    """A ball of fire that bursts, rolls over itself while it rises, and burns out from its creases."""
    wide, high = CELLS["blast"]
    grid = volume(3)
    x = (np.arange(wide) + .5) / wide * 2 - 1
    y = 1 - (np.arange(high) + .5) / high * 2
    z = np.linspace(-0.9, 0.9, 40)
    Z, Y, X = np.meshgrid(z, y, x, indexing="ij")
    time = (frame + 1) / FPS
    size = 0.20 + 0.42 * (1 - np.exp(-time / 0.13)) + 0.10 * time
    middle = -0.34 + 0.34 * time ** 0.9
    ox, oy, oz = X / size, (Y - middle) / size, Z / size
    ring = np.sqrt(ox ** 2 + oz ** 2)
    # The gas rolls up in the middle and down at the side, about a ring.
    rx, ry = ring - 0.55, oy
    near = np.exp(-(rx ** 2 + ry ** 2) * 1.6)
    angle = -1.5 * min(time, 0.7) * near
    c, s = np.cos(angle), np.sin(angle)
    back = np.maximum(0.05, 0.55 + rx * c - ry * s)
    up = rx * s + ry * c
    grow = back / np.maximum(ring, 1e-3)
    mx, mz = ox * grow, oz * grow
    lumps = noise(grid, mx * 0.30 + 0.1, up * 0.30, mz * 0.30 + 0.05 * time)
    fine = noise(grid, mx * 0.85, up * 0.85 + 0.3, mz * 0.85 - 0.1 * time)
    far = np.sqrt(ring ** 2 + (oy * np.where(oy < 0, 1.15, 1.0)) ** 2)
    shape = 0.80 - far + 0.42 * lumps + 0.26 * fine
    burnt = smooth(0.20, 1.15, time - 0.35 * lumps)
    shape -= burnt * 1.15
    thick = smooth(0.0, 0.22, shape) * 9
    heat = np.clip(1.35 - 0.85 * time + 0.45 * lumps + 0.3 * shape, 0.05, 1.5) * (1 - 0.75 * burnt)
    return gather(heat, thick, z[1] - z[0])


def cell(job):
    name, frame = job
    light, cover = {"jet": jet, "blast": blast}[name](frame)
    high, wide = light.shape
    # Nothing touches the edge of a cell, or the next frame would show there.
    x, y = np.abs(np.arange(wide) - wide / 2 + .5) / (wide / 2), np.arange(high)[::-1] / high
    fade = smooth(0, 0.10, 1 - x)[None, :] * smooth(0, 0.06, 1 - y)[:, None]
    if name == "blast":
        fade = fade * smooth(0, 0.05, y + 0.01)[:, None]
    return np.stack([np.clip(light * fade / 1.4, 0, 1) ** 0.5, np.clip(cover * fade, 0, 1)], -1)


def main(names):
    OUT.mkdir(parents=True, exist_ok=True)
    with ProcessPoolExecutor(4) as pool:
        for name in names:
            w, h = CELLS[name]
            out = np.zeros((h * 8, w * 8, 3), np.uint8)
            for index, image in enumerate(pool.map(cell, [(name, k) for k in range(64)])):
                out[index // 8 * h:(index // 8 + 1) * h, index % 8 * w:(index % 8 + 1) * w, :2] = image * 255
            Image.fromarray(out).save(OUT / f"{name}.png", optimize=True)
            print("made", name)


if __name__ == "__main__":
    main(sys.argv[1:] or list(CELLS))
