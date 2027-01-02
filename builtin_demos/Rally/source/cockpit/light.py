# /// script
# requires-python = ">=3.11"
# dependencies = ["numpy", "embreex"]
# ///
"""Works out what every vertex of the cabin sees of the light, and writes it into RallyCockpit/LightMarks.luau.

    lune run dump.luau <folder> <builtin_demos/Rally/libraries/RallyCockpit>
    uv run light.py <folder> <builtin_demos/Rally/libraries/RallyCockpit/LightMarks.luau> [body.npy]

Run both after any change of a shape in RallyCockpit. `body.npy` holds the corners of the car body's triangles in rows whose
first three floats are the place; without it only the cabin's own parts stand in the way. Four numbers to a vertex: the
light through the windscreen, the left and the right window, each against what the shader's formula gives for the bare
opening, and how open the place lies within a hand's breadth.
"""

import json
import sys

import numpy as np
from embreex.mesh_construction import TriangleMesh
from embreex.rtcore_scene import EmbreeScene

# The openings as in Shaders.luau.
FOOT, HEAD = np.array([0.690, 0.935, -0.860]), np.array([0.600, 1.315, -0.010])
PILLAR = (-0.631, 0.129)
CREST = np.array([0.911, -0.630])
WIPER = 33  # the material that is outside
STEPS, NEAR = 18, 96
MOST = (1.9, 1.9, 1.9, 1.0)
LETTERS = np.array([c for c in range(35, 128) if c not in (92, 126, 127)][:64], np.uint8)
rng = np.random.default_rng(7)


def side(way):
    return [
        np.array(p)
        for p in (
            (way * 0.74, 0.94, PILLAR[0]),
            (way * 0.74, 0.94, 0.42),
            (way * 0.62, 1.27, 0.32),
            (way * 0.62, 1.27, PILLAR[1]),
        )
    ]


PANES = [[FOOT * [-1, 1, 1], FOOT, HEAD, HEAD * [-1, 1, 1]], side(-1), side(1)]


def bare(p, n, corners):
    """The shader's `Window`."""
    to = [np.array(c) - p for c in corners]
    to = [t / np.linalg.norm(t, axis=1, keepdims=True) for t in to]
    f = 0
    for a, b in zip(to, to[1:] + to[:1]):
        x = np.clip((a * b).sum(1), -0.9999, 0.9999)
        f = f + np.cross(a, b) * (np.arccos(x) / np.sqrt(1 - x * x))[:, None]
    f = f / (2 * np.pi)
    f = np.where((f * sum(to)).sum(1)[:, None] < 0, -f, f)
    size = np.linalg.norm(f, axis=1)
    slope = (f * n).sum(1) / np.maximum(size, 1e-5)
    return size * np.maximum((size * size + slope) / (size + 1), 0)


def hidden(p):
    """The shader's `Hidden`: how far up the windscreen the crest of the dash hides it."""
    way, pane, gap = CREST - p[:, 1:], HEAD[1:] - FOOT[1:], FOOT[1:] - p[:, 1:]
    turn = way[:, 0] * pane[1] - way[:, 1] * pane[0]
    turn = np.where(abs(turn) < 1e-5, 1e-5, turn)
    away = (gap[:, 0] * pane[1] - gap[:, 1] * pane[0]) / turn < 0
    up = np.clip((gap[:, 0] * way[:, 1] - gap[:, 1] * way[:, 0]) / turn, 0, 1)
    return np.where(p[:, 2] < CREST[1], 0, np.where(away, np.where(way[:, 0] < 0, 0, 1), up))


