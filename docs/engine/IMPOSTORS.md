# Impostors

An impostor is one flat square that looks, lights and turns like the mesh it
stands for. A mesh far away is drawn as it once its simplest level would still
have more triangles than its size on the screen is worth. It is the last step of
the LOD ladder, after the four meshes.

It works for the plants of a `FoliageField` and for every part with a static mesh,
at any size, turn, stretch and tint, seen from any side.

## Using it

There is nothing to bake, save or ship.

| What | When it ends in an impostor | Property |
|---|---|---|
| A plant | Always, past the last mesh of its species | `FoliageSpecies.ImpostorDistance` |
| A part | Where automatic LOD is on for it | `AutoLodImpostorDistance`, on parts, models and folders |

Both properties are read the same way. 0 works the distance out, a number above it
is metres, and -1 never does it. A distance on a part works without automatic LOD
too.

Worked out, a mesh changes over when it is no wider on the screen than 64 pixels
and than the square whose pixels are four for each triangle of its simplest level.
So a crate of 156 triangles waits until it is 25 pixels wide.

A part gets one by itself only when that saves a view 8,192 triangles, all parts
that share the look together. With a distance of its own it gets one regardless.

Studio's View menu has two switches under Viewport Diagnostics. `Tint Impostors`
colours everything that is drawn as one. `Draw All As Impostors` shows every mesh
that has one as it, from near, to look for faults.

## Which meshes have none

- **Thin, open shapes**: a bare tree, a lattice tower, a cable. When an atlas is
  finished it is compared with its mesh from 16 directions it was not baked from.
  The atlas is thrown away, and the simplest mesh is drawn at every distance, when
  one of these is true:
  - Over all views, the two outlines share less than 0.85 of their joined area.
  - In any one view they share less than 0.78 of it.
  - Where both cover the picture, their colours are more than 0.05 apart, out of 1.

  Nobody lists such meshes, and a changed mesh is tried again. The debug log names
  the three numbers of every mesh that was tried.
- Meshes of fewer than 24 triangles, which cost no more than a square.
- Parts that glow, are transparent, are skinned or deformed, carry a surface of
  another view, a shader of their own, a surface effect or a playing sheet of
  pictures.

## How it is made

The first time something far wants one, the device draws the mesh from 256
directions into one set of three images, one row of 16 views a frame. A view is 64
pixels wide. The directions are the points of a square folded into an octahedron,
so neighbours in the image are neighbours in angle and the whole sphere is covered.
The images hold colour, normal and depth, and roughness, metalness and how open a
place is to the sky.

The mesh is squeezed into a cube first and the square is looked into in the same
space, so one atlas serves every size and stretch. A tint is applied when it is
drawn.

Drawing finds the three views nearest to the eye's direction. Each says where its
surface is along the pixel's own line of sight, the answers are averaged into one
point, and that point is read in all three. The square writes the planes and the
depth the mesh would have, so sun, lamps, fog, reflections, decals and picking treat
both alike.

While a mesh and its impostor change over, for the last 12 % of the distance, both
are drawn and a pattern of pixels fades the impostor in.

A bake starts again when the mesh or one of its textures changes. After a texture the
old atlas stays in use and its views change over a row at a time. After another mesh the
simplest level is drawn until the new one is done. Textures that are still arriving hold it
back.

## What it costs

One atlas is 16 MiB of video memory, and there are at most 16 of them. When a
seventeenth is wanted the one longest unused goes, but never one the frame draws,
so a mesh without a place keeps its simplest level. While something is baked, 21
MiB more are held, and given back 240 frames later.

Measured by `mono.engine/render/tests/impostor/ImpostorCost.cpp`: `dev` preset, RTX
4090, 1920 by 1080, on a machine busy with other builds (load average 50 to 70).
Triangles and draws are exact, times are not. Each row compares two runs with the
GPU at the same clock.

| | without impostors | with them |
|---|---|---|
| 100,000 trees, camera pass, GPU | 6.18 ms | 0.67 ms |
| 100,000 trees, sun shadow, GPU | 5.75 ms | 0.31 ms |
| 10,000 parts of 20 meshes, triangles | 6,681,564 | 322,014 |
| 10,000 parts, camera passes, GPU at a low clock | 6.3 ms | 2.7 ms |
| 10,000 parts, camera passes, GPU at a high clock | 0.64 ms | 0.34 ms |
| 10,000 parts, camera passes, CPU | 4.5 ms | 1.6 ms |

In the second scene 7,029 of the parts are impostors, in 16 draws, with 255 MiB of
atlases. Only 16 of its 20 meshes can have an atlas at a time, so the others stay
meshes.

## What is not there

- Shadows of parts, mirrors, doorways and the pictures inside a wormhole's mouth
  draw the mesh. Plants cast their impostor into the far sun map and their mesh
  into the near one.
- Leaves do not flutter in an impostor. The plant still leans.
- A pipeline without the `impostors` node, and one whose scene pass is the
  `forward` node, draws meshes only.
- Anything the mesh does not show from outside, such as a room seen through a
  window, flattens onto the nearest surface.

## From C++

`scene/lod/LevelOfDetail.hpp` has the rule: `ImpostorPixels`, `ImpostorDistance`
and `ImpostorShare`. In the renderer `ImpostorLibrary` bakes, checks and holds
atlases for anyone who can draw a mesh, `PartImpostors` chooses the parts and
`FoliageDevice` the plants.
[The plan](../system-plans/impostors.md) has the reasons and what was tried.
