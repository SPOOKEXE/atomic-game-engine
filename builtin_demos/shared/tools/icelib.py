"""Shared helpers for the Blender scripts that make the assets of IceThrone. Run through blender.sh.

One glb holds one mesh with one material, named `<asset>__<Material>.glb`, because an engine part wears one material.
The material itself lives in the engine (IceThroneKit/Materials.luau); here it is only a name and a preview.
Blender is Z up. North (engine -Z) is Blender +Y, and a thing that faces the viewer faces Blender -Y. One unit is a metre.
"""
import math
import os

import bmesh
import bpy
from mathutils import Vector

import roundglb

DEMO = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))), "IceThrone")
MESHES = os.path.join(DEMO, "assets/mesh")

# Preview only: base colour, roughness, transmission, emission strength, metalness.
LOOKS = {
    "Ice": ((0.16, 0.42, 0.72), 0.16, 0.35, 0.0, 0.0),
    "IceClear": ((0.45, 0.80, 1.00), 0.04, 0.90, 0.0, 0.0),
    "IceDark": ((0.035, 0.10, 0.22), 0.22, 0.10, 0.0, 0.0),
    "Frost": ((0.72, 0.86, 0.96), 0.75, 0.0, 0.0, 0.0),
    "Rune": ((0.25, 0.80, 1.00), 0.4, 0.0, 6.0, 0.0),
    "Violet": ((0.42, 0.25, 1.00), 0.3, 0.0, 3.0, 0.0),
    "Silver": ((0.70, 0.80, 0.92), 0.25, 0.0, 0.0, 1.0),
    "Marble": ((0.42, 0.52, 0.66), 0.35, 0.0, 0.0, 0.0),
    "Carpet": ((0.02, 0.09, 0.28), 0.95, 0.0, 0.0, 0.0),
    "Glass": ((0.10, 0.45, 0.50), 0.10, 0.6, 0.6, 0.0),
    "Skin": ((0.92, 0.78, 0.76), 0.5, 0.0, 0.0, 0.0),
    "Hair": ((0.86, 0.91, 1.00), 0.35, 0.0, 0.0, 0.0),
    "Dress": ((0.70, 0.84, 0.97), 0.55, 0.0, 0.0, 0.0),
    "Veil": ((0.75, 0.88, 1.00), 0.4, 0.6, 0.0, 0.0),
    "Gem": ((0.05, 0.22, 0.95), 0.03, 0.5, 0.4, 0.0),
    "GemPale": ((0.62, 0.86, 1.00), 0.03, 0.3, 0.3, 0.0),
    "Eyes": ((0.85, 0.90, 1.00), 0.08, 0.0, 0.0, 0.0),
    "Slab": ((0.12, 0.34, 0.62), 0.10, 0.15, 0.0, 0.0),
    "Deep": ((0.03, 0.30, 0.62), 0.20, 0.0, 0.9, 0.0),
    "Runner": ((0.02, 0.09, 0.28), 0.95, 0.0, 0.0, 0.0),
}


def reset():
    """An empty file in metres."""
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.context.scene.unit_settings.system = "METRIC"


def material(name):
    """The named material, made once. A name outside LOOKS gets a grey preview."""
    found = bpy.data.materials.get(name)
    if found:
        return found
    colour, rough, glass, glow, metal = LOOKS.get(name, ((0.5, 0.5, 0.5), 0.5, 0.0, 0.0, 0.0))
    made = bpy.data.materials.new(name)
    made.use_nodes = True
    node = next(n for n in made.node_tree.nodes if n.type == "BSDF_PRINCIPLED")
    node.inputs["Base Color"].default_value = (*colour, 1)
    node.inputs["Roughness"].default_value = rough
    node.inputs["Metallic"].default_value = metal
    node.inputs["Transmission Weight"].default_value = glass
    node.inputs["IOR"].default_value = 1.31
    node.inputs["Emission Color"].default_value = (*colour, 1)
    node.inputs["Emission Strength"].default_value = glow
    return made


