"""Pictures of her on the processor, for the person who makes her."""
import math
import os

import bpy
import numpy as np
from mathutils import Vector

SHOTS = os.path.expanduser("~/.cache/ice-throne-demo/shots/queen")

# Where the eye is and what it looks at, in Blender axes, and the lens.
VIEWS = {
    "front": ((0, -5.2, 1.15), (0, 0, 0.90), 100), "back": ((0, 6.4, 1.6), (0, 0.5, 0.80), 95), "side": ((5.8, 0.3, 1.15), (0, 0.5, 0.90), 88),
    "quarter": ((3.4, -4.2, 1.5), (0, 0.1, 0.90), 98), "behind": ((-3.0, 4.4, 1.9), (0, 0.4, 0.80), 82),
    "face": ((0, -1.0, 1.665), (0, 0, 1.650), 120), "face34": ((0.62, -0.80, 1.69), (0.0, -0.01, 1.650), 120), "faceside": ((1.02, -0.02, 1.665), (0, -0.0, 1.650), 120),
    "bust": ((0.55, -1.75, 1.60), (0, 0, 1.46), 85), "bustback": ((-0.7, 1.75, 1.60), (0, 0, 1.40), 85),
    "eyes": ((0.10, -0.55, 1.670), (0.0, -0.07, 1.655), 130), "hand": ((0.95, -0.45, 1.05), (0.555, -0.03, 1.00), 120), "palm": ((0.10, -0.40, 0.70), (0.555, -0.03, 1.00), 110),
    "lap": ((0.9, -3.0, 1.5), (0.25, -0.50, 0.35), 75), "seat": ((0.35, -2.6, 1.75), (0.05, -0.1, 0.95), 62), "seatface": ((0.10, -1.15, 1.42), (0.0, 0.0, 1.38), 110),
    "castface": ((0.12, -1.20, 1.60), (0.0, 0.05, 1.655), 105), "wide": ((1.2, -5.6, 1.7), (0.25, -0.4, 0.78), 62),
    "casteyes": ((0.10, -0.62, 1.66), (0.02, 0.0, 1.655), 125), "seateyes": ((0.06, -0.62, 1.42), (0.0, 0.0, 1.385), 125),
    "castfront": ((0.10, -3.1, 1.62), (-0.02, 0, 1.52), 85), "castclose": ((0.55, -2.3, 1.62), (-0.10, 0, 1.52), 85), "facelap": ((0.45, -2.3, 1.62), (-0.10, -0.1, 1.05), 62),
    "sideright": ((-5.2, 0.9, 1.35), (0, 0.45, 0.88), 80), "sideleft": ((5.2, 0.9, 1.35), (0, 0.45, 0.88), 80), "rear": ((-0.9, 5.4, 1.5), (-0.1, 0.4, 0.85), 80),
    "above": ((0.4, -1.2, 6.0), (0.4, -0.8, 0.0), 60), "room": ((2.6, -5.5, 2.2), (0.15, -0.9, 0.85), 70), "roomfar": ((-3.2, -4.6, 1.7), (0.0, -0.6, 0.80), 70),
}


def mesh(name, places, triangles, normals=None, uvs=None, material=None):
    data = bpy.data.meshes.new(name)
    data.vertices.add(len(places))
    data.vertices.foreach_set("co", np.asarray(places, np.float32).ravel())
    data.loops.add(len(triangles) * 3)
    data.loops.foreach_set("vertex_index", np.asarray(triangles, np.int32).ravel())
    data.polygons.add(len(triangles))
    data.polygons.foreach_set("loop_start", np.arange(len(triangles), dtype=np.int32) * 3)
    data.update(calc_edges=True)
    data.polygons.foreach_set("use_smooth", np.ones(len(triangles), bool))
    if uvs is not None:
        layer = data.uv_layers.new(name="UVMap")
        layer.data.foreach_set("uv", np.asarray(uvs, np.float32)[np.asarray(triangles).ravel()].ravel())
    if normals is not None:
        data.normals_split_custom_set_from_vertices(np.asarray(normals, np.float32).tolist())
    obj = bpy.data.objects.new(name, data)
    bpy.context.scene.collection.objects.link(obj)
    if material is not None:
        data.materials.append(material)
    return obj


def paint(name, colour=(0.8, 0.8, 0.8), rough=0.5, maps=None, metal=0.0, alpha=1.0, subsurface=0.0, coat=0.0):
    made = bpy.data.materials.new(name)
    made.use_nodes = True
    tree = made.node_tree
    node = next(n for n in tree.nodes if n.type == "BSDF_PRINCIPLED")
    node.inputs["Base Color"].default_value = (*colour, 1)
    node.inputs["Roughness"].default_value = rough
    node.inputs["Metallic"].default_value = metal
    node.inputs["Alpha"].default_value = alpha
    node.inputs["Subsurface Weight"].default_value = subsurface
    node.inputs["Subsurface Radius"].default_value = (0.010, 0.004, 0.003)
    node.inputs["Subsurface Scale"].default_value = 0.5
    node.inputs["Coat Weight"].default_value = coat
    for key, path in (maps or {}).items():
        if not os.path.exists(path):
            continue
        image = tree.nodes.new("ShaderNodeTexImage")
        image.image = bpy.data.images.load(path, check_existing=False)
        if key == "Base Color":
            tree.links.new(image.outputs[0], node.inputs[key])
        elif key == "Alpha":
            image.image.colorspace_settings.name = "Non-Color"
            tree.links.new(image.outputs["Alpha"], node.inputs[key])
        else:
            image.image.colorspace_settings.name = "Non-Color"
            if key == "Normal":
                bend = tree.nodes.new("ShaderNodeNormalMap")
                tree.links.new(image.outputs[0], bend.inputs["Color"])
                tree.links.new(bend.outputs[0], node.inputs[key])
            else:
                tree.links.new(image.outputs[0], node.inputs[key])
    return made


