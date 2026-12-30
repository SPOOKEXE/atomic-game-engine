"""Makes the mortar racks of the demo out of those of the Godot project FireHazardLabV2.

    uv run --with numpy --with pillow source/racks.py PROJECT

Each rack becomes a small .glb in metres round its middle, with no pictures in it, and
`libraries/FireworkKit/Racks.luau` gets its size and where its tubes end and point.
"""
import json, re, struct, sys
from pathlib import Path
import numpy as np
from PIL import Image

HERE = Path(__file__).resolve().parent.parent
PROJECT = Path(sys.argv[1])
# What the game scales its props by, `Cargo.gd`.
SCALE = 0.03228814 * 1.7
KINDS = [("SingleTube", "Single tube", 14), ("Fan5", "Fan of 5", 38), ("Straight10", "Straight 10", 62), ("CompactV10", "Compact V 10", 74), ("Triple30", "Triple 30", 165)]


def rims(name):
    """The mouths of a rack as `ModelPoints.gd` lists them: place, then way up."""
    text = (PROJECT / "yard/interaction/ModelPoints.gd").read_text()
    body = re.search(r'"%s": \[(.*?)\n\t\]' % name, text, re.S).group(1)
    return [[float(x) for x in row.split(",")[:6]] for row in re.findall(r"\[([^\]]+)\]", body)]


def convert(name):
    folder = PROJECT / "assets/racks"
    model = json.loads((folder / f"{name}.gltf").read_text())
    blob = (folder / f"{name}.bin").read_bytes()
    assert all(not ({"matrix", "rotation", "scale", "translation"} & set(node)) for node in model["nodes"]), "a rack that is turned"
    primitive = model["meshes"][0]["primitives"][0]

    def read(index, kind, width):
        accessor = model["accessors"][index]
        view = model["bufferViews"][accessor["bufferView"]]
        at = view.get("byteOffset", 0) + accessor.get("byteOffset", 0)
        return np.frombuffer(blob, kind, accessor["count"] * width, at).reshape(-1, width)

    places = read(primitive["attributes"]["POSITION"], "<f4", 3) * SCALE
    normals = read(primitive["attributes"]["NORMAL"], "<f4", 3)
    uvs = read(primitive["attributes"]["TEXCOORD_0"], "<f4", 2)
    order = model["accessors"][primitive["indices"]]
    indices = read(primitive["indices"], "<u2" if order["componentType"] == 5123 else "<u4", 1).astype("<u2")
    low, high = places.min(0), places.max(0)
    middle = (low + high) / 2
    places = (places - middle).astype("<f4")

    parts, views = b"", []
    for data, target in ((places, 34962), (normals.astype("<f4"), 34962), (uvs.astype("<f4"), 34962), (indices, 34963)):
        raw = data.tobytes()
        views.append({"buffer": 0, "byteOffset": len(parts), "byteLength": len(raw), "target": target})
        parts += raw + b"\0" * (-len(raw) % 4)
    out = {
        "asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"mesh": 0, "name": name}],
        "meshes": [{"name": name, "primitives": [{"attributes": {"POSITION": 0, "NORMAL": 1, "TEXCOORD_0": 2}, "indices": 3}]}],
        "accessors": [
            {"bufferView": 0, "componentType": 5126, "count": len(places), "type": "VEC3", "min": places.min(0).tolist(), "max": places.max(0).tolist()},
            {"bufferView": 1, "componentType": 5126, "count": len(places), "type": "VEC3"},
            {"bufferView": 2, "componentType": 5126, "count": len(places), "type": "VEC2"},
            {"bufferView": 3, "componentType": 5123, "count": len(indices), "type": "SCALAR"},
        ],
        "bufferViews": views, "buffers": [{"byteLength": len(parts)}],
    }
    text = json.dumps(out, separators=(",", ":")).encode()
    text += b" " * (-len(text) % 4)
    glb = struct.pack("<III", 0x46546C67, 2, 28 + len(text) + len(parts)) + struct.pack("<II", len(text), 0x4E4F534A) + text + struct.pack("<II", len(parts), 0x004E4942) + parts
    (HERE / f"assets/mesh/rack/{name.lower()}.glb").write_bytes(glb)
    tubes = [[*((np.array(row[:3]) * SCALE - [middle[0], low[1], middle[2]]).round(4)), *np.round(row[3:6], 4)] for row in rims(name)]
    return high - low, tubes


rows = []
for name, title, cost in KINDS:
    size, tubes = convert(name)
    listed = ", ".join("{ " + ", ".join(f"{value + 0.0:g}" for value in tube) + " }" for tube in tubes)
    rows.append(f'\tRack("{name}", "{title}", {cost}, Vector3.new({size[0]:.4f}, {size[1]:.4f}, {size[2]:.4f}), {{ {listed} }}),\n')
module = HERE / "libraries/FireworkKit/Racks.luau"
text = module.read_text()
start, end = text.index("-- <made by source/racks.py>\n"), text.index("-- </made>")
module.write_text(text[:start] + "-- <made by source/racks.py>\nRacks.Kinds = {\n" + "".join(rows) + "}\n" + text[end:])
for source, name in (("FH_Pine", "pine"), ("FH_Normal", "pine-normal"), ("FH_Roughness", "pine-rough")):
    Image.open(PROJECT / f"assets/racks/{source}.png").convert("RGB").resize((1024, 1024), Image.LANCZOS).save(HERE / f"assets/image/rack/{name}.jpg", quality=88)
