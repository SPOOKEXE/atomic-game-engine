"""Writes the skeleton that libraries/OrreryMage poses."""
import os

import mage_base as base
import queen_luau as shared
from mage_base import rig


def skeleton(parts):
    lines = [
        "--!strict", "-- Made by builtin_demos/Orrery/source/mage from mage_base.py. Do not edit.", "--",
        "-- Joints in parent order. `Rest` stands in the parent's space, in metres. `Parts` lists the joints of each mesh.", "",
        "export type Joint = { Name: string, Parent: number, Rest: CFrame }", "", "local Skeleton = {}", "", "Skeleton.Joints = {",
    ]
    for k, joint in enumerate(rig.JOINTS):
        lines.append(f'\t{{ Name = "{joint.name}", Parent = {rig.PARENT[k] + 1}, Rest = {shared.cframe(rig.LOCAL[k])} }},')
    lines += ["} :: { Joint }", "", "Skeleton.Parts = {"]
    for material, names in parts.items():
        lines.append(f"\t{material} = {{ " + ", ".join(str(rig.SLOT[n] + 1) for n in names) + " },")
    low, high = base.glb.LOW, base.glb.HIGH
    lines += [
        "} :: { [string]: { number } }", "", "-- Every mesh spans this box.",
        f"Skeleton.Size = Vector3.new({', '.join(shared.number(v) for v in high - low)})", f"Skeleton.Middle = Vector3.new({', '.join(shared.number(v) for v in (high + low) / 2)})", "", "return Skeleton", "",
    ]
    folder = os.path.join(base.DEMO, "libraries/OrreryMage")
    os.makedirs(folder, exist_ok=True)
    with open(os.path.join(folder, "Skeleton.luau"), "w") as out:
        out.write("\n".join(lines))
