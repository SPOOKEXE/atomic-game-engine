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
too. While the eye is nearer to a part than about its own size the mesh is drawn, whatever
distance was asked for, because the square has no right place there.

Worked out, a mesh changes over when it is no wider on the screen than 48 pixels
and than the square whose pixels are four for each triangle of its simplest level.
So a crate of 156 triangles waits until it is 25 pixels wide.

A part gets one by itself only when that saves a view 8,192 triangles, all parts
that share the look together. With a distance of its own it gets one regardless.

Studio's View menu has two switches under Viewport Diagnostics. `Tint Impostors`
colours everything that is drawn as one. `Draw All As Impostors` shows every mesh
that has one as it, from near, to look for faults.

## In mirrors and doorways

A mirror, a surface camera, a flat doorway and the pictures inside a wormhole's mouth
choose by the same rule, each with its own eye and its own pixels. So one tree may be a
mesh where you look at it and an impostor in a small mirror. They use the atlases the
camera uses. One that only a mirror wants is asked for and kept like any other, and until
it is there the mirror shows the simplest mesh.

These pictures light a thing where they draw it, impostors with the same code as plants.
What the plane of a mirror or a doorway cuts stays a mesh at any distance: an
impostor knows only the side that faces the eye, which is the side that is cut away.

A surface that shows only parts with some tag draws their meshes. A doorway to another
world is a view of its own and works as the camera does.

