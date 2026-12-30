# People from the data of MakeHuman and MPFB (base mesh, targets, clothes, skins and rig, all CC0): shapes a body, fits
# clothes on it, and writes skinned glb files. Only numpy, no Blender and none of MPFB's code.
#
# KIT is a folder with `addon` (MPFB 2.0.18 unpacked) and `data` (asset packs unpacked side by side).
import gzip
import json
import os
import struct
from pathlib import Path

import numpy as np

KIT = Path(os.environ.get("CONCERT_KIT", "~/.cache/concert-demo/mpfb")).expanduser()
ADDON, DATA = KIT / "addon/data", KIT / "data"
SCALE = 0.1  # the data is in decimetres


def _groups_of(table):
    return {name: np.concatenate([np.arange(a, b + 1) for a, b in spans]) for name, spans in table.items()}


GROUPS = _groups_of(json.loads((ADDON / "mesh_metadata/basemesh_vertex_groups.json").read_text()))
RIG = json.loads((ADDON / "rigs/standard/rig.game_engine.json").read_text())
_WEIGHTS = json.loads((ADDON / "rigs/standard/weights.game_engine.json").read_text())["weights"]


def _order():
    names, left = [], list(RIG)
    while left:
        for name in left:
            if RIG[name]["parent"] in ("", *names):
                names.append(name)
                left.remove(name)
                break
    return names


JOINTS = _order()
PARENT = [JOINTS.index(RIG[name]["parent"]) if RIG[name]["parent"] else -1 for name in JOINTS]


def read_obj(path):
    """Points, texture points, and faces as (point, texture point) by corner, cut into triangles, with the group of each."""
    points, marks, faces, groups, group = [], [], [], [], ""
    for line in open(path, encoding="utf-8", errors="replace"):
        word = line.split()
        if not word:
            continue
        if word[0] == "v":
            points.append([float(x) for x in word[1:4]])
        elif word[0] == "vt":
            marks.append([float(x) for x in word[1:3]])
        elif word[0] == "g":
            group = word[1] if len(word) > 1 else ""
        elif word[0] == "f":
            corners = []
            for corner in word[1:]:
                part = corner.split("/")
                corners.append((int(part[0]) - 1, int(part[1]) - 1 if len(part) > 1 and part[1] else 0))
            for k in range(1, len(corners) - 1):
                faces.append((corners[0], corners[k], corners[k + 1]))
                groups.append(group)
    return np.array(points), np.array(marks or [[0, 0]]), np.array(faces), np.array(groups)


BASE, BASE_UV, BASE_FACES, BASE_GROUPS = read_obj(ADDON / "3dobjs/base.obj")


def target(path):
    """The moves of one target as a full table."""
    path = Path(path)
    text = gzip.open(path, "rt") if path.suffix == ".gz" else open(path)
    out = np.zeros_like(BASE)
    for line in text:
        word = line.split()
        if len(word) == 4 and word[0].isdigit():
            out[int(word[0])] = [float(x) for x in word[1:]]
    return out


def _between(value, names):
    """Shares of three steps named for nought, a half and one."""
    if value < 0.5:
        return {names[0]: 1 - value * 2, names[1]: value * 2}
    return {names[1]: 2 - value * 2, names[2]: value * 2 - 1}


def body(*, male=1.0, old=0.0, muscle=0.5, weight=0.5, height=0.5, ideal=0.5, race="caucasian", extra=()):
    """The whole base mesh, helpers and joint cubes too, in metres with the soles on the ground, facing +Z."""
    macro = ADDON / "targets/macrodetails"
    out = BASE.copy()
    for gender, g in (("male", male), ("female", 1 - male)):
        for age, a in (("young", 1 - old), ("old", old)):
            if g * a == 0:
                continue
            out += g * a * target(macro / f"{race}-{gender}-{age}.target.gz")
            for m, ms in _between(muscle, ("minmuscle", "averagemuscle", "maxmuscle")).items():
                for w, ws in _between(weight, ("minweight", "averageweight", "maxweight")).items():
                    share = g * a * ms * ws
                    if share == 0:
                        continue
                    out += share * target(macro / f"universal-{gender}-{age}-{m}-{w}.target.gz")
                    for folder, value, low, high in (("height", height, "minheight", "maxheight"),
                                                     ("proportions", ideal, "uncommonproportions", "idealproportions")):
                        name = low if value < 0.5 else high
                        path = macro / folder / f"{gender}-{age}-{m}-{w}-{name}.target.gz"
                        if value != 0.5 and path.exists():
                            out += share * abs(value * 2 - 1) * target(path)
    for path, share in extra:
        out += share * target(ADDON / "targets" / path)
    out[:, 1] -= out[GROUPS["joint-ground"], 1].mean()
    return out * SCALE


