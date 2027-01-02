"""Cuts the fox out of its grey studio and lays the frames of a GIF out as one 8 by 8 sheet with soft edges.

    uv run --with pillow --with numpy --with scipy foxsheet.py out_folder fox_jump.gif fox_backflip.gif

Everything on the fox is warm, its white too; the wall is cool and the floor nearly grey, so warmth alone tells them
apart, and the shadow on the floor goes with the floor. All clips share one crop, so the fox keeps its size and its
feet stay on one line.
"""

import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageSequence
from scipy import ndimage

SIDE, CELL = 8, 128
# How much more red than blue a pixel holds than the grey floor of the same brightness.
WARMER = 3.5


def frames(path):
    """All frames of a GIF as one array of 8 bit colours, and how many are shown in a second."""
    with Image.open(path) as gif:
        parts = [(np.asarray(f.convert("RGB")), f.info["duration"]) for f in ImageSequence.Iterator(gif)]
    return np.stack([p[0] for p in parts]), 1000 * len(parts) / sum(p[1] for p in parts)


def cut(frame):
    """True where the fox is: one body without holes."""
    red, blue = frame[..., 0].astype(np.float32), frame[..., 2].astype(np.float32)
    studio = np.clip((red - 177) / 7, 0, 7) + 1
    fox = ndimage.gaussian_filter(red - blue - studio, 0.7) > WARMER
    fox = ndimage.binary_fill_holes(ndimage.binary_closing(fox, iterations=2))
    parts, count = ndimage.label(ndimage.binary_opening(fox, iterations=1))
    sizes = ndimage.sum(fox, parts, range(1, count + 1))
    return parts == 1 + int(np.argmax(sizes))


def cell(frame, fox, box):
    """One cell: the edge takes its colour from inside the fox, so no grey rim is left."""
    inside = ndimage.binary_erosion(fox, iterations=2)
    nearest = ndimage.distance_transform_edt(~inside, return_distances=False, return_indices=True)
    alpha = ndimage.gaussian_filter(ndimage.binary_erosion(fox).astype(np.float32), 0.7)
    picture = np.dstack([frame[tuple(nearest)] * ~inside[..., None] + frame * inside[..., None], alpha * 255])
    premultiplied = picture.astype(np.float32)
    premultiplied[..., :3] *= alpha[..., None]
    x, y, side = box
    small = np.dstack([
        np.asarray(Image.fromarray(premultiplied[y:y + side, x:x + side, i]).resize((CELL, CELL), Image.Resampling.BOX))
        for i in range(4)
    ])
    colour = small[..., :3] / np.maximum(small[..., 3:] / 255, 1e-3)
    # A clear texel keeps the colour beside it, or a filter would draw a dark line round the fox.
    empty = small[..., 3] < 8
    colour = colour[tuple(ndimage.distance_transform_edt(empty, return_distances=False, return_indices=True))]
    return np.dstack([colour, np.where(empty, 0, small[..., 3])]).round().clip(0, 255).astype(np.uint8)


def main(out, paths):
    clips = {Path(p).stem: frames(p) for p in paths}
    foxes = {}
    for name, (clip, _) in clips.items():
        foxes[name] = np.stack([cut(f) for f in clip])
    rows, columns = np.nonzero(np.any([f.any(0) for f in foxes.values()], axis=0))
    side = max(np.ptp(rows), np.ptp(columns)) + 13
    box = tuple(int(v) for v in ((columns.min() + columns.max() - side) // 2, (rows.min() + rows.max() - side) // 2, side))
    print("crop", box)
    for name, (clip, fps) in clips.items():
        sheet = np.zeros((SIDE * CELL, SIDE * CELL, 4), np.uint8)
        for i, frame in enumerate(clip):
            y, x = CELL * (i // SIDE), CELL * (i % SIDE)
            sheet[y:y + CELL, x:x + CELL] = cell(frame, foxes[name][i], box)
        Image.fromarray(sheet).save(Path(out) / f"{name}.png", optimize=True)
        (Path(out) / f"{name}.flipbook").write_text(f"side = {SIDE}\nframes = {len(clip)}\nfps = {round(fps)}\n")
        areas = foxes[name].sum((1, 2))
        print(name, len(clip), "frames", round(fps, 2), "fps, fox pixels", areas.min(), "to", areas.max())


main(sys.argv[1], sys.argv[2:])
