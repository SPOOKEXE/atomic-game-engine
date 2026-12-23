# Project an image graph onto a mesh

An image graph can lay a picture over a mesh and write the result in the mesh's own UV layout. The
output is an ordinary texture, so any material slot can use it. Two nodes do the work:

- `image.mesh_map` bakes what the graph needs to know about the surface.
- `image.project` reads those maps and places the picture.

## Bake maps from a mesh

`mesh` is the `ContentId` of an `EditableMesh`, such as `editable-mesh://42`. `map` selects what is
written:

| `map` | Result |
|---|---|
| `position` | Object-space position. `minimum..maximum` on each axis becomes red, green and blue. |
| `normal` | Object-space normal, encoded as 0.5 + 0.5n. |
| `curvature` | How much the surface bends, in inverse mesh units, over `minimum..maximum`. Edges that stick out read above the middle, hollows below it. A ball of radius r reads 1 / r. |
| `occlusion` | The open share of the hemisphere over each pixel. `samples` rays are cast, each `distance` long; 0 has no limit. |
| `id` | One flat colour for each connected piece of the mesh, in the padding too. The first 600 pieces all differ. |
| `visible` | White where a straight line from the eye (`eye_x`, `eye_y`, `eye_z`) reaches the front of the surface. |

Pixels that no triangle covers are transparent. `padding` grows the covered edge outwards by that
many pixels, at most 16, which hides seams when the texture is filtered or its mips are read. `tile_u` and
`tile_v` select a UDIM tile.

Vertices at the same place count as one for curvature and pieces, so UV seams and hard edges do not
split the surface.

Set the graph to `wide` precision before you project. Eight bits hold 256 positions on each axis, which
shows as steps.

## Place the picture

`image.project` takes the picture, the position map and, optionally, the normal map. `minimum` and
`maximum` must equal the values on the position map. `centre_*` and `rotate_*` place the projector.
The projector looks along its own -Z axis, with +X to the right and +Y up.

| `shape` | Placement | `size_x`, `size_y` |
|---|---|---|
| `planar` | Straight through, like a slide. | Mesh units covered by one picture. |
| `box` | From all six sides, mixed by the normal (triplanar). Needs the Normal input. `sharpness` sets how fast one side gives way to the next. | Mesh units covered by one picture. |
| `cylinder` | Wrapped round the Y axis. The middle of the picture is at +Z. | Turns, and mesh units downwards. |
| `sphere` | Wrapped round the centre. | Turns, and half turns from pole to pole. |
| `camera` | Through a pinhole at the centre, with a vertical `field_of_view`. | Proportions of the picture, such as 16 and 9. |

To project by UV, store the UVs in an attribute channel, read them with `image.mesh_attribute` and use
`image.lookup`.

`facing` is the smallest cosine between the normal and the way back to the projector that still takes
the picture. 0 keeps a decal off surfaces that face away. -1, the default, lets it through. Any other
value needs the Normal input.

`wrap` is `transparent` by default, so a decal ends at its edge. Use `repeat` for a tiling material.

A camera also paints surfaces hidden behind others. Bake a `visible` map with the eye at the camera's
centre and use it as the Mask of the `image.blend` that adds the projection.

## Example

This script puts a decal on the front of a crate and publishes it as the crate's colour map:

```lua
local graph = NodeGraph.Graph.newImage()
graph:SetPrecision("wide")
local position = graph:AddNode("image.mesh_map", {
	mesh = mesh.ContentId, map = "position", width = 512, height = 512, minimum = -2, maximum = 2,
})
local normal = graph:AddNode("image.mesh_map", {
	mesh = mesh.ContentId, map = "normal", width = 512, height = 512,
})
local picture = graph:AddNode("image.source", { path = decal.ContentId })
local base = graph:AddNode("image.solid", { width = 512, height = 512 })
local laid = graph:AddNode("image.project", {
	shape = "planar", minimum = -2, maximum = 2, size_x = 1.5, size_y = 1.5, facing = 0.3,
})
graph:Link(picture, "Image", laid, "Image")
graph:Link(position, "Image", laid, "Position")
graph:Link(normal, "Image", laid, "Normal")
local painted = graph:AddNode("image.blend")
graph:Link(base, "Image", painted, "Background")
graph:Link(laid, "Image", painted, "Foreground")
graph:SetOutput("ColorMap", painted)

local live = Instance.new("ImageGraph")
live.InstanceKey = "crate-decal"
live.Parent = workspace
graph:CommitTo(live)
material.ColorMap = live:GetImage("ColorMap")
```

`mesh` is an `EditableMesh`, `decal` an `EditableImage` and `material` the `Material` the crate wears.

To write the result into an `EditableImage` once, instead of keeping a live graph, read it on the CPU:

```lua
local pixels, width, height = graph:ReadImage("ColorMap")
image:Resize(width, height)
image:FromBuffer(pixels)
material.ColorMap = image.ContentId
```

## CPU and GPU

Mesh maps are always baked on the CPU, away from the frame for tiles over 512 by 512, and uploaded
once for each revision of the mesh. Position maps of a wide graph upload with 32 bits a channel, so a
GPU projection reads the same 16-bit positions as the CPU. Every other step runs on either. The two
agree within 2 / 255 on each channel, except on single pixels where a limit such as `facing` falls
between two of them; the test allows 8 such pixels in 4096.

One occlusion or visibility map casts at most 64 Mi rays, for example 1024 by 1024 pixels at 64
samples. A larger request is refused by name.

## Normal maps and curves

`image.normal_blend` lays a detail normal map over a base one. It turns the detail with the base
instead of adding the two, so a bump keeps its shape on a slope. The method is reoriented normal
mapping by Colin Barré-Brisebois and Stephen Hill
([Blending in Detail](https://blog.selfshadow.com/publications/blending-in-detail/), 2012).

`image.curves` changes values through a smooth curve. The curve is a monotone cubic
([Fritsch and Carlson, 1980](https://doi.org/10.1137/0717021)), so it never leaves the range
between two neighbouring points.

To see what a tone node has to work with, select `image.levels` or `image.curves` in the Image Composer
and press `Measure input`. It draws the red, green and blue histograms of the node's input. `Fit levels`
sets `input_minimum` and `input_maximum` to the measured range, and ignores the darkest and brightest
thousandth of the pixels.
