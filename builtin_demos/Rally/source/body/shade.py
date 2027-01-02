"""Casts from every vertex of the rally car's body how much of what lies around it the car leaves free, and writes that
into RallyBody/Shades.luau. Runs in Blender without a window; run both after any change of a shape in RallyBody:

    lune run dump.luau <car.txt> <builtin_demos/Rally/libraries>
    builtin_demos/shared/tools/blender.sh shade.py <car.txt> <builtin_demos/Rally/libraries/RallyBody/Shades.luau>
"""
import sys

import numpy as np
from mathutils import Vector
from mathutils.bvhtree import BVHTree

RAYS = 200
REACH = 0.5  # metres at which a wall takes about a third of what it takes close by
LIFT = 0.004  # letters lie closer than this over their panel and must not shade it
WHEELS = [(side * 0.76, 0.315, along) for side in (-1, 1) for along in (-1.27, 1.27)]
LETTERS = [chr(c) for c in range(35, 128) if c not in (92, 126, 127)][:64]


def read(path):
    lines, at, meshes = open(path).read().split("\n"), 0, {}
    while at < len(lines) and lines[at].startswith("mesh "):
        _, name, points, faces = lines[at].split()
        points, faces, at = int(points), int(float(faces)), at + 1
        rows = np.array(" ".join(lines[at : at + points]).split(), float).reshape(points, 6)
        at += points
        meshes[name] = rows, np.array(" ".join(lines[at : at + faces]).split(), int).reshape(-1, 3)
        at += faces
    return meshes


def solid(meshes):
    """All that stands in the way: the body, four wheels, and the ground under the floor, which no light reaches."""
    points, faces = [], []

    def add(places, triangles):
        faces.extend(map(tuple, triangles + len(points)))
        points.extend(map(tuple, places))

    for name, (rows, triangles) in meshes.items():
        if name in ("WheelBlur", "WheelTread"):
            continue
        if not name.startswith("Wheel"):
            add(rows[:, :3], triangles)
            continue
        for place in WHEELS:
            turned = rows[:, :3] * ([-1, 1, -1] if place[0] < 0 else [1, 1, 1])
            add(turned + place, triangles)
    add(np.array([[-0.8, 0, -1.9], [-0.8, 0, 1.9], [0.8, 0, 1.9], [0.8, 0, -1.9]]), np.array([[0, 1, 2], [0, 2, 3]]))
    return BVHTree.FromPolygons(points, faces)


def cast(tree, rows):
    """The free share at every vertex, and which vertices lie inside another part, where the share means nothing."""
    index = np.arange(RAYS) + 0.5
    out, turn = np.sqrt(index / RAYS), index * 2.399963
    fan = np.stack([out * np.cos(turn), out * np.sin(turn), np.sqrt(1 - index / RAYS)], -1)
    free, buried, known = np.ones(len(rows)), np.zeros(len(rows), bool), {}
    for at, row in enumerate(rows):
        key = tuple(np.round(row, 3))
        if key not in known:
            normal = row[3:] / max(np.linalg.norm(row[3:]), 1e-6)
            across = np.cross(normal, (0, 1, 0) if abs(normal[1]) < 0.9 else (1, 0, 0))
            across /= np.linalg.norm(across)
            start, lost, inner = Vector(row[:3] + normal * LIFT), 0.0, 0
            for ray in map(Vector, fan @ np.stack([across, np.cross(normal, across), normal])):
                _, face, _, far = tree.ray_cast(start, ray, 2.5)
                if far is not None:
                    lost += np.exp(-((far / REACH) ** 2))
                    inner += face.dot(ray) > 0 and far < 0.15
            known[key] = 1 - lost / RAYS, inner > 0.4 * RAYS
        free[at], buried[at] = known[key]
    return free, buried


def spread(free, buried, triangles):
    """Gives a buried vertex what its neighbours in the open have, or its panel would darken towards it."""
    free, open_ = free.copy(), ~buried
    pairs = np.concatenate([triangles[:, [a, b]] for a, b in ((0, 1), (1, 2), (2, 0), (1, 0), (2, 1), (0, 2))])
    for _ in range(12):
        good = pairs[open_[pairs[:, 1]] & ~open_[pairs[:, 0]]]
        if not len(good):
            break
        total, count = np.zeros(len(free)), np.zeros(len(free))
        np.add.at(total, good[:, 0], free[good[:, 1]])
        np.add.at(count, good[:, 0], 1)
        free[count > 0] = total[count > 0] / count[count > 0]
        open_ |= count > 0
    return free


source, target = sys.argv[sys.argv.index("--") + 1 :][:2]
meshes = read(source)
tree = solid(meshes)
lines = ["--!strict", "-- Made by builtin_demos/Rally/source/body/shade.py. Body.luau tells how to read it.", "", "return {"]
for name in ("Paint", "Trim", "Bright"):
    rows, triangles = meshes[name]
    free, buried = cast(tree, rows)
    free = spread(free, buried, triangles)
    text = "".join(LETTERS[int(value)] for value in np.rint(np.sqrt(np.clip(free, 0, 1)) * 63))
    extent = np.abs(rows[:, :3]).sum()
    lines.append(f'\t{name} = {{ Count = {len(rows)}, Extent = {extent:.1f}, Text = "{text}" }},')
    print(name, len(rows), "buried", int(buried.sum()), "mean", round(float(free.mean()), 3))
open(target, "w").write("\n".join(lines + ["}", ""]))
