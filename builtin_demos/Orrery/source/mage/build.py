"""Makes the mage: blender.sh build.py [parts] [views] [size]. Parts not named are taken from the last run.

    parts   all, or some of Skin,Eyes,Hair,Coat,Skirt,Scarf,Trousers,Leather,Silver,Hat
    views   pictures to take with Cycles, see VIEWS; none by default
"""
import os
import pickle
import sys

sys.dont_write_bytecode = True
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mage_base as base  # noqa: E402
import mage_cloth as cloth  # noqa: E402
import mage_hair as hair  # noqa: E402
import mage_luau as luau  # noqa: E402
import mage_skin as skin  # noqa: E402
import queen_look as look  # noqa: E402

KEPT = os.path.expanduser("~/.cache/orrery-demo/work")
MAKERS = {
    "Skin": skin.make, "Eyes": skin.make_eyes, "Hair": hair.make, "Coat": cloth.coat, "Skirt": cloth.skirt, "Scarf": cloth.scarf,
    "Trousers": cloth.trousers, "Leather": lambda: base.glb.Mesh.join([cloth.boots(), cloth.belts()]), "Silver": cloth.silver, "Hat": cloth.hat,
}
VIEWS = {
    "front": ((0, -5.0, 1.05), (0, 0, 1.00), 88), "quarter": ((3.2, -3.9, 1.3), (0, 0, 1.00), 88), "back": ((-1.6, 4.8, 1.4), (0, 0.05, 1.00), 88),
    "face": ((0.02, -1.0, 1.640), (0, 0, 1.680), 80), "face34": ((-0.60, -0.82, 1.66), (0, -0.01, 1.670), 80), "face_low": ((0.35, -0.95, 1.58), (0, -0.01, 1.68), 70), "shoulder": ((0.5, -1.5, 1.75), (0, 0, 1.42), 90), "bust": ((0.55, -1.7, 1.50), (0, 0, 1.36), 80),
}


def main():
    args = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    want = list(MAKERS) if not args or args[0] == "all" else [k for k in args[0].split(",") if k]
    os.makedirs(KEPT, exist_ok=True)
    for folder in (base.glb.MESHES, base.glb.IMAGES):
        os.makedirs(folder, exist_ok=True)
    look.bpy.ops.wm.read_factory_settings(use_empty=True)
    cloth.paint_wool()
    names, made = {}, {}
    for key, make in MAKERS.items():
        kept = os.path.join(KEPT, key + ".pkl")
        if key in want or not os.path.exists(kept):
            made[key] = make()
            pickle.dump(made[key], open(kept, "wb"))
        else:
            made[key] = pickle.load(open(kept, "rb"))
        names[key] = base.write(key, made[key])
    luau.skeleton(names)
    if len(args) > 1:
        at = lambda name: os.path.join(base.glb.IMAGES, name + ".png")
        p = look.paint
        looks = {
            "Skin": p("Skin", maps={"Base Color": at("skin-color"), "Roughness": at("skin-rough")}, subsurface=0.12), "Eyes": p("Eyes", rough=0.08, maps={"Base Color": at("eyes-color")}, coat=0.6),
            "Hair": p("Hair", rough=0.42, maps={"Base Color": at("hair-color"), "Normal": at("hair-normal")}), "Hat": p("Hat", (0.014, 0.020, 0.070), 0.9),
            "Coat": p("Coat", (0.014, 0.020, 0.070), 0.85), "Skirt": p("Skirt", rough=0.85, maps={"Base Color": at("skirt-color"), "Normal": at("skirt-normal")}),
            "Scarf": p("Scarf", (0.10, 0.17, 0.30), 0.9), "Trousers": p("Trousers", (0.030, 0.028, 0.036), 0.85), "Leather": p("Leather", (0.075, 0.032, 0.018), 0.45),
            "Silver": p("Silver", (0.72, 0.75, 0.82), 0.25, metal=1.0),
        }
        for key, m in made.items():
            look.mesh(key, m.places, m.triangles, m.normals, m.uvs, looks[key])
        look.SHOTS = os.path.expanduser("~/.cache/orrery-demo/shots/mage")
        look.VIEWS = VIEWS
        look.shoot("m", args[1].split(","), int(args[2]) if len(args) > 2 else 700, 24, day=True)


main()
