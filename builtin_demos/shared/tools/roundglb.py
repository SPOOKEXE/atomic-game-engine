"""Rounds the numbers in glb files to steps nobody sees, so the repository packs them a quarter smaller.

    uv run --with numpy builtin_demos/shared/tools/roundglb.py [glb or folder ...]    every demo if none is named

`icelib.export` does it for every file it writes. A file that is round already stays as it is. Points move by 0.03 mm
at most, and points that met still meet.
"""

import json
import struct
import sys
from pathlib import Path

import numpy as np

STEPS = {"POSITION": 1 / 16384, "NORMAL": 1 / 512, "TANGENT": 1 / 512, "TEXCOORD_0": 1 / 8192}
WIDTH = {"VEC2": 2, "VEC3": 3, "VEC4": 4}
FLOAT = 5126


def rounded(values, step):
    """The nearest steps, as 32 bit floats. Adding zero turns -0 into 0."""
    return (np.round(np.asarray(values, np.float32) / step) * step + 0.0).astype("<f4")


def settle(path):
    """Rounds one file in place and says whether it changed."""
    path = Path(path)
    old = path.read_bytes()
    magic, version, _ = struct.unpack_from("<III", old)
    size, kind = struct.unpack_from("<II", old, 12)
    assert magic == 0x46546C67 and version == 2 and kind == 0x4E4F534A, f"{path} is no glb"
    tree = json.loads(old[20 : 20 + size])
    data = bytearray(old[20 + size :])
    done = set()
    for mesh in tree.get("meshes", []):
        for primitive in mesh["primitives"]:
            for name, index in primitive["attributes"].items():
                accessor = tree["accessors"][index]
                if name not in STEPS or accessor["componentType"] != FLOAT or index in done:
                    continue
                done.add(index)
                view = tree["bufferViews"][accessor["bufferView"]]
                width = WIDTH[accessor["type"]]
                assert view.get("byteStride", width * 4) == width * 4, f"{path} mixes its attributes"
                # The data chunk begins with its own eight bytes.
                at = 8 + view.get("byteOffset", 0) + accessor.get("byteOffset", 0)
                numbers = np.frombuffer(data, "<f4", accessor["count"] * width, at)
                numbers[:] = rounded(numbers, STEPS[name])
                # The box is part of the format, so it has to be the box of the rounded points.
                table = numbers.reshape(-1, width)
                if "min" in accessor:
                    accessor["min"], accessor["max"] = table.min(0).tolist(), table.max(0).tolist()
    head = json.dumps(tree, separators=(",", ":")).encode()
    head += b" " * (-len(head) % 4)
    new = struct.pack("<IIIII", magic, version, 20 + len(head) + len(data), len(head), kind) + head + data
    if new == old:
        return False
    path.write_bytes(new)
    return True


if __name__ == "__main__":
    named = [Path(word) for word in sys.argv[1:]] or [Path(__file__).resolve().parents[2]]
    files = [file for name in named for file in (sorted(name.rglob("*.glb")) if name.is_dir() else [name])]
    print(f"{sum(settle(file) for file in files)} of {len(files)} files changed")