def box_uv(obj, metres=1.0):
    """UVs that repeat every `metres`, projected along each face's main axis in world space."""
    mesh = obj.data
    layer = mesh.uv_layers.get("UVMap") or mesh.uv_layers.new(name="UVMap")
    turn = obj.matrix_world.to_3x3().inverted().transposed()
    for polygon in mesh.polygons:
        n = turn @ polygon.normal
        axis = max(range(3), key=lambda k: abs(n[k]))
        for loop in polygon.loop_indices:
            p = obj.matrix_world @ mesh.vertices[mesh.loops[loop].vertex_index].co
            u, v = ((p.y, p.z), (p.x, p.z), (p.x, p.y))[axis]
            layer.data[loop].uv = (u / metres, v / metres)


def _flatten(objects):
    """Copies with modifiers and transforms applied."""
    graph = bpy.context.evaluated_depsgraph_get()
    flat = []
    for obj in objects:
        if obj.type not in {"MESH", "CURVE", "SURFACE", "FONT", "META"}:
            continue
        mesh = bpy.data.meshes.new_from_object(obj.evaluated_get(graph), preserve_all_data_layers=True, depsgraph=graph)
        mesh.transform(obj.matrix_world)
        if obj.matrix_world.determinant() < 0:
            mesh.flip_normals()
        copy = bpy.data.objects.new(obj.name + "_flat", mesh)
        bpy.context.scene.collection.objects.link(copy)
        flat.append(copy)
    return flat


def export(asset, objects, pack="ice", budget=None):
    """Writes `<pack>/<asset>__<Material>.glb` for each material of the objects and prints its triangles.

    The asset's pivot is the world origin, so model it where it should stand on the ground at (0, 0, 0).
    """
    folder = os.path.join(MESHES, pack)
    os.makedirs(folder, exist_ok=True)
    for old in os.listdir(folder):
        if old.startswith(asset + "__") and old.endswith(".glb"):
            os.remove(os.path.join(folder, old))
    groups = {}
    flat = _flatten(objects)
    for obj in flat:
        names = [m.name if m else "Ice" for m in obj.data.materials] or ["Ice"]
        for index, name in enumerate(names):
            build = bmesh.new()
            build.from_mesh(obj.data)
            if len(names) > 1:
                bmesh.ops.delete(build, geom=[f for f in build.faces if f.material_index != index], context="FACES")
            if build.faces:
                part = bpy.data.meshes.new(f"{asset}__{name}")
                build.to_mesh(part)
                groups.setdefault(name, []).append(part)
            build.free()
    total = 0
    for name, meshes in sorted(groups.items()):
        parts = [bpy.data.objects.new(m.name, m) for m in meshes]
        bpy.ops.object.select_all(action="DESELECT")
        for part in parts:
            part.data.materials.clear()
            bpy.context.scene.collection.objects.link(part)
            part.select_set(True)
        bpy.context.view_layer.objects.active = parts[0]
        if len(parts) > 1:
            bpy.ops.object.join()
        whole = bpy.context.view_layer.objects.active
        whole.data.calc_loop_triangles()
        total += len(whole.data.loop_triangles)
        path = os.path.join(folder, f"{asset}__{name}.glb")
        bpy.ops.export_scene.gltf(
            filepath=path, export_format="GLB", use_selection=True, export_yup=True, export_apply=False,
            export_materials="NONE", export_animations=False, export_skins=False, export_morph=False,
        )
        roundglb.settle(path)
        print(f"ASSET {pack}/{asset} {name}: {len(whole.data.loop_triangles)} triangles, {os.path.getsize(path)} bytes")
        bpy.data.objects.remove(whole)
    for obj in flat:
        bpy.data.objects.remove(obj)
    if budget and total > budget:
        print(f"OVER BUDGET {asset}: {total} > {budget}")
    return total


