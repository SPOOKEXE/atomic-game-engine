"""Writes the scenes the importer suites read.

Run it with any Blender 5.x, giving the folder to write to:

    blender -b --factory-startup --python make_scenes.py -- OUTPUT_FOLDER

The FBX keeps the folder it was written to, so write to one that names nobody.

`rig-5.3.blend` holds a two joint strip with a shape key, a channel-packed
image, a mirrored collection instance of a concave face and a hidden object.
`strip-5.3.fbx` is Blender's own export of it, without the modifier that would
have baked the shape key away.
"""

import os
import sys

import bpy

out = sys.argv[sys.argv.index("--") + 1]
data = bpy.data
bpy.ops.wm.read_factory_settings(use_empty=True)
collection = bpy.context.collection

strip = data.meshes.new("Strip")
points = [(x, 0, z) for z in range(3) for x in (-0.5, 0.5)]
strip.from_pydata(points, [], [(0, 1, 3, 2), (2, 3, 5, 4)])
coordinates = strip.uv_layers.new(name="UVMap")
for polygon in strip.polygons:
    polygon.use_smooth = True
    for corner in polygon.loop_indices:
        place = strip.vertices[strip.loops[corner].vertex_index].co
        coordinates.data[corner].uv = (place.x + 0.5, place.z / 2)

skin = data.materials.new("Skin")
skin.use_nodes = True
tree = skin.node_tree
surface = next(node for node in tree.nodes if node.type == "BSDF_PRINCIPLED")
surface.inputs["Base Color"].default_value = (0.5, 0.25, 0.125, 1)
packed_path = os.path.join(out, "orm.png")
packed = data.images.new("orm", 2, 2)
packed.colorspace_settings.name = "Non-Color"
packed.pixels = [0, 0.5, 1, 1] * 4
packed.file_format = "PNG"
packed.filepath_raw = packed_path
packed.save()
packed = data.images.load(packed_path)
packed.pack()
packed.filepath = "//orm.png"
os.remove(packed_path)
picture = tree.nodes.new("ShaderNodeTexImage")
picture.image = packed
split = tree.nodes.new("ShaderNodeSeparateColor")
tree.links.new(picture.outputs[0], split.inputs[0])
tree.links.new(split.outputs["Green"], surface.inputs["Roughness"])
tree.links.new(split.outputs["Blue"], surface.inputs["Metallic"])
beside = data.images.new("nrm", 2, 2)
beside.source = "FILE"
beside.filepath_raw = "//maps\\nrm.png"
normal_picture = tree.nodes.new("ShaderNodeTexImage")
normal_picture.image = beside
normal_map = tree.nodes.new("ShaderNodeNormalMap")
tree.links.new(normal_picture.outputs[0], normal_map.inputs["Color"])
tree.links.new(normal_map.outputs[0], surface.inputs["Normal"])
surface.inputs["Emission Color"].default_value = (1, 0.5, 0, 1)
surface.inputs["Emission Strength"].default_value = 2
strip.materials.append(skin)
body = data.objects.new("Strip", strip)
collection.objects.link(body)

armature = data.armatures.new("Rig")
rig = data.objects.new("Rig", armature)
collection.objects.link(rig)
bpy.context.view_layer.objects.active = rig
bpy.ops.object.mode_set(mode="EDIT")
root = armature.edit_bones.new("Root")
root.head, root.tail = (0, 0, 0), (0, 0, 1)
tip = armature.edit_bones.new("Tip")
tip.head, tip.tail, tip.parent = (0, 0, 1), (0, 0, 2), root
bpy.ops.object.mode_set(mode="OBJECT")
for name, holds in (("Root", {0: 1, 1: 1, 2: 0.25, 3: 0.25}), ("Tip", {2: 0.75, 3: 0.75, 4: 1, 5: 1})):
    group = body.vertex_groups.new(name=name)
    for vertex, weight in holds.items():
        group.add([vertex], weight, "REPLACE")
body.modifiers.new("Armature", "ARMATURE").object = rig
body.parent = rig
body.shape_key_add(name="Basis")
bulge = body.shape_key_add(name="Bulge")
bulge.data[4].co.y = bulge.data[5].co.y = -1
bulge.value = 0.5

kit = data.collections.new("Kit")
ell = data.meshes.new("Ell")
ell.from_pydata([(0, 0, 0), (2, 0, 0), (2, 1, 0), (1, 1, 0), (1, 2, 0), (0, 2, 0)], [], [range(6)])
mirrored = data.objects.new("Ell", ell)
mirrored.scale = (-1, 1, 1)
kit.objects.link(mirrored)
instance = data.objects.new("KitInstance", None)
instance.instance_type = "COLLECTION"
instance.instance_collection = kit
instance.location = (5, 0, 0)
collection.objects.link(instance)
hidden = data.objects.new("Hidden", ell)
hidden.hide_render = True
collection.objects.link(hidden)
bpy.context.view_layer.update()

bpy.ops.preferences.addon_enable(module="io_scene_fbx")
bpy.ops.export_scene.fbx(filepath=os.path.join(out, "strip-5.3.fbx"), add_leaf_bones=False, bake_anim=False)
body.modifiers.new("Soften", "SUBSURF")
# Written as a library so the screens and brushes of a whole session stay out.
data.libraries.write(os.path.join(out, "rig-5.3.blend"), {bpy.context.scene}, compress=True)