def weights():
    """Point by joint, for the base mesh and its helpers."""
    table = np.zeros((len(BASE), len(JOINTS)))
    for name, items in _WEIGHTS.items():
        for point, share in items:
            table[int(point), JOINTS.index(name)] = share
    total = table.sum(1, keepdims=True)
    # What no joint holds goes with the pelvis, such as the cubes that mark the joints.
    table[total[:, 0] < 1e-6, JOINTS.index("pelvis")] = 1
    return table / table.sum(1, keepdims=True)


WEIGHTS = weights()


def joints(points):
    """Where every joint is on this body."""
    out = []
    for name in JOINTS:
        head = RIG[name]["head"]
        out.append(points[GROUPS[head["cube_name"]]].mean(0))
    return np.array(out)


def tip(points, name):
    """The far end of a joint's bone."""
    tail = RIG[name]["tail"]
    return points[GROUPS[tail["cube_name"]]].mean(0)


class Piece:
    """One surface: places, uvs and weights by corner point, and the base points it hangs on for later moves."""

    def __init__(self, places, uvs, triangles, table, morphs=None):
        self.places, self.uvs, self.triangles, self.table = places, uvs, triangles, table
        self.morphs = morphs or {}
        self.normals = smooth(places, triangles)

    def keep(self, faces):
        """Only these triangles, and only their points."""
        triangles = self.triangles[faces]
        used, back = np.unique(triangles, return_inverse=True)
        morphs = {name: move[used] for name, move in self.morphs.items()}
        piece = Piece(self.places[used], self.uvs[used], back.reshape(-1, 3), self.table[used], morphs)
        piece.normals = self.normals[used]
        return piece

    def grown(self, by):
        """The surface moved out along its normals."""
        piece = Piece(self.places + self.normals * by, self.uvs, self.triangles, self.table, self.morphs)
        piece.normals = self.normals
        return piece

    def both_ways(self):
        return join([self, self.turned()])

    def turned(self):
        piece = Piece(self.places, self.uvs, self.triangles[:, ::-1], self.table, self.morphs)
        piece.normals = -self.normals
        return piece


def join(pieces):
    base, triangles = 0, []
    for piece in pieces:
        triangles.append(piece.triangles + base)
        base += len(piece.places)
    names = {name for piece in pieces for name in piece.morphs}
    morphs = {name: np.concatenate([p.morphs.get(name, np.zeros_like(p.places)) for p in pieces]) for name in sorted(names)}
    out = Piece(np.concatenate([p.places for p in pieces]), np.concatenate([p.uvs for p in pieces]),
                np.concatenate(triangles), np.concatenate([p.table for p in pieces]), morphs)
    out.normals = np.concatenate([p.normals for p in pieces])
    return out


def smooth(places, triangles):
    """Normals that see through the seams of the texture."""
    _, same = np.unique(np.round(places, 5), axis=0, return_inverse=True)
    same = same.reshape(-1)
    a, b, c = (places[triangles[:, k]] for k in range(3))
    face = np.cross(b - a, c - a)
    total = np.zeros((same.max() + 1, 3))
    for k in range(3):
        np.add.at(total, same[triangles[:, k]], face)
    out = total[same]
    return out / np.maximum(np.linalg.norm(out, axis=1, keepdims=True), 1e-12)


def _split(faces):
    """Corner pairs to one list of points: for each its place and its texture point, and the triangles."""
    pairs, back = np.unique(faces.reshape(-1, 2), axis=0, return_inverse=True)
    return pairs[:, 0], pairs[:, 1], back.reshape(-1, 3)


def skin(points, without=(), groups=("body",), morphs=None):
    """The body itself, less the points that clothes hide."""
    hidden = np.zeros(len(BASE), bool)
    hidden[list(without)] = True
    faces = BASE_FACES[np.isin(BASE_GROUPS, groups)]
    faces = faces[~hidden[faces[:, :, 0]].any(1)]
    at, mark, triangles = _split(faces)
    moves = {name: move[at] for name, move in (morphs or {}).items()}
    return Piece(points[at], BASE_UV[mark], triangles, WEIGHTS[at], moves)


def _find(name, ending):
    found = [p for p in DATA.glob(f"*/*/{name}/*") if p.suffix == ending]
    if not found:
        raise FileNotFoundError(f"{name}{ending}")
    return found[0]