Rays never meet an impostor. A traced reflection shows parts as meshes and plants as
[Large views](RENDERING_PRESETS.md#large-views) says.

## Which meshes have none

- **Thin, open shapes**: a bare tree, a lattice tower, a cable. When an atlas is
  finished it is compared with its mesh from 16 directions it was not baked from.
  The atlas is thrown away, and the simplest mesh is drawn at every distance, when
  one of these is true:
  - Over all views, the two outlines share less than 0.85 of their joined area.
  - In any one view they share less than 0.78 of it.
  - Where both cover the picture, their colours are more than 0.05 apart, out of 1.

  A plant with coarser meshes has one more chance. Where its impostor would begin it is
  drawn with one of those, so that mesh is compared with the finest one the same way. The
  impostor is shown when it is no worse than that mesh in outline, worst view, shade and
  colour, and when the area it covers is no further from the finest mesh's, or within 0.15
  of it. A beech is such a plant: its simplest mesh shares 0.6 to 0.7 of its outline with the
  finest one, and its impostor 0.8 to 0.9, while it covers 1.10 to 1.13 times the area. A crown
  so airy that its impostor closes the gaps, 1.26 times against 1.13 of its simplest mesh,
  stays a mesh.

  Nobody lists such meshes, and a changed mesh is tried again. The debug log names
  the numbers of every mesh that was tried. A plant that is refused may still
  [cast its shade](#shade-alone) from its atlas.
- Meshes of fewer than 24 triangles, which cost no more than a square.
- Parts without any thickness on one side.
- Parts that glow, are transparent, are skinned or deformed, carry a surface of
  another view, a shader of their own, a surface effect or a playing sheet of
  pictures.

## Shade alone

In the sun's middle map a texel is about a metre, so a tree's shade there needs less
than its picture does. A plant whose impostor is refused keeps its atlas for those maps
when the shade is right:

- Over all views, no more than 0.15 of the mesh's shade is missing or lies elsewhere,
  counted in blocks of 4 by 4 pixels of the atlas.
- In any one view, no more than 0.3 of it.

The camera and the sun's near map draw its meshes as before. A birch is such a plant. A
bare tree misses the first limit. A board as thin as paper misses the second: from most
sides its shade is right, and from its edge it is a wall where there should be a line.

There is no property for it. `ImpostorDistance` at -1 switches it off with the rest. The
atlas is kept only while the middle or the far map draws the plant, and goes back 240
frames after they stop, or when the species no longer casts shadows. It has a place among
the same ones as the others, and leaves it when something that can be shown wants it.
Parts do not do this: a refused part casts its mesh or a coarse copy.

## How it is made

The first time something far wants one, the device draws the mesh from 256
directions into one set of three images, one to four rows of 16 views a frame. A mesh of more
than 62,500 triangles gets fewer views a frame, so that no frame draws over a million
triangles for it; one over a million draws one view a frame. No frame records more than 64
draws for a row either, unless one view alone takes more, or 256 for all of them. A view is 64
pixels wide. The directions are the points of a square folded into an octahedron,
so neighbours in the image are neighbours in angle and the whole sphere is covered.
The images hold colour, normal and depth, and roughness, metalness and how open a
place is to the sky.

How many rows a frame draws goes by how long frames last (`ImpostorPace`). It starts with one
and tries one more after every eight frames, as long as the middle one of the eight is no more
than a fifth longer than frames were with one row. A game that waits for its screen has time to
spare and soon draws four. Where the device is busy it stays at one.

The mesh is squeezed into a cube first and the square is looked into in the same
space, so one atlas serves every size and stretch. A tint is applied when it is
drawn.

Drawing finds the three views nearest to the eye's direction. Each says where its
surface is along the pixel's own line of sight, the answers are averaged into one
point, and that point is read in all three. The square writes the planes the mesh would
have written, so sun, lamps, fog, reflections, decals and picking treat both alike. A part's
impostor also writes the depth of its mesh, pixel by pixel. A plant's does not.

A pixel of a far crown holds many leaves, and the images keep only the mean of their
normals. One smooth leaf that faces the mean way would catch more of the sun than they do.
The mean of unit normals is shorter the more they differ, so a plant's impostor takes from
that length how much of the sun its leaves catch between them, and shines over a wider
angle. An impostor of a part does not.

Wood is darker than the leaves round it, so most of a pixel's light can be the leaves' where
half of the pixel is bark. A plant has no use for the image of roughness, which its species
sets, and keeps the light of its leaves there. That light is what the sun shines through.

A crown shades itself. Its mesh and its impostor both take the leaves for an even haze
(`CrownShade`), which is dark on the far side of the crown and light on the near one, but has
no shadow of one clump on the next. An impostor adds those from its own atlas: the view
nearest to the sun's direction already says how far out the first leaf on that side is, so
what lies far behind that leaf is darkened and the leaf itself is lightened. The two even out,
so the crown as a whole stays as bright as the haze makes it. It follows the sun by itself,
takes two reads a pixel and no memory. A species with `CrownShade` at 0 has none of it, and
neither do parts.

A picture under a dozen pixels wide is read from one of the three alone, five reads in place
of fifteen. Which one is drawn by lot from its place in the world, with their shares as the
odds, so when the eye goes round a wood its trees turn one at a time and not all at once.

A pixel of the atlas knows how much of it the mesh covers. It is drawn where that is half or
more, so an outline stands where the mesh's does. Twigs and needles thinner than a pixel cover
less than half of every one, and that rule alone took 15 to 40 % of a bare tree's area where
its impostor begins and two thirds of it at 8 pixels. So the check also measures how much area
goes missing at each size, and that much of what is thinner is drawn by lot, by how much of its
pixel it covers. A twig is then a dotted line, which it is of the mesh too, and the sun's maps
draw the same. A solid thing misses nothing and has no dots: the first 4 % do not count.

While a mesh and its impostor change over, for the last 12 % of the distance, both
are drawn and a pattern of pixels fades the impostor in.

An atlas belongs to what it shows and not to a name. The mesh is read first, 16,384 vertices
a frame, for a number that stands for its content. Two worlds that hold the same tree, and
two panels of Studio, share one atlas. A mesh that is streamed out and made again finds its
atlas again. Nothing is written to disk.

A finished row is packed into blocks of 4 by 4 pixels on the device (BC7), with all its
smaller levels, so an atlas is a quarter of the size its pixels are. SDL has no copy from a
buffer into a texture, so the blocks of the whole atlas are read back and uploaded once they
are all there. The check looks at the packed atlas, which is what will be shown. A device that
does not read BC7 keeps the pixels as they are and has a quarter of the atlases. The first
bake waits until the driver has compiled the packing shader, and no frame waits for it. The
other shaders of a part's impostor are compiled behind the frame as well.

A bake starts again when the mesh or the picture on one of its textures changes. After a
texture the old atlas stays in use until the new one is done; without blocks its views change
over a row at a time. After another mesh the simplest level is drawn until the new one is done,
and a mesh that changes all the time is left alone until it stands still. Textures that are still arriving hold a bake back.
Levels of a texture that stream in and out do not start one, with one exception: an atlas that
was made while a texture had less detail than 256 pixels is made once more when it has them.

What the check found is remembered for as long as the look is. An atlas that lost its place
and gets one again is drawn again, but not checked again. The comparison itself runs on a
worker thread, and the next atlas is drawn meanwhile.

### The depth of a plant

A plant's impostor lies on one plane: through the middle of its mesh, facing the eye
(`ProjectImpostorPlane` in `impostor-square.glsl`). Its corners carry that depth. So a trunk stands
where it stands, and woods hide each other and the ground in the right order, but what reaches into
a crown by less than its radius is all before it or all behind it. The far maps of the sun hold the
same kind of plane, facing the sun.

**No shader of a plant's impostor may write `gl_FragDepth`.** They did, and now and then a strip of
far trees came to stand before the near ones: right in place, size and colour, with a depth of a few
metres. On an RTX 4090 with driver 620.73.04, 40 seconds of the wood of the Planet demo showed it in
about four of ten runs. All that the engine handed to the draw was the same before and after. What
was stored were other numbers of the same shader, for 12 to 16 frames, and from two or three seconds
later on for good. It did not help to leave `depth_less` out, to work the depth out another way or
last, to fill every colour output, to set every variable, to take the branch between one view and
three out, or to have the pipeline made without optimisation. The cause was not found.

The pieces that a material scatters wrote a depth too and failed the same way: 7 of 31 runs of
ScatterStress, with more than 200,000 pixels at a wrong depth in each. They have a plane as well now
(`PlacePiece` in `fin-corner.glsl`), and 62 runs beside the old ones were clean. The test "no pixel
of a far plant or a scattered piece writes a depth" reads what the shaders compile to.

Shaders that still write one, and how often they were watched without a failure, 2,400 frames each:
a part's impostor (`part-impostor.frag`, 31 runs with impostors on half of the picture), the water
(`water-surface-main.glsl`, 31 runs) and the far woods of a planet (`terrain-woods.frag`, 20 runs).
That does not prove them safe. If one fails, give it a plane by its corners.

Whoever tries again needs forty runs of 2,400 frames at 60 a second beside as many of the old
shader. A few clean runs mean nothing: a form that had seven of them failed in two of the next six.

## What it costs

One atlas is 4 MiB of video memory, and there are at most 80 of them, 320 MiB. On a device
that does not read BC7 one is 16 MiB and there are at most 20. When all places are taken and
another mesh wants one, the atlas longest unused goes, if nothing asked for it in the last 8
frames. Every panel of Studio is a frame of its own, so what one panel leaves unused may be
on the next. When all of them are in use, the one that saves the fewest triangles leaves its
place to a mesh that would save more than four times as many, and otherwise the mesh without
a place keeps its simplest level.

A mesh that lost its place gets another in the same way if it was shown for 240 frames before
that, which is about when a bake has paid for itself. If it was shown for less, it first has to
be in view for 240 frames. So nothing is baked by turns when a camera spins among more looks
than there are places: some looks keep their atlas and the others stay meshes until the camera
rests.

What a view asks for and what it gets are gauges, which the MCP tool `metrics_read` reads:
`render.impostors.shown`, `.waiting` and `.held`. While the camera rests, `waiting` goes to 0 when
there is room for all of them. When it stays above 0, there is none, and that many looks stay meshes.

A planet asks for most where biomes meet, so a species has
[fewer individuals](VEGETATION.md#on-a-planet) there. With 64 places and six individuals of each, five
borders in the demo `Planet` asked for 58 to 132 looks, seen from 70 metres up at 1920 by 1080. With
80 places, fewer individuals and half of the species invented:

| Biomes in view | Looks before | Without a picture before | Looks now | Without one now |
|---|---|---|---|---|
| Boreal, Temperate, Temperate Rain Forest | 72 | 8 | 41 | 0 |
| Temperate, Temperate Rain, Dry Tropical, Rain Forest | 132 | 68 | 66 | 0 |
| Boreal and Temperate Forest, Meadow | 58 | 0 | 45 | 0 |
| Desert, Savanna, Dry Scrub | 77 | 13 | 35 | 0 |
| Temperate, Dry Tropical, Rain Forest | 131 | 67 | 56 | 0 |

Of 12,507 places on land drawn by lot from that planet's map, none has species within 1,600 metres that ask for more
than 80. The most crowded one, where six biomes meet, shows 72 looks and leaves none without a picture. With every
species invented one place comes to 82, and there the looks with the fewest trees stay meshes.

While something is baked, 30 MiB more are held (21 MiB without blocks), and given back 240
frames later.

Measured by `mono.engine/render/benchmarks/ImpostorCost.cpp`: `dev` preset with
the renderer optimised (`-O2`), RTX 4090, 1920 by 1080, on a machine busy with other
builds (load average 45). The same view is drawn without impostors and with them by turns, 180 frames each. Triangles
and draws are exact. Times are the median, and the worst frame in brackets.

| Camera view | without impostors | with them |
|---|---|---|
| **100,000 trees of one kind** | | |
| Triangles | 67,342,572 | 1,231,720 |
| Draws | 16 | 18 |
| Plants, GPU | 6.13 ms (6.16) | 0.73 ms (0.75) |
| The sun's near map, GPU | 0.28 ms (0.29) | 0.23 ms (0.24) |
| The sun's middle map, GPU | 2.99 ms (3.21) | 0.30 ms (0.32) |
| The sun's far map, GPU | 5.69 ms (5.71) | 0.11 ms (0.12) |
| All passes, GPU | 15.2 ms (15.8) | 1.5 ms (1.8) |
| Atlases, not packed | none | 16 MiB |
| **10,000 parts of 20 meshes** | | |
| Triangles | 6,681,564 | 335,450 |
| Draws | 71 | 84 |
| Camera passes, GPU | 2.23 ms (2.48) | 1.07 ms (2.54 at most) |
| Camera passes, CPU | 0.55 ms | 0.29 ms |
| The sun's middle map, GPU | 0.30 ms (0.33) | 0.35 ms (0.87) |
| The sun's far map, GPU | 0.09 ms (0.10) | 0.16 ms (0.38) |
| All passes, GPU | 3.13 ms (3.52) | 2.15 ms (4.49) |
| Atlases, not packed | none | 256 MiB |

The GPU's clock moves with its load. Compare the columns and not the numbers with other
pages. In the shadow maps of the second scene the meshes cast coarse copies of themselves,
which cost no more than impostors.

This was measured before atlases were packed, with 16 places. In the second scene 7,027 of the
parts were impostors, in 16 draws, and 4 of its 20 meshes had no place and stayed meshes, in
the shadow too.

**A mixed wood** of 42 meshes, which are seven kinds of tree with six individuals each: 100,000
trees on 2.5 km by 2.5 km, `dev` preset, RTX 4090, 1920 by 1080, on a machine busy with other
work. A program that is not kept drew it with 16 plain atlases and with packed ones by turns,
three times each. Times are the middle one of three medians over 100 frames, and triangles are
exact.

| | 16 plain atlases | 42 packed ones |
|---|---|---|
| Meshes with an impostor | 16 of 42 | 42 of 42 |
| Atlases | 256 MiB | 168 MiB |
| From above: triangles in the camera | 44,075,600 | 21,624,770 |
| From above: triangles in the middle and in the far map, each | 1,681,566 | 11,158 |
| From above: plants, GPU | 6.36 ms | 3.11 ms |
| From above: middle map, GPU | 0.25 ms | 0.05 ms |
| From above: far map, GPU | 0.19 ms | 0.03 ms |
| From above: all passes, GPU | 7.53 ms | 3.89 ms |
| Inside the wood: triangles in the camera | 39,566,072 | 33,141,728 |
| Inside the wood: triangles in the middle and in the far map, each | 4,132,950 | 27,060 |
| Inside the wood: plants, GPU | 5.26 ms | 4.17 ms |
| Inside the wood: middle map, GPU | 0.59 ms | 0.08 ms |
| Inside the wood: far map, GPU | 0.44 ms | 0.04 ms |
| Inside the wood: all passes, GPU | 7.84 ms | 5.43 ms |

The demo `MixedForest` shows 41 impostors where it had 16.

Packing costs a little of the picture. Over the shapes of `ImpostorPicture.cpp`, against the
same atlases not packed, the outline is 0.0004 worse on average and 0.004 at most, the colour
0.0007 and 0.0023, and what changes from frame to frame while an impostor turns, as a multiple
of what changes in its mesh, is 0.04 higher and 0.07 at most.

**Shade alone**, for 100,000 birches whose simplest mesh has 624 triangles. The camera
draws the same meshes in both columns, and the atlas is 15 MiB:

| | Meshes cast | Impostors cast |
|---|---|---|
| From above: middle map, GPU | 2.61 ms (3.60) | 0.51 ms (0.53) |
| From above: far map, GPU | 4.63 ms (4.68) | 0.12 ms (0.13) |
| From above: all passes, GPU | 13.4 ms (14.6) | 5.8 ms (6.7) |
| Inside the wood: middle map, GPU | 4.50 ms (5.40) | 0.90 ms (0.91) |
| Inside the wood: far map, GPU | 4.62 ms (4.65) | 0.12 ms (0.12) |
| Inside the wood: all passes, GPU | 12.7 ms (14.9) | 3.4 ms (5.8) |

**Until every plant has its impostor**, in two demos held at 60 frames a second, from the first
verdict to the last, on a machine busy with builds:

| | One row a frame, one after the other | Now |
|---|---|---|
| `VegetationClimates`, 71 looks | 30.1 s | 11.4 s |
| `MixedForest`, 44 looks | 19.1 s | 8.5 s |

An atlas takes about 8 frames there. A frame that draws four rows costs 1.3 ms on the GPU (3.6 at
worst) and 0.75 ms on the CPU. The numbers of the next two paragraphs and their table are from
before, when each frame drew one row and each bake waited for the last.

**One bake** of a tree with 8,986 triangles takes 25 frames, 109 ms when nothing waits
between them. A frame that bakes costs 0.35 ms more on the GPU (1.58 at worst) and 0.09 ms on
the CPU. The first bake after a start takes 31 to 35 frames, because the pipelines are made
behind it, and its longest frame was 9 to 13 ms on a busy machine. In the mixed wood a frame
that bakes takes 0.40 ms on the GPU where it took 0.20 ms.

**64 bakes one after the other**, for 70 crates that all look different:

| | At rest | While it bakes |
|---|---|---|
| Until all 64 places are filled | | 1,540 frames, 7.5 s at 240 a second |
| Impostors, GPU | | 0.35 ms (0.38) |
| All passes, GPU | 0.19 ms | 0.55 ms |
| Impostors, CPU | 0.11 to 0.16 ms | 0.26 ms (0.8) |
| Held in memory, at most | 256 MiB | 285 MiB |

The 0.8 ms is one frame in 23, in which the finished blocks are copied to their texture. The
others are drawn as their simplest mesh until their turn comes.

A mesh of a million triangles takes 293 frames of 0.25 ms on the GPU (0.32). When a frame
drew 16 views of any mesh it was 19 frames of 3.97 ms. Its two million vertices were read
first, 100,000 a frame. It is 16,384 a frame now, so such a mesh waits longer for its bake.

**From how many triangles it pays**, counted in the simplest level, with ten thousand on
the screen and the time of the camera passes on the GPU:

| Triangles | Where it changes over: mesh, impostor | Three times as far: mesh, impostor |
|---|---|---|
| 24 | 0.13 ms, 0.14 ms | 0.10 ms, 0.02 ms |
| 100 | 0.29 ms, 0.56 ms | 0.17 ms, 0.06 ms |
| 196 | 0.64 ms, 0.78 ms | 0.32 ms, 0.14 ms |
| 288 | 0.76 ms, 0.72 ms | 0.51 ms, 0.21 ms |
| 784 | 1.59 ms, 0.59 ms | 1.05 ms, 0.27 ms |
| 3,192 | 4.26 ms, 0.59 ms | 2.68 ms, 0.28 ms |

So an impostor pays at once from about 300 triangles. Below that the mesh is as cheap or
cheaper where they change over, by up to 0.03 ms a thousand, and the impostor is cheaper
further out. For a mesh that is already coarse the gain is small, and `-1` keeps the
place in memory for another.

## What is not there

- The light and dark between leaves is softer than the mesh's. At 48 pixels a
  leafy tree keeps about half of the contrast its mesh has inside a block of 4 by 4
  pixels, a plain ring 0.7 to 0.9 of it. Mixing three views is the smaller part of
  that: the nearest view alone brings half up to 0.57, but it lets a crate crawl 1.7
  times as much as its mesh when one turns past it. Giving that view more weight does
  the same, so the plain mix stays. These numbers are without `CrownShade`. With it a crown
  also throws [its own shadows](#how-it-is-made).
- Which pixels of a thin twig are drawn is chosen on the screen and not on the twig, so its dots
  change when it moves there. Those of the mesh do as well.
- A crown of needles keeps its area but not its lace: gaps inside it close, and the thinnest
  boughs on its outline go. Where the impostor begins that can look worse than a good simplest
  mesh does, and then `-1` keeps the mesh.
- The sun's near map and the shadows of lamps draw the mesh.
- A plant whose impostor is refused casts its simplest mesh into the sun's middle and far
  maps until its atlas is there, and always when even its shade would be wrong.
- A part casts its impostor into the sun's middle and far maps once the camera has an
  atlas for its look. Until then it casts its mesh, or a coarse copy of a heavy one.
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
[The plan](../system-plans/archive/impostors.md) has the reasons and what was tried.