def report(objects):
    """Prints open edges, edges with more than two faces and loose vertices of each mesh."""
    for obj in objects:
        if obj.type != "MESH":
            continue
        build = bmesh.new()
        build.from_mesh(obj.data)
        opened = sum(1 for e in build.edges if len(e.link_faces) == 1)
        crowded = sum(1 for e in build.edges if len(e.link_faces) > 2)
        loose = sum(1 for v in build.verts if not v.link_faces)
        build.free()
        print(f"MESH {obj.name}: open {opened}, crowded {crowded}, loose {loose}")


def preview(out, views=("three_quarter",), objects=None, size=640, samples=40, lens=50, night=True):
    """Renders the scene on the processor (Cycles, six threads) to `<out>-<view>.png`.

    A view is front, back, left, right, top, three_quarter or an (x, y, z) direction from the thing to the eye.
    """
    scene = bpy.context.scene
    scene.render.engine = "CYCLES"
    scene.cycles.device = "CPU"
    scene.cycles.samples = samples
    scene.cycles.use_denoising = True
    scene.render.threads_mode = "FIXED"
    scene.render.threads = 6
    scene.render.resolution_x = scene.render.resolution_y = size
    scene.view_settings.view_transform = "AgX"
    shown = [o for o in (objects or scene.objects) if o.type in {"MESH", "CURVE"} and not o.hide_render]
    corners = [o.matrix_world @ Vector(c) for o in shown for c in o.bound_box]
    low = Vector(min(c[k] for c in corners) for k in range(3))
    high = Vector(max(c[k] for c in corners) for k in range(3))
    middle, radius = (low + high) / 2, max((high - low).length / 2, 0.01)
    world = bpy.data.worlds.new("Preview")
    world.use_nodes = True
    back = next(n for n in world.node_tree.nodes if n.type == "BACKGROUND")
    back.inputs[0].default_value = (0.012, 0.03, 0.075, 1) if night else (0.5, 0.55, 0.6, 1)
    back.inputs[1].default_value = 1.0
    scene.world = world
    made = []
    for at, power, colour in (((-1.4, -1.6, 1.8), 60, (0.65, 0.85, 1)), ((1.8, -0.6, 0.6), 22, (0.35, 0.55, 1)), ((0.3, 1.8, 1.4), 70, (0.4, 0.9, 1))):
        light = bpy.data.lights.new("Preview", "AREA")
        light.energy, light.color, light.size = power * radius * radius, colour, radius
        lamp = bpy.data.objects.new("Preview", light)
        lamp.location = middle + Vector(at) * radius * 1.6
        lamp.rotation_euler = (middle - lamp.location).to_track_quat("-Z", "Y").to_euler()
        scene.collection.objects.link(lamp)
        made.append(lamp)
    camera = bpy.data.objects.new("Preview", bpy.data.cameras.new("Preview"))
    camera.data.lens = lens
    camera.data.clip_end = 5000
    scene.collection.objects.link(camera)
    made.append(camera)
    scene.camera = camera
    named = {"front": (0, -1, 0.08), "back": (0, 1, 0.08), "left": (-1, 0, 0.08), "right": (1, 0, 0.08), "top": (0, -0.001, 1), "three_quarter": (0.8, -1, 0.45)}
    os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
    for view in views:
        away = Vector(named[view] if isinstance(view, str) else view).normalized()
        camera.location = middle + away * radius / math.sin(camera.data.angle / 2) * 1.04
        camera.rotation_euler = (middle - camera.location).to_track_quat("-Z", "Y").to_euler()
        tag = view if isinstance(view, str) else "_".join(f"{v:g}" for v in view)
        scene.render.filepath = os.path.abspath(f"{out}-{tag}.png")
        bpy.ops.render.render(write_still=True)
        print("PREVIEW", scene.render.filepath)
    for obj in made:
        bpy.data.objects.remove(obj)
