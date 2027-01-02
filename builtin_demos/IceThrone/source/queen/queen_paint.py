"""Pictures made in numpy: PNG files, smooth noise, and baking a colour told in space onto a mesh's UVs."""
import os
import struct
import zlib

import numpy as np

from queen_glb import IMAGES


def save(name, pixels, numbers=None):
    """Writes rows of 0 to 1 values, top row first, as an 8 bit PNG. Three channels, four or one. `numbers` is "normal" or
    "roughness" for a picture that holds no colour: a .mat file beside it then says so, or assetc would bend its values."""
    pixels = np.clip(np.asarray(pixels, float) * 255 + 0.5, 0, 255).astype(np.uint8)
    if pixels.ndim == 2:
        pixels = pixels[..., None]
    high, wide, deep = pixels.shape
    kind = {1: 0, 3: 2, 4: 6}[deep]
    # Each row is told as the change from the row above, or from the pixel to the left, whichever is flatter.
    flat = pixels.reshape(high, -1).astype(np.int16)
    up = np.vstack([np.zeros((1, flat.shape[1]), np.int16), flat[:-1]])
    left = np.hstack([np.zeros((high, deep), np.int16), flat[:, :-deep]])
    a, b = (flat - up) & 255, (flat - left) & 255
    cost = lambda v: np.minimum(v, 256 - v).sum(1)
    pick = cost(a) <= cost(b)
    rows = np.where(pick[:, None], a, b).astype(np.uint8)
    raw = np.hstack([np.where(pick, 2, 1).astype(np.uint8)[:, None], rows]).tobytes()
    chunk = lambda tag, body: struct.pack(">I", len(body)) + tag + body + struct.pack(">I", zlib.crc32(tag + body))
    path = os.path.join(IMAGES, name)
    with open(path, "wb") as out:
        out.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", wide, high, 8, kind, 0, 0, 0)))
        out.write(chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))
    if numbers:
        with open(path[:-4] + ".mat", "w") as out:
            out.write(f"# Numbers, not colour: assetc keeps them linear.\n{numbers} = {name}\n")
    print(f"PNG queen/{name}: {wide} x {high}, {os.path.getsize(path)} bytes")


def rgb(*values):
    return np.array(values, float) / 255


def noise(shape, cells, seed, wrap=True):
    """Smooth noise from -1 to 1 that repeats at the edges. `cells` is how many bumps fit down and across."""
    rng = np.random.default_rng(seed)
    cells = (max(int(cells[0]), 1), max(int(cells[1]), 1))
    grid = rng.uniform(-1, 1, cells)
    y = np.linspace(0, cells[0], shape[0], endpoint=False)
    x = np.linspace(0, cells[1], shape[1], endpoint=False)
    i, j = y.astype(int), x.astype(int)
    fade = lambda t: t * t * (3 - 2 * t)
    ty, tx = fade(y - i)[:, None], fade(x - j)[None]
    at = lambda a, b: grid[np.ix_(a % cells[0], b % cells[1])]
    return (at(i, j) * (1 - tx) + at(i, j + 1) * tx) * (1 - ty) + (at(i + 1, j) * (1 - tx) + at(i + 1, j + 1) * tx) * ty


def bake(size, uvs, triangles, *fields):
    """Spreads vertex values over the pixels their triangles cover. Answers a mask and one picture for each field."""
    mask = np.zeros((size, size), bool)
    outs = [np.zeros((size, size, f.shape[1]), np.float32) for f in fields]
    at = np.stack([uvs[:, 0] * size - 0.5, (1 - uvs[:, 1]) * size - 0.5], 1)
    for tri in triangles:
        a, b, c = at[tri]
        x0, y0 = np.floor(np.minimum(np.minimum(a, b), c)).astype(int)
        x1, y1 = np.ceil(np.maximum(np.maximum(a, b), c)).astype(int)
        x0, y0, x1, y1 = max(x0, 0), max(y0, 0), min(x1, size - 1), min(y1, size - 1)
        area = (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0])
        if abs(area) < 1e-9 or x1 < x0 or y1 < y0:
            continue
        x, y = np.meshgrid(np.arange(x0, x1 + 1), np.arange(y0, y1 + 1))
        v = ((x - a[0]) * (c[1] - a[1]) - (y - a[1]) * (c[0] - a[0])) / area
        w = ((b[0] - a[0]) * (y - a[1]) - (b[1] - a[1]) * (x - a[0])) / area
        u = 1 - v - w
        slack = 0.75 / np.sqrt(abs(area)) + 0.02
        inside = (u >= -slack) & (v >= -slack) & (w >= -slack)
        if not inside.any():
            continue
        y, x = y[inside], x[inside]
        share = np.stack([u[inside], v[inside], w[inside]], 1)
        for out, field in zip(outs, fields):
            out[y, x] = share @ field[tri]
        mask[y, x] = True
    return mask, outs


def spread(picture, mask, rounds=12):
    """Lets the colour run out over the edge of its islands, so no other colour bleeds in when it is seen from far."""
    picture, mask = picture.copy(), mask.copy()
    for _ in range(rounds):
        total = np.zeros_like(picture)
        count = np.zeros(mask.shape)
        for axis, way in ((0, 1), (0, -1), (1, 1), (1, -1)):
            near = np.roll(mask, way, axis)
            total += np.roll(picture, way, axis) * near[..., None]
            count += near
        fresh = ~mask & (count > 0)
        picture[fresh] = (total[fresh] / count[fresh][:, None])
        mask |= fresh
    picture[~mask] = picture[mask].mean(0)
    return picture
