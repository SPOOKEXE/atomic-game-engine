"""Makes the rock of the waterfall in WildForest: a curved wall of beds, stone on stone, and what has broken off it.

    uv run --with numpy builtin_demos/WildForest/source/fall/make.py

Y is up and zero is the water of the pool. The middle of the pool is the origin, the wall stands round its far side, and
whoever looks at it stands at +Z. An angle on the wall counts from -Z to +X, in degrees. One unit is a metre.
`libraries/ForestFall` lays the ground and the water to the same numbers.
`stones.py` checks that the stones it lays there lie on this rock.
"""
import json
import math
import struct
import sys
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path

import numpy as np

DEMO = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(DEMO.parent / "SurvivalIsles/source/kit"))
import kitlib
from kitlib import octaves, piece
from rocks import stone

kitlib.PIECES.clear()
kitlib.MESHES = DEMO / "assets/mesh"
MANIFEST = DEMO / "libraries/ForestFall/Rocks.luau"

# The falls: the angle, half the width of the notch in metres, how much lower than the shelf it leaves, and the height of
# each ledge on which it breaks, with the metres that ledge stands out.
FALLS = [
    {"at": -61, "half": 0.8, "low": 1.5, "ledges": []},
    {"at": -37, "half": 1.3, "low": 1.2, "ledges": [(3.45, 2.2)]},
    {"at": -14.5, "half": 0.4, "low": 0.5, "ledges": []},
    {"at": 4, "half": 2.9, "low": 0.0, "ledges": []},
    {"at": 21, "half": 0.45, "low": 0.8, "ledges": []},
    {"at": 49, "half": 1.4, "low": 1.3, "ledges": [(5.0, 2.5), (2.4, 4.7)]},
]
TOP = 8.0
ENDS = 98
# The rock behind the shelf, over which the brook comes that feeds it all: a smaller wall round a middle of its own, as
# high as the other one. `shift` takes its beds from another place of the same noise.
UPPER = {"falls": [{"at": 0, "half": 1.5, "low": 0.0, "ledges": [(5.6, 1.5), (2.6, 2.6)]}], "radius": 9.0, "ends": 52, "shift": 300.0}
# Metres between two corners of the wall's net.
NET = 0.115
# How often the net is worn smooth.
WORN = 2


def radius(angle, upper=False):
    """Metres from the middle of the pool to the wall: no circle, but bays between ribs."""
    a = np.radians(angle)
    if upper:
        return UPPER["radius"] + 0.5 * np.sin(4.1 * a + 1.0) - 0.5 * np.sin(1.0)
    bays = 1 - smooth(60, 90, np.abs(angle))
    return 13.0 + (0.9 + 0.6 * bays) * np.sin(2.3 * a + 0.8) + (0.6 + 0.3 * bays) * np.sin(5.1 * a + 2.0)


def top(angle, upper=False):
    """How high the wall is. Its arms go down to the banks."""
    if upper:
        return TOP + 0.5 * smooth(8, 24, np.abs(angle)) - 5.5 * smooth(24, UPPER["ends"], np.abs(angle)) ** 1.4
    far = np.maximum(0.0, np.abs(np.asarray(angle) + 2) - 58) / 40
    return TOP - 6.2 * np.minimum(far, 1) ** 1.3


def smooth(low, high, x):
    t = np.clip((x - low) / (high - low), 0, 1)
    return t * t * (3 - 2 * t)


def hashed(i, j, salt):
    """Three numbers from 0 to 1 for a cell."""
    h = (i * 374761393 + j * 668265263 + salt * 1274126177) & 0xFFFFFFFF
    out = []
    for _ in range(3):
        h = ((h ^ (h >> 13)) * 1274126177) & 0xFFFFFFFF
        h = h ^ (h >> 16)
        out.append((h & 0xFFFF) / 65535.0)
    return out