def shoot(tag, views, size=640, samples=32, day=False):
    scene = bpy.context.scene
    scene.render.engine = "CYCLES"
    scene.cycles.device = "CPU"
    scene.cycles.samples = samples
    scene.cycles.use_denoising = True
    scene.render.threads_mode = "FIXED"
    scene.render.threads = 6
    scene.view_settings.view_transform = "AgX"
    world = bpy.data.worlds.new("Look")
    world.use_nodes = True
    back = next(n for n in world.node_tree.nodes if n.type == "BACKGROUND")
    back.inputs[0].default_value = (0.35, 0.40, 0.48, 1) if day else (0.030, 0.060, 0.12, 1)
    scene.world = world
    made = []
    for at, power, colour, size_of in (((-1.6, -2.6, 3.0), 120 if day else 150, (0.95, 0.97, 1.0), 1.4), ((2.4, -1.2, 1.4), 30, (0.55, 0.72, 1), 1.5), ((0.8, 2.8, 2.8), 130, (0.45, 0.80, 1), 1.2)):
        light = bpy.data.lights.new("Look", "AREA")
        light.energy, light.color, light.size = power, colour, size_of
        lamp = bpy.data.objects.new("Look", light)
        lamp.location = at
        lamp.rotation_euler = (Vector((0, 0, 1.1)) - lamp.location).to_track_quat("-Z", "Y").to_euler()
        scene.collection.objects.link(lamp)
        made.append(lamp)
    camera = bpy.data.objects.new("Look", bpy.data.cameras.new("Look"))
    camera.data.clip_start = 0.01
    scene.collection.objects.link(camera)
    scene.camera = camera
    os.makedirs(SHOTS, exist_ok=True)
    for view in views:
        eye, at, lens = VIEWS[view] if isinstance(view, str) else view[1:]
        name = view if isinstance(view, str) else view[0]
        tall = name in {"front", "back", "side", "quarter", "behind"}
        scene.render.resolution_x = int(size * (0.8 if tall else 1))
        scene.render.resolution_y = size
        camera.data.lens = lens * (0.9 if tall else 1)
        camera.location = eye
        camera.rotation_euler = (Vector(at) - Vector(eye)).to_track_quat("-Z", "Y").to_euler()
        scene.render.filepath = os.path.join(SHOTS, f"{tag}-{name}.png")
        bpy.ops.render.render(write_still=True)
        print("LOOK", scene.render.filepath)
    for obj in made + [camera]:
        bpy.data.objects.remove(obj)


def materials(pack):
    """The five looks, with her textures where they are made."""
    at = lambda name: os.path.join(pack, name)
    return {
        "Skin": paint("Skin", (0.85, 0.66, 0.62), 0.45, {"Base Color": at("skin-color.png"), "Roughness": at("skin-rough.png")}, subsurface=0.12),
        "Hair": paint("Hair", (0.80, 0.86, 0.95), 0.38, {"Base Color": at("hair-color.png"), "Normal": at("hair-normal.png")}),
        "Dress": paint("Dress", (0.55, 0.72, 0.90), 0.42, {"Base Color": at("dress-color.png"), "Normal": at("dress-normal.png")}),
        "Veil": paint("Veil", (0.62, 0.80, 1.0), 0.35, {"Base Color": at("veil-color.png")}, alpha=0.42),
        "Eyes": paint("Eyes", (0.30, 0.50, 0.90), 0.08, {"Base Color": at("eyes-color.png")}, coat=0.6),
    }


def read(path):
    """Places, normals and triangles of an unskinned glb, Blender axes."""
    import json
    import struct

    import queen_rig as rig

    data = open(path, "rb").read()
    size = struct.unpack_from("<I", data, 12)[0]
    scene = json.loads(data[20 : 20 + size])
    binary = data[28 + size :]

    def get(index):
        entry = scene["accessors"][index]
        view = scene["bufferViews"][entry["bufferView"]]
        kind = {5126: "<f4", 5123: "<u2", 5125: "<u4"}[entry["componentType"]]
        wide = {"SCALAR": 1, "VEC3": 3}[entry["type"]]
        return np.frombuffer(binary, kind, entry["count"] * wide, view.get("byteOffset", 0) + entry.get("byteOffset", 0)).reshape(-1, wide)

    part = scene["meshes"][0]["primitives"][0]
    return get(part["attributes"]["POSITION"]) @ rig.TO_ENGINE, get(part["attributes"]["NORMAL"]) @ rig.TO_ENGINE, get(part["indices"]).reshape(-1, 3)


def regalia(pack, pose):
    """What she wears, set on her in a pose."""
    import glob

    import icelib
    import queen_rig as rig
    from queen_wear import HANGING, WEAR

    made = []
    frames = rig.solve(pose)
    for asset, joint, offset, *hung in [*WEAR, *HANGING]:
        m = frames[rig.SLOT[joint]] @ offset
        if hung:
            # On its thread it hangs straight down, whatever the joint does.
            m = rig.frame(np.eye(3) * hung[1], m[:3, 3])
        for path in sorted(glob.glob(os.path.join(pack, f"{asset}__*.glb"))):
            p, n, t = read(path)
            q = p @ rig.TO_ENGINE.T @ m[:3, :3].T + m[:3, 3]
            k = n @ rig.TO_ENGINE.T @ m[:3, :3].T
            made.append(mesh(asset, q @ rig.TO_ENGINE, t, k @ rig.TO_ENGINE, None, icelib.material(os.path.basename(path)[:-4].split("__")[1])))
    return made
