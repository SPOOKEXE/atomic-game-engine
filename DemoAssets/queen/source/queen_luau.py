"""Writes the skeleton the Luau side needs, and queen-frames.md for the people who hang things on her."""
import os

import numpy as np

import queen_rig as rig

HERE = os.path.dirname(os.path.abspath(__file__))
LIBRARY = os.path.join(HERE, "../../../mono.engine/examples/assets/scripts/libraries/IceThroneQueen")


def number(v):
    text = f"{v:.5f}".rstrip("0").rstrip(".")
    return "0" if text in ("-0", "") else text


def cframe(m):
    values = [*m[:3, 3], *m[:3, :3].reshape(-1)]
    if np.allclose(m[:3, :3], np.eye(3), atol=1e-6):
        values = values[:3]
    return f"CFrame.new({', '.join(number(v) for v in values)})"


def skeleton(parts):
    """`parts` maps a material to the names of the joints its mesh uses, in the mesh's own order."""
    lines = [
        "--!strict", "-- Made by DemoAssets/queen/source from queen_rig.py. Do not edit.", "--",
        "-- Joints in parent order. `Rest` stands in the parent's space, metres at scale 1. `Parts` lists the joints of each mesh.", "",
        "export type Joint = { Name: string, Parent: number, Rest: CFrame }", "", "local Skeleton = {}", "", "Skeleton.Joints = {",
    ]
    for k, joint in enumerate(rig.JOINTS):
        lines.append(f'\t{{ Name = "{joint.name}", Parent = {rig.PARENT[k] + 1}, Rest = {cframe(rig.LOCAL[k])} }},')
    lines += ["} :: { Joint }", "", "Skeleton.Parts = {"]
    for material, names in sorted(parts.items()):
        lines.append(f"\t{material} = {{ " + ", ".join(str(rig.SLOT[n] + 1) for n in names) + " },")
    lines += ["} :: { [string]: { number } }", "", "return Skeleton", ""]
    os.makedirs(LIBRARY, exist_ok=True)
    with open(os.path.join(LIBRARY, "Skeleton.luau"), "w") as out:
        out.write("\n".join(lines))