def blocks(u, v, wide, high, salt):
    """Rock broken into blocks: how far the face of the block at a place stands out, -1 to 1 and with a lean of its own,
    and how near the joint to the next block is, 0 on it."""
    v = v / high
    row = np.floor(v)
    best, next_, out = np.full(u.shape, 9.0), np.full(u.shape, 9.0), np.zeros(u.shape)
    for dj in (-1, 0, 1):
        j = (row + dj).astype(np.int64)
        shift = hashed(j, 7 * j, salt + 5)[0]
        i0 = np.floor(u / wide + shift)
        for di in (-1, 0, 1):
            i = (i0 + di).astype(np.int64)
            a, b, c = hashed(i, j, salt)
            d, e, _ = hashed(j, i, salt + 9)
            x, y = u / wide + shift - i - 0.15 - 0.7 * a, v - j - 0.2 - 0.6 * b
            # Blocks lie, so what is above counts more than what is beside.
            far = np.maximum(np.abs(x + 0.18 * y * (d - 0.5)), 1.0 * np.abs(y + 0.12 * x * (e - 0.5))) + 0.18 * np.hypot(x, y)
            face = 2 * c - 1 + 1.5 * (d - 0.5) * x + 1.3 * (e - 0.5) * y
            closer = far < best
            next_ = np.where(closer, best, np.minimum(next_, far))
            out = np.where(closer, face, out)
            best = np.minimum(best, far)
    return out, next_ - best


def proud(angle, y):
    """How far the wall stands out over its ground line at a place, in metres."""
    u = np.radians(angle) * 13.5
    place = np.stack([u * 0.33, y * 0.33, np.full(u.shape, 2.0)], -1)
    bend = octaves(place, 31, 3)
    bend2 = octaves(place + 40, 57, 3)
    # The beds dip a little to one side and swell and thin.
    ru, rv = u + 0.55 * bend2, y + 0.1 * u * 0.6 + 0.38 * bend
    big, seam = blocks(ru, rv, 3.7, 2.3, 3)
    mid, crack = blocks(ru + 4, rv + 0.7, 1.7, 0.95, 77)
    small, chink = blocks(ru + 9, rv + 0.2, 0.75, 0.36, 191)
    out = 0.62 * big + 0.26 * mid + 0.085 * small
    # Open joints, and thin soft beds that frost has eaten out.
    out -= 0.42 * (1 - smooth(0.0, 0.10, seam)) + 0.16 * (1 - smooth(0.0, 0.12, crack)) + 0.03 * (1 - smooth(0.0, 0.14, chink))
    bed = np.abs((rv * 0.41 + 0.1) % 1.0 - 0.5)
    out -= 0.34 * (1 - smooth(0.03, 0.085, bed)) * smooth(-0.35, 0.25, octaves(place * 1.7 + 90, 12, 2))
    out += 0.05 * octaves(np.stack([u * 2.3, y * 2.3, out], -1), 4, 4, 0.55)
    # The foot stands further out than the head.
    out += 1.0 * np.clip(1 - y / TOP, 0, 2) ** 1.4 - 0.25
    return out


def ledges(angle, y, out, upper=False):
    """The same where water comes down: it stands back under a lip, or steps out in ledges the water breaks on."""
    for fall in UPPER["falls"] if upper else FALLS:
        across = np.abs(angle - fall["at"]) * math.pi / 180 * radius(angle, upper) / fall["half"]
        rag = 0.35 * octaves(np.stack([angle * 0.21, y * 0.5, np.zeros(y.shape)], -1), 8, 2)
        lip = smooth(TOP - fall["low"] - 1.7, TOP - fall["low"] - 1.0, y + 0.4 * rag)
        # The beds go on behind the water, and what it has worn away ends as raggedly for a thread as for a wide fall:
        # as many metres to its side, or each thread would stand in a slot of its own.
        worn = 1 - smooth(0.5, 1.5, (across - 0.85) * fall["half"] + 1.6 * rag)
        out = out + worn * (1 - lip) * (-0.45 - 0.3 * out)
        out = out + (1 - smooth(0.85, 1.55, across + 0.4 * rag)) * lip * (0.5 + 0.12 * out - out)
        for height, far in fall["ledges"]:
            # A ledge is what is left of a bed: broken at its front, thinner to its sides and with the relief of the wall.
            wide = np.clip(1.75 - across - 0.9 * rag, 0, 1) ** 0.6
            step = 1 - smooth(height - 0.1, height + 0.06, y + 0.12 * rag)
            face = far * wide + 0.95 * proud(angle * 1.37 + 60, y * 1.2 + height) - 0.35
            out = np.maximum(out, np.where(step > 0.01, out + (face - out) * step, -9))
    return out


