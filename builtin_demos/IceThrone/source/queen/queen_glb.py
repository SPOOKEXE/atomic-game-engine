"""Writes one skinned mesh to one glb: places, normals, UVs, four weights a vertex and the joints it uses, engine axes."""
import json
import os
import struct

import numpy as np

import queen_rig as rig

DEMO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
MESHES = os.path.join(DEMO, "assets/mesh/queen")
IMAGES = os.path.join(DEMO, "assets/image/queen")

# Every queen mesh spans this box, so one frame places them all and no pose leaves the box the engine culls by.
LOW, HIGH = np.array([-1.6, -0.3, -3.4]), np.array([1.6, 2.7, 2.6])

SHEETS = ("Veil",)  # single sheets of cloth, seen from both sides


class Mesh:
    """Blender-axes arrays of a finished mesh. `joints` and `weights` are vertex by 4."""

    def __init__(self, places, normals, uvs, triangles, joints, weights):
        self.places, self.normals, self.uvs = np.asarray(places, float), np.asarray(normals, float), np.asarray(uvs, float)
        self.triangles, self.joints = np.asarray(triangles, np.int64).reshape(-1, 3), np.asarray(joints, np.int64)
        weights = np.asarray(weights, float)
        self.weights = weights / weights.sum(1, keepdims=True)
        # Each triangle winds the way its normals look.
        a, b, c = (self.places[self.triangles[:, k]] for k in range(3))
        wrong = (np.cross(b - a, c - a) * self.normals[self.triangles].sum(1)).sum(1) < 0
        self.triangles[wrong] = self.triangles[wrong][:, ::-1]

    @staticmethod
    def join(parts):
        base, triangles = 0, []
        for part in parts:
            triangles.append(part.triangles + base)
            base += len(part.places)
        pick = lambda key: np.concatenate([getattr(part, key) for part in parts])
        return Mesh(pick("places"), pick("normals"), pick("uvs"), np.concatenate(triangles), pick("joints"), pick("weights"))

    def both_ways(self):
        """The same sheet seen from either side: the engine leaves out faces that look away, and no part can ask it not to."""
        return Mesh.join([self, Mesh(self.places, -self.normals, self.uvs, self.triangles, self.joints, self.weights)])


def top_four(table):
    """The four strongest of a vertex by joint table."""
    joints = np.argsort(-table, axis=1, kind="stable")[:, :4]
    weights = np.take_along_axis(table, joints, 1)
    weights[weights < 0.004] = 0
    joints[weights == 0] = 0
    return joints, weights


def write(material, mesh, path=None):
    path = path or os.path.join(MESHES, f"queen__{material}.glb")
    if material in SHEETS:
        mesh = mesh.both_ways()
    used = np.unique(mesh.joints[mesh.weights > 0])
    # A joint's parents need not come along: every joint is written in model space.
    slot = np.zeros(len(rig.JOINTS), np.int64)
    slot[used] = np.arange(len(used))
    places = mesh.places @ rig.TO_ENGINE.T
    normals = mesh.normals @ rig.TO_ENGINE.T
    normals /= np.maximum(np.linalg.norm(normals, axis=1, keepdims=True), 1e-9)
    # A grain of dust in each corner makes the mesh's box the one above. They come first in the file: the engine builds a hull
    # from the points in their order, and after these eight nothing is outside it. In another order a hem can stall it.
    assert (places > LOW).all() and (places < HIGH).all(), f"{material} leaves its box"
    grain = 2e-4
    corners = np.array([[x, y, z] for x in (0, 1) for y in (0, 1) for z in (0, 1)])
    dust = np.concatenate([np.stack([c, c + (1 - 2 * c) * [grain, 0, 0], c + (1 - 2 * c) * [0, grain, 0]]) for c in corners])
    dust = np.where(dust > 0.5, HIGH - (1 - dust), LOW + dust)
    base = len(dust)
    places = np.concatenate([dust, places]).astype("<f4")
    normals = np.concatenate([np.tile([0, 1, 0], (base, 1)), normals]).astype("<f4")
    uvs = np.concatenate([np.tile([[0, 0], [0.001, 0], [0, 0.001]], (8, 1)), mesh.uvs]).astype("<f4")
    uvs[:, 1] = 1 - uvs[:, 1]  # glTF counts v from the top
    joints = np.concatenate([np.zeros((base, 4), np.int64), slot[mesh.joints] * (mesh.weights > 0)]).astype("<u2")
    weights = np.concatenate([np.tile([1, 0, 0, 0], (base, 1)), mesh.weights]).astype("<f4")
    triangles = np.concatenate([np.arange(base).reshape(-1, 3), mesh.triangles + base]).astype("<u4")
    binds = np.array([np.linalg.inv(rig.REST[k]).T for k in used]).astype("<f4")

    blob, views, accessors = b"", [], []

    def put(data, kind, component, target=None, box=False):
        nonlocal blob
        raw = data.tobytes()
        view = {"buffer": 0, "byteOffset": len(blob), "byteLength": len(raw)}
        if target:
            view["target"] = target
        views.append(view)
        blob += raw + b"\0" * (-len(raw) % 4)
        entry = {"bufferView": len(views) - 1, "componentType": component, "count": len(data) if kind != "SCALAR" else data.size, "type": kind}
        if box:
            entry["min"], entry["max"] = data.min(0).tolist(), data.max(0).tolist()
        accessors.append(entry)
        return len(accessors) - 1

    attributes = {
        "POSITION": put(places, "VEC3", 5126, 34962, True), "NORMAL": put(normals, "VEC3", 5126, 34962),
        "TEXCOORD_0": put(uvs, "VEC2", 5126, 34962), "JOINTS_0": put(joints, "VEC4", 5123, 34962), "WEIGHTS_0": put(weights, "VEC4", 5126, 34962),
    }
    indices = put(triangles, "SCALAR", 5125, 34963)
    inverse = put(binds, "MAT4", 5126)
    nodes = [{"name": f"queen__{material}", "mesh": 0, "skin": 0}]
    for k in used:
        nodes.append({"name": rig.NAMES[k], "matrix": [float(v) for v in rig.REST[k].T.reshape(-1)]})
    scene = {
        "asset": {"version": "2.0", "generator": "builtin_demos/IceThrone/source/queen/queen_glb.py"}, "scene": 0,
        "scenes": [{"nodes": list(range(len(nodes)))}], "nodes": nodes,
        "meshes": [{"name": f"queen__{material}", "primitives": [{"attributes": attributes, "indices": indices}]}],
        "skins": [{"joints": list(range(1, len(nodes))), "inverseBindMatrices": inverse}],
        "buffers": [{"byteLength": len(blob)}], "bufferViews": views, "accessors": accessors,
    }
    text = json.dumps(scene, separators=(",", ":")).encode()
    text += b" " * (-len(text) % 4)
    with open(path, "wb") as out:
        out.write(struct.pack("<4sII", b"glTF", 2, 28 + len(text) + len(blob)))
        out.write(struct.pack("<I4s", len(text), b"JSON") + text + struct.pack("<I4s", len(blob), b"BIN\0") + blob)
    print(f"ASSET queen/queen {material}: {len(mesh.triangles)} triangles, {len(mesh.places)} vertices, {len(used)} joints, {os.path.getsize(path)} bytes")
    return [rig.NAMES[k] for k in used]