def ramp(a, b, x):
    t = np.clip((x - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)


def outside(way, ahead):
    """How bright it is out there, about 1 on the mean of a pane: sky over the trees, which stand closer at the sides."""
    return 0.30 + (1.25 * ramp(0.02, 0.42, way[:, 1]) if ahead else 1.5 * ramp(0.10, 0.75, way[:, 1]))


def marks(scene, p, n):
    count, out = len(p), np.zeros((len(p), 4))
    start = p + n * 0.003
    reach = lambda o, w: scene.run(o.astype("f4"), w.astype("f4"), query="DISTANCE")
    for pane, (a, b, c, d) in enumerate(PANES):
        light, plain = np.zeros(count), np.zeros(count)
        for row in range(STEPS):
            for column in range(STEPS):
                u, v = ((row + rng.random(count)) / STEPS)[:, None], ((column + rng.random(count)) / STEPS)[:, None]
                low, high = a + (b - a) * u, d + (c - d) * u
                area = np.cross((b - a) + ((c - d) - (b - a)) * v, high - low)
                way = low + (high - low) * v - start
                far = np.linalg.norm(way, axis=1)
                way /= far[:, None]
                falls = (way * n).sum(1)
                share = np.maximum(falls, 0) * abs((way * area).sum(1)) / (np.pi * np.maximum(far, 0.02) ** 2)
                asked = np.nonzero(falls > -0.5)[0]
                seen = (reach(start[asked], way[asked]) > far[asked] - 0.004) * outside(way[asked], pane == 0)
                light[asked] += share[asked] * seen
                plain[asked] += seen
        if pane == 0:
            low = FOOT + (HEAD - FOOT) * hidden(p)[:, None]
            whole = np.where(hidden(p) > 0.98, 0, bare(p, n, [low * [-1, 1, 1], low, HEAD, HEAD * [-1, 1, 1]]))
        else:
            whole = bare(p, n, [a, b, c, d])
        # Where the pane stands edge on or lies behind the crest its plain visible share takes over: a hand turns, and
        # must not carry a wild number out of a corner into the light.
        least = 0.012
        out[:, pane] = (light + least * plain) / STEPS**2 / (whole + least)
    side_ = np.cross(n, np.where(abs(n[:, :1]) > 0.7, [[0, 1, 0]], [[1, 0, 0]]))
    side_ /= np.linalg.norm(side_, axis=1, keepdims=True)
    up = np.cross(n, side_)
    for step in range(NEAR):
        rise = ((step + rng.random(count)) / NEAR)[:, None]
        turn = (2 * np.pi * (step * 0.618034 + rng.random(count) * 0.1))[:, None]
        way = (side_ * np.cos(turn) + up * np.sin(turn)) * np.sqrt(rise) + n * np.sqrt(1 - rise)
        out[:, 3] += np.clip(reach(start, way) / 0.25, 0, 1) / NEAR
    return out


def text(marked):
    steps = np.stack([np.round(np.sqrt(np.clip(marked[:, k] / MOST[k], 0, 1)) * 63) for k in range(4)], 1).astype(int)
    out, at = [], 0
    while at < len(steps):
        out.append(LETTERS[steps[at]].tobytes().decode())
        end = at + 1
        while end < len(steps) and end - at < 64 and (steps[end] == steps[at]).all():
            end += 1
        if end - at > 1:
            out.append("~" + chr(LETTERS[end - at - 1]))
        at = end
    return "".join(out)


def main():
    folder, target = sys.argv[1:3]
    parts, solid = [], []
    for part in json.load(open(f"{folder}/parts.json")):
        rows = np.fromfile(f"{folder}/{part['Name']}.vtx", "f4").reshape(-1, 22)
        faces = np.fromfile(f"{folder}/{part['Name']}.idx", "u4").reshape(-1, 3)
        turn = np.array(part["At"][3:]).reshape(3, 3)
        p = rows[:, :3] @ turn.T + np.array(part["At"][:3])
        n = rows[:, 3:6] @ turn.T
        n /= np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-9)
        parts.append((part["Name"], p.astype("f8"), n.astype("f8")))
        solid.append(p[faces[np.round(rows[faces[:, 0], 17]) != WIPER]])
    if len(sys.argv) > 3:
        solid.append(np.load(sys.argv[3])[:, :3].reshape(-1, 3, 3))
    scene = EmbreeScene()
    TriangleMesh(scene, np.concatenate(solid).astype("f4"))
    lines = []
    for name, p, n in parts:
        lines.append(f'\t{name} = {{ Count = {len(p)}, Text = "{text(marks(scene, p, n))}" }},\n')
        print(name, len(p), flush=True)
    head = "--!strict\n-- Made by builtin_demos/Rally/source/cockpit/light.py. Light.luau tells how to read it.\n\nreturn {\n"
    open(target, "w").write(head + "".join(lines) + "} :: { [string]: { Count: number, Text: string } }\n")


if __name__ == "__main__":
    main()