def crown(angle, upper=False):
    """The height of the edge, with the notches the water leaves by."""
    rag = octaves(np.stack([angle * 0.11, np.zeros(angle.shape), np.ones(angle.shape)], -1), 21, 3)
    edge = top(angle, upper) + 0.55 * rag + 0.1
    for fall in UPPER["falls"] if upper else FALLS:
        across = np.abs(angle - fall["at"]) * math.pi / 180 * radius(angle, upper) / fall["half"]
        # A deep notch has sides that lean back, or thin walls would stand up beside its water.
        side = 0.95 + 1.1 * fall["low"] / fall["half"] if fall["low"] > 1 else 1.25
        edge = edge + (TOP - 0.62 - fall["low"] + 0.07 * rag - edge) * (1 - smooth(0.9, side, across + 0.15 * rag))
    return edge


def wetness(x, y, z, upper=False):
    """How wet the rock is there, 0 to 1: all of it behind a fall and at the water line, some of it for metres around."""
    angle, wet = math.degrees(math.atan2(x, -z)), max(0.0, min(1.0, 1.15 - y / 0.9))
    for fall in UPPER["falls"] if upper else FALLS:
        off = abs(angle - fall["at"]) * math.pi / 180 * math.hypot(x, z) - fall["half"]
        reach = 1.2 + 0.22 * max(TOP - y, 0)
        wet = max(wet, min(1.0, 1.1 - off / reach) if y < TOP - 0.3 or off < 0.2 else 0)
    return wet


def wall(b, low, high, upper=False):
    """The part of the wall between two angles, as a net over the rock that goes on over the edge and back into the ground."""
    # Nobody stands as near to the upper rock.
    net = 1.5 * NET if upper else NET
    count = max(2, round(math.radians(high - low) * (radius(0, True) if upper else 13.5) / net))
    # Some columns more on each side, so that a corner at a joint is worn by the same neighbours in both pieces.
    pad = 4
    angles = low + (high - low) / count * np.arange(-pad, count + pad + 1)
    shift = UPPER["shift"] if upper else 0.0
    rows, back = round((TOP + 1.5) / net), 14
    edge = crown(angles, upper)
    points = []
    for k in range(rows + back + 1):
        t = min(k / rows, 1.0)
        y = -1.5 + (edge + 1.5) * t
        out = ledges(angles, y, proud(angles + shift, y), upper)
        # Its two ends turn into the ground, for behind the net there is nothing.
        last = UPPER["ends"] if upper else ENDS
        out = out - 2.4 * smooth(last - 9, last, np.abs(angles)) ** 1.5
        # The edge itself is broken off.
        out = out - 0.22 * smooth(0.965, 1.0, np.full(y.shape, t))
        if k > rows:
            behind = (k - rows) * 0.24
            out = out - behind
            bumps = octaves(np.stack([(angles + shift) * 0.35, np.full(y.shape, behind * 1.4), np.zeros(y.shape)], -1), 66, 3)
            y = y + 0.12 * bumps * smooth(0, 0.5, behind) - 0.03 * behind
        r = radius(angles, upper) - out
        a = np.radians(angles)
        points.append(np.stack([np.sin(a) * r, y, -np.cos(a) * r], -1))
    points = np.array(points)
    # Weather takes the edges off: without it one block meets the next in a fold as thin as paper.
    for _ in range(WORN):
        mean = (points[:-2, 1:-1] + points[2:, 1:-1] + points[1:-1, :-2] + points[1:-1, 2:]) / 4
        points[1:-1, 1:-1] += 0.5 * (mean - points[1:-1, 1:-1])
    points = points[:, pad:-pad]
    ids = [[b.point(p) for p in row] for row in points]
    for k in range(rows + back):
        for n in range(count):
            q = (points[k, n], points[k, n + 1], points[k + 1, n + 1], points[k + 1, n])
            i = (ids[k][n], ids[k][n + 1], ids[k + 1][n + 1], ids[k + 1][n])
            # Cut along the shorter way across, so that edges of the rock stay whole.
            cut = ((0, 1, 2), (0, 2, 3)) if np.linalg.norm(q[0] - q[2]) < np.linalg.norm(q[1] - q[3]) else ((0, 1, 3), (1, 2, 3))
            for tri in cut:
                c = [q[m] for m in tri]
                normal = np.cross(c[1] - c[0], c[2] - c[0])
                axis = int(np.argmax(np.abs(normal)))
                b.faces.append([i[m] for m in tri])
                b.uvs.append([((-w[2], w[1]), (w[0], -w[2]), (w[0], w[1]))[axis] for w in c])
                wet = round(15 * wetness(*(sum(c) / 3), upper))
                b.uvs[-1] = [(u / 3 + 8 + 16 * wet, v / 3 + 8) for u, v in b.uvs[-1]]
                b.looks.append("Rock")
                b.sharp.append(math.cos(math.radians(55)))


