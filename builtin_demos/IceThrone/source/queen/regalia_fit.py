"""The regalia on the queen, for a look only: exports nothing. Arguments: `views=`, `size=`, `samples=`, `focus=x,y,z,size`, `look=only,these`."""
import os
import sys

import bpy
import numpy as np
from mathutils import Matrix

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import icelib
import regalia_armour as armour
import regalia_jewels as jewels
import regalia_lib as lib
import queen_rig as rig
import queen_wear as wear

MADE = {
    "crown": jewels.crown, "earring": jewels.earring, "choker": jewels.choker, "belt-gem": jewels.belt_gem,
    "pauldron-left": armour.pauldron, "pauldron-right": lambda: armour.pauldron().mirror("pauldron-right"),
    "cuff-left": armour.cuff, "cuff-right": lambda: armour.cuff().mirror("cuff-right"),
}
# The shoulder pieces ride the collar bones: joint, then place and turn in Blender axes and model degrees.
PAULDRONS = [
    ("pauldron-left", "LeftShoulder", wear.on("LeftShoulder", (0.150, 0.016, 1.428), (0, 0, -14))),
    ("pauldron-right", "RightShoulder", wear.on("RightShoulder", (-0.150, 0.016, 1.428), (0, 0, 14))),
]
# Blender axes to the engine's.
TURN = Matrix(((1, 0, 0, 0), (0, 0, 1, 0), (0, -1, 0, 0), (0, 0, 0, 1)))


def main():
    for asset, joint, offset in PAULDRONS:
        print("WEAR", asset, joint, " ".join(f"{v:.4f}" for v in offset[:3, 3]), "/", " / ".join(" ".join(f"{v:.3f}" for v in row) for row in offset[:3, :3]))
    options = dict(a.split("=", 1) for a in sys.argv[sys.argv.index("--") + 1:] if "=" in a)
    icelib.reset()
    folder = os.path.join(HERE, "../../assets/mesh/queen")
    for look in ("Skin", "Dress", "Hair", "Eyes", "Veil"):
        path = os.path.join(folder, f"queen__{look}.glb")
        if not os.path.exists(path) or look in options.get("without", "").split(","):
            continue
        before = set(bpy.data.objects)
        bpy.ops.import_scene.gltf(filepath=path)
        for obj in set(bpy.data.objects) - before:
            if obj.type == "MESH":
                obj.data.materials.clear()
                obj.data.materials.append(icelib.material(look))
    only = options.get("look", "").split(",") if "look" in options else None
    for asset, joint, offset in [w for w in wear.WEAR if not w[0].startswith("pauldron")] + PAULDRONS:
        if asset not in MADE or (only and asset not in only):
            continue
        place = TURN.inverted() @ Matrix((rig.REST[rig.SLOT[joint]] @ offset).tolist()) @ TURN
        for obj in MADE[asset]().objects():
            obj.matrix_world = place
    bpy.context.view_layer.update()
    shown = [o for o in bpy.data.objects if o.type == "MESH" and not o.hide_render]
    views = [tuple(float(x) for x in v.split(",")) if "," in v else v for v in options.get("views", "front").split(";")]
    focus = [float(x) for x in options["focus"].split(",")] if "focus" in options else None
    lib.show(options.get("name", "fit"), shown, views, int(options.get("size", 800)), int(options.get("samples", 48)), 85, focus)


main()
