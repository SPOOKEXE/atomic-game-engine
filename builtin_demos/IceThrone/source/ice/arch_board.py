"""Stands exported pieces together under the room's own lights and renders them from a visitor's eye, to judge scale,
joints and style. Exports nothing. usage: blender.sh arch_board.py <board or asset,asset,...> [--size w:h] [--eye x,y,z] [--at x,y,z] [--tag name]
"""
import math
import os
import sys

import bpy
from mathutils import Matrix, Vector

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import icelib
from arch_lib import SHOTS

PACK = os.path.join(icelib.MESHES, "ice")
LOADED = {}


def place(asset, x=0.0, y=0.0, z=0.0, facing=0.0):
    """The exported meshes of an asset, linked again for every copy. `facing` turns it about the upright."""
    if asset not in LOADED:
        LOADED[asset] = []
        for name in sorted(os.listdir(PACK)):
            if name.startswith(asset + "__") and name.endswith(".glb"):
                before = set(bpy.data.objects)
                bpy.ops.import_scene.gltf(filepath=os.path.join(PACK, name))
                for obj in set(bpy.data.objects) - before:
                    if obj.type == "MESH":
                        mesh = obj.data
                        mesh.transform(obj.matrix_world)
                        mesh.materials.clear()
                        mesh.materials.append(icelib.material(name[:-4].split("__")[1]))
                        LOADED[asset].append(mesh)
                    bpy.data.objects.remove(obj)
    for mesh in LOADED[asset]:
        copy = bpy.data.objects.new(asset, mesh)
        copy.matrix_world = Matrix.Translation((x, y, z)) @ Matrix.Rotation(math.radians(facing), 4, "Z")
        bpy.context.scene.collection.objects.link(copy)


def lamp(x, y, z, watts, colour=(0.35, 0.75, 1.0), size=0.4):
    light = bpy.data.lights.new("Lamp", "POINT")
    light.energy, light.color, light.shadow_soft_size = watts, colour, size
    obj = bpy.data.objects.new("Lamp", light)
    obj.location = (x, y, z)
    bpy.context.scene.collection.objects.link(obj)


def floor(z, x=16, y0=-60, y1=40):
    mesh = bpy.data.meshes.new("Floor")
    mesh.from_pydata([(-x, y0, z), (x, y0, z), (x, y1, z), (-x, y1, z)], [], [(0, 1, 2, 3)])
    mesh.materials.append(icelib.material("Marble"))
    obj = bpy.data.objects.new("Floor", mesh)
    bpy.context.scene.collection.objects.link(obj)


def person(x, y, z=0.0):
    """1.8 m of grey, for scale."""
    bpy.ops.mesh.primitive_cylinder_add(radius=0.22, depth=1.5, location=(x, y, z + 0.75))
    bpy.ops.mesh.primitive_uv_sphere_add(radius=0.15, location=(x, y, z + 1.65))


VIOLET = (0.5, 0.25, 1.0)


def throne_room():
    """The south half of the throne room, seen from the medallion. North is +Y; the door wall is at y -19."""
    floor(0)
    for k in range(5):
        y = -15.25 + 5.5 * k
        place("vault-throne", 0, y)
        for side in (-1, 1):
            place("wall-window" if k in (0, 1, 2, 3) else "wall-bay", 15 * side, y, 0, -90 * side)
            place("pillar", 14.2 * side, y - 2.75, 0, 60 * k)
            place("sconce", 14.6 * side, y - 1.7, 2.2, -90 * side)
            lamp(13.2 * side, y, 4.5, 260, (0.25, 0.8, 0.9), 0.8)
    place("doorway", 0, -19, 0, 0)
    place("door-left", -3, -19.7, 0, -100)
    place("door-right", 3, -19.7, 0, 100)
    place("gable-throne", 0, -18.1, 0, 180)
    for side in (-1, 1):
        for x in (8.75, 14.25):
            place("wall-bay", x * side, -18.0, 0, 180)
        for y in (-6, 0, 6):
            place("pillar-short", 10.5 * side, y)
            lamp(10.5 * side, y, 1.8, 60)
        place("brazier", 3.2 * side, 4)
        lamp(3.2 * side, 4, 1.8, 90, VIOLET)
    place("chandelier", 0, 0, 17.4)
    lamp(0, 0, 13.4, 1500, (0.55, 0.8, 1.0), 1.5)
    lamp(0, -30, 5, 1200)
    person(1.5, -10)


def hall():
    """The nave from its south end towards the doorway."""
    floor(-3.2, 14, -96)
    floor(0, 14, -28, -19)
    for k in range(9):
        y = -24 - 8 * k
        place("vault-hall", 0, y, -3.2)
        for side in (-1, 1):
            place("wall-door-side" if k == 2 else "wall-hall", 14 * side, y, -3.2, -90 * side)
            place("pillar-hall", 11 * side, y - 4, -3.2, 60 * k)
            lamp(12.4 * side, y, 1.5, 160)
    place("doorway", 0, -19)
    place("door-left", -3, -19.7, 0, -100)
    place("door-right", 3, -19.7, 0, 100)
    place("gable-hall", 0, -19.9, -3.2)
    for side in (-1, 1):
        place("wall-hall", 10 * side, -20, 0)
        place("newel", 2.35 * side, -56.6, -3.2)
        place("banner", 9.7 * side, -52, 2)
        place("balustrade", 3.7 * side, -52, -1.6)
    place("stair-hall", 0, -28, 0)
    place("stair-hall", 0, -52, -1.6)
    for y in (-30, -46, -62, -78):
        lamp(0, y, 8, 700, (0.5, 0.75, 1.0), 1.5)
    lamp(0, -10, 6, 2500)
    person(1.4, -60, -3.2)


