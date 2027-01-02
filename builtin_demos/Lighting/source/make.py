"""Makes the six faces of the sky in the Causeway of `Lighting.luau`: a fair day in flat colours.

    uv run --with numpy --with pillow builtin_demos/Lighting/source/make.py

Every pixel is a function of the direction it is seen in, so the faces meet with no seam.
"""

from pathlib import Path

import numpy as np
from PIL import Image

PACK = Path(__file__).resolve().parents[1] / "assets/image/sky"
SIDE = 512

# For each face: what its middle looks along, and which way its picture's right and down go.
FACES = {
    "front": ((0, 0, -1), (1, 0, 0), (0, -1, 0)),
    "back": ((0, 0, 1), (-1, 0, 0), (0, -1, 0)),
    "right": ((1, 0, 0), (0, 0, 1), (0, -1, 0)),
    "left": ((-1, 0, 0), (0, 0, -1), (0, -1, 0)),
    "up": ((0, 1, 0), (1, 0, 0), (0, 0, 1)),
    "down": ((0, -1, 0), (1, 0, 0), (0, 0, -1)),
}

ZENITH = np.array([38, 104, 196]) / 255
MIDDLE = np.array([92, 164, 226]) / 255
HORIZON = np.array([206, 230, 240]) / 255
GROUND = np.array([122, 142, 128]) / 255
CLOUD = np.array([252, 252, 250]) / 255
SHADE = np.array([176, 202, 226]) / 255


def smooth(low, high, value):
    share = np.clip((value - low) / (high - low), 0, 1)
    return share * share * (3 - 2 * share)


def noise(points, seed):
    """Value noise on a lattice, 0 to 1."""
    cell = np.floor(points).astype(np.int64)
    part = points - cell
    part = part * part * part * (part * (part * 6 - 15) + 10)
    total = np.zeros(points.shape[:-1])
    for corner in np.ndindex(2, 2, 2):
        at = (cell + corner).astype(np.uint64)
        mixed = at[..., 0] * np.uint64(0x9E3779B97F4A7C15) ^ at[..., 1] * np.uint64(0xC2B2AE3D27D4EB4F)
        mixed ^= at[..., 2] * np.uint64(0x165667B19E3779F9) ^ np.uint64(seed)
        mixed = (mixed ^ (mixed >> np.uint64(30))) * np.uint64(0xBF58476D1CE4E5B9)
        mixed = (mixed ^ (mixed >> np.uint64(27))) * np.uint64(0x94D049BB133111EB)
        value = (mixed >> np.uint64(40)).astype(float) / 2**24
        weight = np.ones_like(total)
        for axis in range(3):
            weight *= part[..., axis] if corner[axis] else 1 - part[..., axis]
        total += weight * value
    return total


def heap(points, seed):
    """Rounded lumps: octaves of noise folded so that each has a soft top and a sharp foot."""
    total = np.zeros(points.shape[:-1])
    reach, share = 0.0, 1.0
    for octave in range(5):
        total += share * (1 - np.abs(noise(points * 2**octave, seed + octave) * 2 - 1))
        reach += share
        share *= 0.5
    return total / reach


def sky(way):
    up = way[..., 1]
    colour = HORIZON + (MIDDLE - HORIZON) * smooth(0.0, 0.32, up)[..., None]
    colour += (ZENITH - colour) * smooth(0.25, 0.95, up)[..., None]
    colour += (GROUND - colour) * smooth(0.0, -0.06, up)[..., None]
    # Clouds on a flat ceiling, which goes to the horizon in ever flatter bands.
    ceiling = np.maximum(up, 0.0) + 0.16
    place = np.stack([way[..., 0] / ceiling, np.zeros_like(up), way[..., 2] / ceiling], -1) * 2.0
    cover = noise(place * 0.7, 91) * 0.5 + heap(place, 17) * 0.62
    cloud = smooth(0.61, 0.66, cover) * smooth(0.02, 0.12, up)
    # The same clouds a little nearer the sun: where they are thinner there, this side is lit.
    lit = noise((place + (0.16, 0, 0.22)) * 0.7, 91) * 0.5 + heap(place + (0.16, 0, 0.22), 17) * 0.62
    light = smooth(-0.05, 0.05, cover - lit)
    body = SHADE + (CLOUD - SHADE) * light[..., None]
    return colour + (body - colour) * cloud[..., None]


def main():
    line = (np.arange(SIDE) + 0.5) / SIDE * 2 - 1
    across, down = np.meshgrid(line, line)
    for name, (middle, right, low) in FACES.items():
        way = np.array(middle) + across[..., None] * np.array(right) + down[..., None] * np.array(low)
        way = way / np.linalg.norm(way, axis=-1, keepdims=True)
        Image.fromarray((np.clip(sky(way), 0, 1) * 255 + 0.5).astype(np.uint8)).save(PACK / f"{name}.png", optimize=True)


if __name__ == "__main__":
    main()
