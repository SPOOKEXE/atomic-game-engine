#!/usr/bin/env python3
"""Writes libraries/OrreryKit/Manifest.luau: middle and size of every plain mesh, read from the glb files.

usage: python3 builtin_demos/Orrery/source/manifest.py
"""
import json
import struct
from pathlib import Path

DEMO = Path(__file__).resolve().parents[1]


def box(path):
    data = path.read_bytes()
    scene = json.loads(data[20 : 20 + struct.unpack_from("<I", data, 12)[0]])
    held = [scene["accessors"][part["attributes"]["POSITION"]] for mesh in scene["meshes"] for part in mesh["primitives"]]
    low, high = [min(h["min"][k] for h in held) for k in range(3)], [max(h["max"][k] for h in held) for k in range(3)]
    vector = lambda values: "Vector3.new(" + ", ".join(f"{v:.5g}" for v in values) + ")"
    return vector([(a + b) / 2 for a, b in zip(low, high)]), vector([max(b - a, 1e-4) for a, b in zip(low, high)])


lines = [
    "--!strict", "-- Made by builtin_demos/Orrery/source/manifest.py from the glb files. Do not edit.", "",
    "export type Piece = { Mesh: string, Look: string, Middle: Vector3, Size: Vector3 }", "", "local Manifest: { [string]: { Piece } } = {",
]
groups = {}
for path in sorted((DEMO / "assets/mesh").glob("*/*__*.glb")):
    if not path.stem.startswith("mage__"):
        groups.setdefault(path.stem.split("__")[0], []).append(path)
for name, paths in sorted(groups.items()):
    lines.append(f'\t["{name}"] = {{')
    for path in paths:
        middle, size = box(path)
        lines.append(f'\t\t{{ Mesh = "demoassets/Orrery/mesh/{path.parent.name}/{path.stem}.amesh", Look = "{path.stem.split("__")[1]}", Middle = {middle}, Size = {size} }},')
    lines.append("\t},")
(DEMO / "libraries/OrreryKit/Manifest.luau").write_text("\n".join([*lines, "}", "", "return Manifest", ""]))
print(f"{sum(map(len, groups.values()))} meshes")
