"""Makes the pieces of IsleKit and the list of them that its scripts read.

    builtin_demos/shared/tools/blender.sh builtin_demos/SurvivalIsles/source/kit/make.py              every piece
    builtin_demos/shared/tools/blender.sh builtin_demos/SurvivalIsles/source/kit/make.py wall/ door/  those that begin so

It needs numpy only, so `uv run --with numpy make.py` does the same without Blender.
"""
import json
import math
import struct
import sys
import time
from concurrent.futures import ProcessPoolExecutor
from contextlib import nullcontext
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import kitlib
import props  # noqa: F401
import rocks  # noqa: F401
import shell  # noqa: F401
import strand  # noqa: F401
import tools  # noqa: F401
import works  # noqa: F401

MANIFEST = kitlib.DEMO / "libraries/IsleKit/Manifest.luau"


def number(value):
    return f"{value:.5g}"


def manifest():
    """The parts of each asset: mesh, material, middle, size and triangles, read from the files themselves."""
    groups = {}
    for path in sorted(kitlib.MESHES.rglob("*__*.glb")):
        data = path.read_bytes()
        tree = json.loads(data[20 : 20 + struct.unpack_from("<I", data, 12)[0]])
        place, corners = tree["accessors"][0], tree["accessors"][3]["count"]
        middle = ", ".join(number((a + b) / 2) for a, b in zip(place["min"], place["max"]))
        size = ", ".join(number(max(b - a, 1e-3)) for a, b in zip(place["min"], place["max"]))
        asset, look = path.relative_to(kitlib.MESHES).with_suffix("").as_posix().split("__")
        groups.setdefault(asset, []).append(
            f'\t\t{{ Mesh = "{asset}__{look}", Material = "{look}", Middle = Vector3.new({middle}), Size = Vector3.new({size}), Triangles = {corners // 3} }},'
        )
    lines = [
        "--!strict", "-- Made by source/kit/make.py from the glb files. Do not edit.", "",
        "export type Piece = { Mesh: string, Material: string, Middle: Vector3, Size: Vector3, Triangles: number }", "",
        "local Manifest: { [string]: { Piece } } = {",
    ]
    for asset, rows in sorted(groups.items()):
        lines += [f'\t["{asset}"] = {{', *rows, "\t},"]
    MANIFEST.parent.mkdir(parents=True, exist_ok=True)
    MANIFEST.write_text("\n".join([*lines, "}", "", "return Manifest", ""]))
    return len(groups)


def make(name):
    """Makes one piece and answers its triangles."""
    function, seed, more = kitlib.PIECES[name]
    build = kitlib.Build(seed)
    function(build, **more)
    return name, build.write(name)


def main():
    inside = "bpy" in sys.modules
    words = sys.argv[sys.argv.index("--") + 1 :] if "--" in sys.argv else [] if inside else sys.argv[1:]
    names = [name for name in kitlib.PIECES if not words or name.startswith(tuple(words))]
    begun, total = time.time(), 0
    # Blender's own Python cannot start others like itself.
    with nullcontext() if inside else ProcessPoolExecutor(6) as pool:
        for name, count in pool.map(make, names, chunksize=2) if pool else map(make, names):
            total += count
            if words or count > 6000:
                print(f"{name}: {count} triangles")
    if not words:
        for path in kitlib.MESHES.rglob("*__*.glb"):
            if path.relative_to(kitlib.MESHES).with_suffix("").as_posix().split("__")[0] not in kitlib.PIECES:
                path.unlink()
    size = sum(path.stat().st_size for path in kitlib.MESHES.rglob("*.glb"))
    print(f"{manifest()} pieces, {total} triangles made, {size / 1e6:.1f} MB, {math.ceil(time.time() - begun)} s")


if __name__ == "__main__":
    main()
