#!/usr/bin/env python3
"""Writes IceThroneKit/Manifest.luau: the parts of each asset, their middle, size and triangles, read from the glb files.

usage: python3 builtin_demos/shared/tools/manifest.py [--check]
"""
import json
import struct
import sys
from pathlib import Path

DEMO = Path(__file__).resolve().parents[2] / "IceThrone"
OUT = DEMO / "libraries/IceThroneKit/Manifest.luau"
PACKS = ("ice", "queen")


def bounds(path):
    """The box of every mesh in the file in engine axes, its triangles, and whether it has a skin."""
    data = path.read_bytes()
    length = struct.unpack_from("<I", data, 12)[0]
    scene = json.loads(data[20 : 20 + length])
    low, high, triangles = [1e9] * 3, [-1e9] * 3, 0
    for mesh in scene["meshes"]:
        for part in mesh["primitives"]:
            box = scene["accessors"][part["attributes"]["POSITION"]]
            low = [min(a, b) for a, b in zip(low, box["min"])]
            high = [max(a, b) for a, b in zip(high, box["max"])]
            triangles += scene["accessors"][part["indices"]]["count"] // 3
    return low, high, triangles, bool(scene.get("skins"))


def main():
    lines = [
        "--!strict", "-- Made by builtin_demos/shared/tools/manifest.py from the glb files. Do not edit.", "",
        "export type Piece = { Mesh: string, Material: string, Middle: Vector3, Size: Vector3, Triangles: number, Skinned: boolean }",
        "", "local Manifest: { [string]: { Piece } } = {",
    ]
    for pack in PACKS:
        groups = {}
        for path in sorted((DEMO / "assets/mesh" / pack).glob("*__*.glb")):
            groups.setdefault(path.stem.split("__")[0], []).append(path)
        for asset, paths in sorted(groups.items()):
            lines.append(f'\t["{pack}/{asset}"] = {{')
            for path in paths:
                low, high, triangles, skinned = bounds(path)
                middle = ", ".join(f"{(a + b) / 2:.5g}" for a, b in zip(low, high))
                size = ", ".join(f"{max(b - a, 1e-4):.5g}" for a, b in zip(low, high))
                lines.append(
                    f'\t\t{{ Mesh = "demoassets/IceThrone/mesh/{pack}/{path.stem}.amesh", Material = "{path.stem.split("__")[1]}", '
                    f"Middle = Vector3.new({middle}), Size = Vector3.new({size}), Triangles = {triangles}, Skinned = {str(skinned).lower()} }},"
                )
            lines.append("\t},")
    text = "\n".join([*lines, "}", "", "return Manifest", ""])
    if "--check" in sys.argv:
        sys.exit(0 if OUT.exists() and OUT.read_text() == text else "the manifest is out of date: run builtin_demos/shared/tools/manifest.py")
    OUT.parent.mkdir(parents=True, exist_ok=True)
    OUT.write_text(text)
    print(f"{OUT}: {text.count('Mesh = ')} meshes")


main()