class Garment:
    """Clothes, hair, eyes or teeth of the packs. `fit` puts them on a body."""

    _kept = {}

    def __new__(cls, name):
        if name not in cls._kept:
            cls._kept[name] = super().__new__(cls)
            cls._kept[name]._read(name)
        return cls._kept[name]

    def _read(self, name):
        # A body with fewer points has the same rows under another ending.
        path = _find(name, ".proxy" if any(DATA.glob(f"*/proxymeshes/{name}/*.proxy")) else ".mhclo")
        self.folder, self.name = path.parent, name
        rows, scales, hides, part, obj = [], {}, [], "", None
        for line in open(path, encoding="utf-8", errors="replace"):
            word = line.split()
            if not word or word[0].startswith("#"):
                continue
            if word[0] in ("obj_file", "obj_file_low") and obj is None:
                obj = line.split(None, 1)[1].strip()
            elif word[0] in ("x_scale", "y_scale", "z_scale"):
                scales["xyz".index(word[0][0])] = (int(word[1]), int(word[2]), float(word[3]))
            elif word[0] == "verts":
                part = "verts"
            elif word[0] == "delete_verts":
                part = "hides"
            elif part != "hides" and word[0].lstrip("-").isdigit():
                if len(word) == 1:
                    rows.append([int(word[0])] * 3 + [1, 0, 0, 0, 0, 0])
                elif len(word) >= 9:
                    rows.append([int(x) for x in word[:3]] + [float(x) for x in word[3:9]])
                elif len(word) >= 6:
                    rows.append([int(x) for x in word[:3]] + [float(x) for x in word[3:6]] + [0, 0, 0])
            elif part == "hides" and word[0][0].isdigit():
                numbers, k = line.replace("-", " - ").split(), 0
                while k < len(numbers):
                    if k + 2 < len(numbers) and numbers[k + 1] == "-":
                        hides.extend(range(int(numbers[k]), int(numbers[k + 2]) + 1))
                        k += 3
                    else:
                        if numbers[k].isdigit():
                            hides.append(int(numbers[k]))
                        k += 1
        file = next(p for p in self.folder.iterdir() if p.name.lower() == obj.lower())
        self.points, self.marks, self.faces, _ = read_obj(file)
        table = np.array(rows)
        assert len(table) == len(self.points), f"{name}: {len(table)} rows for {len(self.points)} points"
        self.on, self.share, self.off = table[:, :3].astype(int), table[:, 3:6], table[:, 6:9]
        self.scales, self.hides = scales, hides
        self.at, self.mark, self.triangles = _split(self.faces)
        held = (WEIGHTS[self.on] * np.clip(self.share, 0, None)[:, :, None]).sum(1)
        self.table = held / np.maximum(held.sum(1, keepdims=True), 1e-9)

    def place(self, points):
        scale = np.ones(3) * SCALE
        for axis, (a, b, size) in self.scales.items():
            scale[axis] = abs(points[a, axis] - points[b, axis]) / size
        return (points[self.on] * self.share[:, :, None]).sum(1) + self.off * scale

    def fit(self, points, morphs=None):
        placed = self.place(points)
        moves = {}
        for name, move in (morphs or {}).items():
            moves[name] = (self.place(points + move) - placed)[self.at]
        return Piece(placed[self.at], self.marks[self.mark], self.triangles, self.table[self.at], moves)

    def picture(self, kind="diffuse"):
        """The file of a map of its material, or nothing."""
        key = {"diffuse": "diffuseTexture", "normal": "normalmapTexture"}[kind]
        for file in self.folder.glob("*.mhmat"):
            for line in open(file, encoding="utf-8", errors="replace"):
                word = line.split(None, 1)
                if len(word) == 2 and word[0] == key:
                    path = file.parent / word[1].strip()
                    if path.exists():
                        return path
        return None


# Every skinned mesh spans this box, so that no pose leaves the box the engine culls by.
LOW, HIGH = np.array([-1.35, -0.3, -1.35]), np.array([1.35, 2.7, 1.35])