def step_bed(b, wide, deep, thick):
    """A worn slab that a stream runs over."""
    sides = [(math.radians(40 * k + 13), 0.05, 0.86 + 0.14 * b.r.random()) for k in range(9)]
    stone(b, (wide, thick, deep), 0, 0.3, rough=0.03, flat=0.9, edge=0.1, sides=sides)


def block(b, size, cuts, cell):
    stone(b, size, cuts, cell, rough=0.03, edge=0.06)


PARTS = 7
for k in range(PARTS):
    wide = 2 * ENDS / PARTS
    piece(f"fall/wall_{k + 1}", low=-ENDS + k * wide, high=-ENDS + (k + 1) * wide)(wall)
piece("fall/wall_upper", low=-UPPER["ends"], high=UPPER["ends"], upper=True)(wall)
piece("fall/slab_1", wide=3.6, deep=2.6, thick=0.8)(step_bed)
piece("fall/slab_2", wide=2.6, deep=2.0, thick=0.6)(step_bed)
piece("fall/slab_3", wide=4.6, deep=2.2, thick=1.0)(step_bed)
piece("fall/block_1", size=(1.5, 1.0, 1.2), cuts=13, cell=0.17)(block)
piece("fall/block_2", size=(2.3, 1.5, 1.7), cuts=15, cell=0.22)(block)
piece("fall/block_3", size=(3.2, 2.1, 2.5), cuts=17, cell=0.28)(block)
piece("fall/block_4", size=(1.0, 0.6, 0.8), cuts=12, cell=0.12)(block)


def make(name):
    function, seed, more = kitlib.PIECES[name]
    build = kitlib.Build(seed)
    function(build, **more)
    return name, build.write(name)


def manifest():
    """The middle and the size of each mesh, which a part needs, read from the files."""
    lines = ["--!strict", "-- Made by source/fall/make.py. Do not edit.", "", "return {"]
    for path in sorted((kitlib.MESHES / "fall").glob("*.glb")):
        data = path.read_bytes()
        place = json.loads(data[20 : 20 + struct.unpack_from("<I", data, 12)[0]])["accessors"][0]
        middle = ", ".join(f"{(a + b) / 2:.5g}" for a, b in zip(place["min"], place["max"]))
        size = ", ".join(f"{b - a:.5g}" for a, b in zip(place["min"], place["max"]))
        lines.append(f'\t{path.stem.split("__")[0]} = {{ Mesh = "{path.stem}", Middle = Vector3.new({middle}), Size = Vector3.new({size}) }},')
    MANIFEST.parent.mkdir(parents=True, exist_ok=True)
    MANIFEST.write_text("\n".join([*lines, "}", ""]))


if __name__ == "__main__":
    with ProcessPoolExecutor(6) as pool:
        for name, count in pool.map(make, kitlib.PIECES):
            print(f"{name}: {count} triangles")
    manifest()
