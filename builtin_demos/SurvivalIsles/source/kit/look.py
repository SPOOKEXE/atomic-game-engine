"""A small Cycles picture of pieces in a row, on the processor:

    builtin_demos/shared/tools/blender.sh builtin_demos/SurvivalIsles/source/kit/look.py OUT.png wall/lap_a door/plank ...

A last word such as `at=30,12` turns the eye: degrees round, degrees up. `gap=0.3` sets the space between pieces.
"""
import math
import sys
from pathlib import Path

import bpy
from mathutils import Matrix, Vector

MESHES = Path(__file__).resolve().parents[2] / "assets/mesh"
LOOKS = {
    "Wood": (0.32, 0.29, 0.25), "Paint": (0.45, 0.10, 0.07), "Plank": (0.24, 0.17, 0.10), "Shake": (0.17, 0.15, 0.13), "Bark": (0.12, 0.09, 0.07),
    "Endgrain": (0.42, 0.33, 0.22), "Rust": (0.30, 0.13, 0.06), "Stone": (0.33, 0.32, 0.30), "Rubble": (0.10, 0.10, 0.09), "Mortar": (0.42, 0.40, 0.36),
    "Rope": (0.40, 0.31, 0.18), "RopeTarred": (0.07, 0.05, 0.04), "Net": (0.10, 0.20, 0.18), "Cloth": (0.36, 0.34, 0.24), "Hay": (0.50, 0.40, 0.18), "Rock": (0.28, 0.28, 0.27),
    "Glass": (0.05, 0.08, 0.09), "Glow": (0.9, 0.6, 0.2),
    "Haft": (0.36, 0.24, 0.13), "Iron": (0.10, 0.10, 0.11), "Steel": (0.45, 0.45, 0.46), "Paper": (0.55, 0.50, 0.38), "Label": (0.40, 0.09, 0.05), "Cord": (0.40, 0.31, 0.18),
    "Sacking": (0.36, 0.29, 0.18), "Bottle": (0.05, 0.12, 0.07),
}

out, *words = sys.argv[sys.argv.index("--") + 1 :]
options = dict(word.split("=") for word in words if "=" in word)
names = [word for word in words if "=" not in word]
turn_, up = (float(v) for v in options.get("at", "28,14").split(","))
gap = float(options.get("gap", 0.4))
bpy.ops.wm.read_factory_settings(use_empty=True)
scene = bpy.context.scene


def material(name):
    made = bpy.data.materials.get(name)
    if not made:
        made = bpy.data.materials.new(name)
        made.use_nodes = True
        node = next(n for n in made.node_tree.nodes if n.type == "BSDF_PRINCIPLED")
        node.inputs["Base Color"].default_value = (*LOOKS[name], 1)
        node.inputs["Roughness"].default_value = 0.7
        made.use_backface_culling = True
    return made


x, tall = 0.0, 0.0
low_all, high_all = Vector((1e9,) * 3), Vector((-1e9,) * 3)
for name in names:
    made = []
    for path in sorted(MESHES.glob(name + "__*.glb")):
        bpy.ops.import_scene.gltf(filepath=str(path))
        for obj in bpy.context.selected_objects:
            obj.data.materials.clear()
            obj.data.materials.append(material(path.stem.split("__")[1]))
            made.append(obj)
    corners = [o.matrix_world @ Vector(c) for o in made for c in o.bound_box]
    low = Vector(min(c[k] for c in corners) for k in range(3))
    high = Vector(max(c[k] for c in corners) for k in range(3))
    shift = Vector((x - low.x, 0, 0))
    for obj in made:
        obj.matrix_world = Matrix.Translation(shift) @ obj.matrix_world
    low_all = Vector(min(a, b) for a, b in zip(low_all, low + shift))
    high_all = Vector(max(a, b) for a, b in zip(high_all, high + shift))
    x += high.x - low.x + gap

middle, radius = (low_all + high_all) / 2, (high_all - low_all).length / 2
scene.render.engine = "CYCLES"
scene.cycles.device, scene.cycles.samples, scene.cycles.use_denoising = "CPU", int(options.get("samples", 24)), True
scene.render.threads_mode, scene.render.threads = "FIXED", 8
scene.render.resolution_x, scene.render.resolution_y = (int(v) for v in options.get("size", "1400,800").split(","))
world = bpy.data.worlds.new("Day")
world.use_nodes = True
sky = next(n for n in world.node_tree.nodes if n.type == "BACKGROUND")
sky.inputs[0].default_value, sky.inputs[1].default_value = (0.55, 0.65, 0.8, 1), 0.7
scene.world = world
lamp = bpy.data.objects.new("Sun", bpy.data.lights.new("Sun", "SUN"))
lamp.data.energy, lamp.data.angle = 4.0, 0.02
lamp.rotation_euler = (math.radians(50), 0, math.radians(35))
scene.collection.objects.link(lamp)
camera = bpy.data.objects.new("Eye", bpy.data.cameras.new("Eye"))
camera.data.type, camera.data.clip_end = "ORTHO", 500
away = Vector((math.sin(math.radians(turn_)) * math.cos(math.radians(up)), -math.cos(math.radians(turn_)) * math.cos(math.radians(up)), math.sin(math.radians(up))))
camera.location = middle + away * (radius * 2 + 5)
camera.rotation_euler = away.to_track_quat("Z", "Y").to_euler()
scene.collection.objects.link(camera)
scene.camera = camera
bpy.context.view_layer.update()
inverse = camera.matrix_world.inverted()
seen = [inverse @ Vector((a, b, c)) for a in (low_all.x, high_all.x) for b in (low_all.y, high_all.y) for c in (low_all.z, high_all.z)]
ratio = scene.render.resolution_x / scene.render.resolution_y
width, height = max(p.x for p in seen) - min(p.x for p in seen), max(p.y for p in seen) - min(p.y for p in seen)
camera.data.ortho_scale = max(width, height * ratio) * 1.04
scene.render.filepath = out
bpy.ops.render.render(write_still=True)
print("PICTURE", out)