def threshold():
    """The doorway from the hall, close."""
    floor(0)
    place("doorway", 0, -19)
    place("door-left", -3, -19.7, 0, -100)
    place("door-right", 3, -19.7, 0, 100)
    place("gable-hall", 0, -19.9, -3.2)
    for side in (-1, 1):
        place("wall-hall", 10 * side, -20, 0)
        place("pillar-hall", 11 * side, -23.5, 0)
        lamp(5.5 * side, -25, 4, 260)
        lamp(3.2 * side, -10, 3, 200, VIOLET)
    lamp(0, -8, 6, 1500)
    lamp(0, -29, 9, 500, (0.6, 0.8, 1.0), 1.5)
    person(1.2, -21.5)


def closed():
    """The leaves shut, from the hall."""
    floor(0)
    place("doorway", 0, -19)
    place("door-left", -3, -19.7)
    place("door-right", 3, -19.7)
    for side in (-1, 1):
        lamp(4.5 * side, -25, 3, 260)
    lamp(0, -28, 9, 600, (0.6, 0.8, 1.0), 1.5)
    person(4.8, -21.5)


VIEWS = {"throne_room": ((2.5, 9, 2.6), (0, -19, 6.0), 24), "hall": ((0.8, -84, -0.6), (0, -40, 3.0), 26),
         "threshold": ((3.4, -30, 2.2), (-0.4, -19, 5.0), 24), "small": ((37, -44, 14), (37, 0, 4), 24), "closed": ((-1.5, -31, 1.8), (0, -19, 5.8), 26)}


def line_up(*names, gap=6.0, lit=False):
    """Pieces side by side, for the check of face directions, or lit for a look at a few."""
    def make():
        x = 0.0
        for name in names:
            place(name, x + 3.0, 0, 6 if name in ("chandelier", "icicle-row-a", "icicle-row-b") else 0)
            x += gap
        if lit:
            floor(-0.5 if names[0].startswith("floor") else 0)
            for along in (0.0, 0.5, 1.0):
                lamp(3 + (x - gap) * along, -7, 6, 900, (0.6, 0.8, 1.0), 1.0)
    return make


def show_backs():
    """Paints every face that is seen from behind red: the engine does not draw those."""
    for material in bpy.data.materials:
        material.use_nodes = True
        tree = material.node_tree
        tree.nodes.clear()
        out, mix = tree.nodes.new("ShaderNodeOutputMaterial"), tree.nodes.new("ShaderNodeMixShader")
        good, bad, side = tree.nodes.new("ShaderNodeBsdfDiffuse"), tree.nodes.new("ShaderNodeEmission"), tree.nodes.new("ShaderNodeNewGeometry")
        bad.inputs[0].default_value = (1, 0, 0, 1)
        tree.links.new(side.outputs["Backfacing"], mix.inputs[0])
        tree.links.new(good.outputs[0], mix.inputs[1])
        tree.links.new(bad.outputs[0], mix.inputs[2])
        tree.links.new(mix.outputs[0], out.inputs[0])


SMALL = line_up("pillar-short", "brazier", "sconce", "newel", "balustrade-stair-hall", "banner", "stair-side", "stair-hall", "plinth", "cornice", "icicle-row-b", "chandelier", "buttress")


def main():
    words = sys.argv[sys.argv.index("--") + 1:]
    board = words.pop(0)
    names = board.split(",")
    single = board not in VIEWS
    eye, at, lens = ((3, -14, 1.8), (3, 0, 5.5), 24) if single else VIEWS[board]
    if single:
        board = names[0]
    size, tag, samples, gap = (960, 720), "", 48, 6.0
    while words:
        word, value = words.pop(0), words.pop(0)
        numbers = [float(v) for v in value.replace(":", ",").split(",")] if word != "--tag" else []
        if word == "--size":
            size = [int(v) for v in numbers]
        elif word == "--eye":
            eye = numbers
        elif word == "--at":
            at = numbers
        elif word == "--lens":
            lens = numbers[0]
        elif word == "--samples":
            samples = int(numbers[0])
        elif word == "--gap":
            gap = numbers[0]
        elif word == "--tag":
            tag = "-" + value
    icelib.reset()
    boards = {"throne_room": throne_room, "hall": hall, "threshold": threshold, "closed": closed, "small": SMALL}
    (line_up(*names, gap=gap, lit=True) if single else boards[board])()
    if tag == "-backs":
        show_backs()
    scene = bpy.context.scene
    scene.render.engine = "CYCLES"
    scene.cycles.device = "CPU"
    scene.cycles.samples, scene.cycles.use_denoising = samples, True
    scene.cycles.max_bounces, scene.cycles.transmission_bounces = 6, 4
    scene.render.threads_mode, scene.render.threads = "FIXED", 6
    scene.render.resolution_x, scene.render.resolution_y = size
    scene.view_settings.view_transform = "AgX"
    world = bpy.data.worlds.new("Board")
    world.use_nodes = True
    back = next(n for n in world.node_tree.nodes if n.type == "BACKGROUND")
    back.inputs[0].default_value = (0.02, 0.05, 0.12, 1)
    scene.world = world
    camera = bpy.data.objects.new("Eye", bpy.data.cameras.new("Eye"))
    camera.data.lens, camera.data.clip_end = lens, 500
    camera.location = eye
    camera.rotation_euler = (Vector(at) - Vector(eye)).to_track_quat("-Z", "Y").to_euler()
    scene.collection.objects.link(camera)
    scene.camera = camera
    scene.render.filepath = f"{SHOTS}board-{board}{tag}.png"
    bpy.ops.render.render(write_still=True)
    print("BOARD", scene.render.filepath)


main()