def write(path, piece, places_of_joints, name, boxed=True):
    """One skinned surface as glb. Joints stand unturned where they are on the body, in the space of the model."""
    order = np.argsort(-piece.table, axis=1, kind="stable")[:, :4]
    share = np.take_along_axis(piece.table, order, 1)
    share[share < 0.01] = 0
    share /= share.sum(1, keepdims=True)
    used = np.unique(order[share > 0])
    slot = np.zeros(len(JOINTS), np.int64)
    slot[used] = np.arange(len(used))
    places, normals, uvs = piece.places, piece.normals, piece.uvs
    which = np.where(share > 0, slot[order], 0)
    triangles = piece.triangles
    moves = piece.morphs
    if boxed:
        # A grain of dust in each corner of the box, first in the file.
        assert (places > LOW).all() and (places < HIGH).all(), f"{name} leaves its box"
        grain = 2e-4
        corners = np.array([[x, y, z] for x in (0, 1) for y in (0, 1) for z in (0, 1)])
        dust = np.concatenate([np.stack([c, c + (1 - 2 * c) * [grain, 0, 0], c + (1 - 2 * c) * [0, grain, 0]]) for c in corners])
        dust = np.where(dust > 0.5, HIGH - (1 - dust), LOW + dust)
        base = len(dust)
        places = np.concatenate([dust, places])
        normals = np.concatenate([np.tile([0, 1, 0], (base, 1)), normals])
        uvs = np.concatenate([np.tile([[0, 0], [0.001, 0], [0, 0.001]], (8, 1)), uvs])
        which = np.concatenate([np.zeros((base, 4), np.int64), which])
        share = np.concatenate([np.tile([1, 0, 0, 0], (base, 1)), share])
        triangles = np.concatenate([np.arange(base).reshape(-1, 3), triangles + base])
        moves = {key: np.concatenate([np.zeros((base, 3)), move]) for key, move in moves.items()}
    uvs = np.stack([uvs[:, 0], 1 - uvs[:, 1]], 1)

    blob, views, accessors = bytearray(), [], []

    def put(data, kind, component, aim=None, box=False):
        raw = data.tobytes()
        view = {"buffer": 0, "byteOffset": len(blob), "byteLength": len(raw)}
        if aim:
            view["target"] = aim
        views.append(view)
        blob.extend(raw + b"\0" * (-len(raw) % 4))
        entry = {"bufferView": len(views) - 1, "componentType": component, "count": len(data), "type": kind}
        if box:
            entry["min"], entry["max"] = data.min(0).tolist(), data.max(0).tolist()
        accessors.append(entry)
        return len(accessors) - 1

    near = lambda data, step: (np.round(np.asarray(data) / step) * step + 0.0).astype("<f4")
    primitive = {
        "attributes": {
            "POSITION": put(near(places, 1 / 16384), "VEC3", 5126, 34962, True),
            "NORMAL": put(near(normals, 1 / 512), "VEC3", 5126, 34962),
            "TEXCOORD_0": put(near(uvs, 1 / 8192), "VEC2", 5126, 34962),
            "JOINTS_0": put(which.astype("<u2"), "VEC4", 5123, 34962),
            "WEIGHTS_0": put(near(share, 1 / 4096), "VEC4", 5126, 34962),
        },
        "indices": put(triangles.astype("<u4").reshape(-1), "SCALAR", 5125, 34963),
    }
    mesh = {"name": name, "primitives": [primitive]}
    if moves:
        primitive["targets"] = [{"POSITION": put(near(move, 1 / 16384), "VEC3", 5126, 34962, True)} for move in moves.values()]
        mesh["extras"] = {"targetNames": list(moves)}
    binds = []
    nodes = [{"name": name, "mesh": 0, "skin": 0}]
    for joint in used:
        at = places_of_joints[joint]
        bind = np.eye(4)
        bind[:3, 3] = -at
        binds.append(bind.T)
        nodes.append({"name": JOINTS[joint], "translation": [float(x) for x in at]})
    inverse = put(np.array(binds).astype("<f4"), "MAT4", 5126)
    scene = {
        "asset": {"version": "2.0", "generator": "builtin_demos/Concert/source/people"}, "scene": 0,
        "scenes": [{"nodes": list(range(len(nodes)))}], "nodes": nodes, "meshes": [mesh],
        "skins": [{"joints": list(range(1, len(nodes))), "inverseBindMatrices": inverse}],
        "buffers": [{"byteLength": len(blob)}], "bufferViews": views, "accessors": accessors,
    }
    text = json.dumps(scene, separators=(",", ":")).encode()
    text += b" " * (-len(text) % 4)
    with open(path, "wb") as out:
        out.write(struct.pack("<4sII", b"glTF", 2, 28 + len(text) + len(blob)))
        out.write(struct.pack("<I4s", len(text), b"JSON") + text + struct.pack("<I4s", len(blob), b"BIN\0") + bytes(blob))
    print(f"{name}: {len(piece.triangles)} triangles, {len(piece.places)} points, {len(used)} joints, {os.path.getsize(path) // 1024} KB")
    return [JOINTS[k] for k in used]
