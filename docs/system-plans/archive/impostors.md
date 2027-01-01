# Impostors plan

**Status: decided and built.** The questions at the end were answered on 2026-12-23, and
[Impostors](../../engine/IMPOSTORS.md) says how it works and what it costs. This page keeps the reasons. Where the two differ,
the guide is right, and "What was built" lists the differences. Numbers below are marked measured, published,
calculated or target.

## Goal

A far mesh is drawn as one flat square that looks, lights and casts a shadow like the mesh. Forests and
towns then stay full to the horizon, and walking towards one shows no jump. Any static mesh can use it, and
an author who has turned automatic LOD on has nothing more to do.

## What the talk shows

"Imposter Syndrome", Thomas Murphy, BCON26. Times are in the captions.

| Stated | Where |
|---|---|
| Six pictures, front to bottom. The shader sorts the planes, at most three show, and it reads the atlas once | 6:00 to 7:02 |
| Rays cast at the mesh guess each plane's depth, and an author can move a plane by hand | 9:39, 15:10, 17:50 |
| Two more planes give correct shadows and reflections. Before that they were wrong | 10:54 to 12:00 |
| Emission, ambient occlusion, a slice option, tiles sized to the object, many impostors joined in one mesh | 10:04 to 13:20 |
| "Instant Imposters", an atlas of many angles, is fantastic for large scenes and forests | 8:01 |
| It steps between angles, and large or close objects drift with the camera | 8:25 to 9:26 |

Deduced, not stated:

- The word "octahedral" is not in the captions or on the frames looked at. The atlas at 6:32 and 8:32 shows a grid of
  many angles. Whether that grid is octahedral cannot be told from it.
- The speaker blames the drift on orthographic capture, but his own six pictures are orthographic too (20:55). The real
  difference is that his shader meets the line of sight with planes in space. An octahedral impostor that follows each
  pixel's own line of sight, as the draft does, should remove most of the drift. It cannot show an unrecorded surface.
- One sample cannot show a second plane through a hole in the first. Cut-out shapes need up to three.

## What octahedral impostors are

The mesh is drawn from a grid of directions around it. Unfolding an octahedron into a square decides which
direction each tile holds, so neighbouring tiles are neighbouring angles. A pixel finds the three nearest tiles,
follows its line of sight to the depth each one recorded, and blends them. Half a sphere serves things that
stand on the ground. A whole sphere serves things also seen from below.

Epic uses the upper half with 12 by 12 views for the trees in Fortnite when Nanite is off (published, [1]).

| | Views | Memory for one asset | Reads a pixel | Best for | Fails at |
|---|---|---|---|---|---|
| Plain billboard | 1 | 64 KiB | 3 | specks | any turn, any view from above |
| Six-view cards | 6 | 384 KiB | 3, or 9 with holes | crates, cabinets, walls | crowns, round and slanted shapes |
| Octahedral, half | 12 x 12 | 8.99 MiB | 15 to 33 | plants, houses | views from below, close up |
| Octahedral, whole | 16 x 16 | 15.98 MiB | 15 to 33 | anything that floats or turns | memory, close up |

Memory is calculated: views x 64 x 64 pixels x 12 bytes (three RGBA8 images) x 1.332 for five mip levels. Half: 144 x
4,096 x 12 x 1.332 = 9.4 million bytes. At 128 pixel tiles the six cards are 1.50 MiB. Reads count three images: 15 is one
depth step, 33 is four. A whole sphere needs 16 x 16 to match half at 12 x 12: the nearest tile is 5.3 degrees away on
average and 10.3 at worst, against 5.5 and 12.1. Whole at 12 x 12 gives 7.3 and 14.1 for 8.99 MiB (all calculated).

## Recommendation

**Build octahedral impostors only. Do not build a six-view shader.**

- Six-view cards replace a box with a few flat pictures. A 12-triangle box with a baked colour and normal
  texture gives the same picture, and this engine already draws, shades, shadows and reflects meshes. So if
  boxy props need help, bake that box as a LOD mesh. Stage 8 tests it and can be dropped.
- A simple crate never needs an impostor. The rule below keeps 12 triangles until the crate covers 48 pixels.
- Impostors start late. One published test scored a tree against its full mesh: a lighter mesh with the same
  leaves got 99.6 % at 100 m, the best impostor 87.2 % [2]. It also found four times the texels gained only one
  or two points, and that past about 300 m one view looked as good as three. Its cost for 1,024 trees was
  5.3 ms for 12 x 12 views with a three-view blend, and 1.9 ms for a smaller 8 x 8 atlas read as one
  view. Our numbers will differ, but the order is clear: meshes near, impostors far.
- With one mode there is nothing to choose at run time. The error measure is for tests and the Studio view.

## What the draft has and lacks

In lane world's `.cache/draft/foliage/`: 12 x 12 views of 64 pixels, half or whole sphere, a bake on the GPU with
4 x 4 samples a pixel, coverage-weighted mips, a three-view blend, one to four depth steps, real depth output, a flat
eye for the sun, a dithered fade, and lean in the wind. The plan keeps all of this.

| # | Lacks | Seen in |
|---|---|---|
| D1 | Anything but plants: only `FoliageDevice` asks for an atlas | `FoliageDevice.cpp` |
| D2 | PBR: one roughness for the species, no metalness, normal map or emission in the bake | `impostor-bake.frag` |
| D3 | Uneven scale on an instance. Each stretch needs its own bake | `ImpostorSubject::Stretch` |
| D4 | Lean in the depth it writes. The square moves with the wind, the depth stays behind | `foliage-impostor.glsl` |
| D5 | A tight fit. The sphere goes round the box's corners, so a ball fills a third of the area it could (calculated) | `ImpostorLibrary::Bake` |
| D6 | A stable cache key. It holds texture pointers, so mip streaming may bake again and again (deduced) | `ImpostorLibrary::Find` |
| D7 | A shared atlas. Each mesh has its own images, so each mesh is a draw | `ImpostorAtlas` |
| D8 | A bake spread over frames. One mesh is 144 draws a material in one frame | `ImpostorLibrary::Bake` |
| D9 | Mirrors, local shadows, motion vectors, real object ids, packed meshes, files on disk | whole draft |

## Design

**Rule: an impostor writes the same surface data as its mesh, at the depth of the real surface, and never decides
light.** Everything after the G-buffer then works without knowing.

### Where it sits

It is the last step of the ladder in `mono.engine/scene/include/engine/scene/lod/LevelOfDetail.hpp`, after the
four mesh levels. It does not use up a mesh level. An authored `Billboard` texture wins over it and works as today.

An impostor is chosen when both are true:

1. The coarsest loaded mesh level has fewer pixels a triangle than its target, four by default.
2. The mesh's sphere is no wider on screen than 48 pixels. A tile has 64, but leafy crowns look too soft that large.

Example (calculated): 10,000 triangles leave 1,250 at level three. Times four is 5,000 pixels, a 71 pixel square, so
the 48 pixel limit decides. An authored distance replaces both tests. Size comes from the projection, not the
distance, so zoom and orthographic cameras are right. With no atlas yet, the coarsest mesh stays.

- **Plants** keep the draft's path: `foliage-cull.comp` files them on the GPU. It picks by distance times a lens factor,
  which has no meaning for an orthographic camera, so it needs the size test too.
- **Parts** are chosen on the CPU in `ViewRecordingPack.cpp`, in the loop that builds their LOD today. That loop
  records an indirect draw for every cluster of every level of every part. A part shown as an impostor skips
  all of it and joins one list for its atlas page. `DrawSlots` in `RenderInstances.cpp` steps over it in every pass.

### Bake

- **When:** the first time a view wants it. On the GPU, one mesh at a time. A frame draws one row of tiles or a
  million triangles, whichever is less, but at least one tile.
- **How:** the material's own G-buffer shader draws each tile, with a flat camera in the vertex stage. A small pass then
  packs the planes into the atlas. This replaces the draft's own material code (D2) and brings normal maps, PBR, packed
  meshes and authored surfaces with it. It is unproved, see U4.
- **Box space:** the bake squeezes the mesh's box into a cube, and the draw does its search in the same space. Straight
  lines stay straight under a stretch, so any size, uneven scale or rotation shares one atlas. This solves D3 and gives
  a tall pine a full tile. Normals go back through the inverse scale. A nearly flat mesh would squeeze the angles too
  far, so the squeeze is capped, at 8 to 1 to begin with (guess, stage 3 checks it).
- **Key:** mesh name, owner and revision, the material's names and values, the cut-off, and the atlas version. Textures
  count by content revision, not by pointer. A tint that only multiplies is applied at draw time and stays out.
- **Invalid when** any of these changes. The old atlas stays in use until the new one is whole.
- **Stored** in memory only. A disk cache waits until stage 5 shows start-up needs one.
- **Refused, keeps its meshes:** skinned, deformed and per-frame edited meshes, transparent materials, mirrors and portal
  panes, and surfaces that read time. Moving and turning rigid parts are fine.

### Atlas

Pages are 2D array textures of four layers, one mesh a layer, 768 x 768 a layer: 36 MiB a page (calculated). A draw covers
every impostor on its page. One tile size needs no packer, and box space already fills the tiles. Whole spheres start at
12 x 12 too, and U2 decides if all go to 16 x 16. Meshes that glow get their own pages. Mips are made in the scratch image
and copied, because SDL's mip call redoes every layer of an array.

| Image | R | G | B | A |
|---|---|---|---|---|
| Colour, sRGB | albedo / 2 | albedo / 2 | albedo / 2 | coverage |
| Surface | normal x | normal y | normal z | height |
| Traits | roughness | metalness, or light let through | ambient occlusion | share that takes the plant's tint |
| Glow, only if the mesh emits | emission | emission | emission | strength |

All are weighted by coverage, as in the draft. Glow adds 4 bytes a pixel, 3 MiB an asset (calculated).

### Shader steps

1. Move the eye, or the flat direction, into box space.
2. Pick three tiles from the direction to the centre, so the whole square agrees.
3. Follow this pixel's own line of sight. Its angle differs from the centre's by up to 2.9 degrees at ten diameters and
   9.6 at three (calculated). This is the perspective the talk found missing.
4. Find the surface. The draft steps each view alone and blends three answers. Bruneton and Neyret report ghosts from
   plain blending of depth views, and remove them by averaging the three depths into **one shared point** and
   stepping again, twice [3]. Try both in stage 1 and keep one.
5. Read colour, surface and traits at that point. Below a size found in stage 1, use the nearest view alone.
6. Raise coverage with the mip level, so crowns do not thin with distance.
7. Write the G-buffer planes and the depth, with the wind's lean added to the point first (D4).

### Lighting and the rest of the frame

| Part | What happens | File or node |
|---|---|---|
| Sun, local lights, ambient, fog, SSAO, screen reflections | Nothing special. They read the planes and the depth | existing nodes |
| Self shadow | The point is looked up in the sun's map like any other | `deferred-lighting` |
| Sun shadow | Square faces the sun, flat eye. If it shadows itself, push depth back by the recorded thickness of a texel | `ShadowNodes.cpp` |
| Local shadows | Square faces the lamp. Nearer than three radii (first guess), use the mesh | `local-shadows` |
| Mirrors, portals, doorway pictures | Tiles picked for that picture's own eye, lit in a forward shader with the shared surface shading | `surface-capture` |
| Ray and path tracing | Rays meet a LOD mesh, never the square. Lane trace owns it | `RayScene.cpp` |
| Temporal upscaler | Camera motion comes from depth, so still impostors are right. A moved part draws its point through last frame's place | `velocity`, in lane trace |
| Picking, highlight, captures | Real object, semantic and part ids. A selected or highlighted part shows its mesh. Mesh UV is zero | `impostors` (new) |
| Orthographic | One flat direction for the whole square, as the sun already does | shared shader |
| Fade | Dither from mesh to square over 12 % of the distance, as plants do. The fade follows size alone, so standing on the edge cannot flicker | both paths |
| Wind | The square leans as the crown leans. Leaf flutter is lost | `foliage-impostor.vert` |

### Files

| What | Where |
|---|---|
| Atlas pages, bake, budget | `mono.engine/render/src/impostor/ImpostorLibrary.cpp` (new), moved out of `foliage/` |
| Look-up shared by all | `mono.engine/resources/shaders/impostor-common.glsl` (new), `impostor-look.glsl` (new) |
| Parts' draw | node `impostors` (new) after `foliage` in `engine.geometry`, backend `ImpostorNodes.cpp` (new). Also `PipelineLibrary.cpp`, `PipelineUpgrade.cpp`, the golden frame |
| Plants' draw | stays in the `foliage` node, same look-up |
| Choice for parts | `ViewRecordingPack.cpp`, with the rule as a free function beside `SelectLevel` so a test can reach it |

The node records nothing and allocates nothing when no impostor is on screen.

### Memory

Default budget 256 MiB: seven pages, 28 meshes, 252 MiB (calculated). The draft's limit of 64 would be 575 MiB at 12 bytes.
When full, the atlas unseen longest goes, never one used this frame, and its meshes return. An evicted atlas waits two
seconds (first guess) before it may bake again. To fit more: 8 x 8 views (4.0 MiB, calculated) if stage 1 allows, then block
compression (3 bytes a pixel, 2.25 MiB). The texture table stores no block-compressed format today, so that is real work.

## Script and Studio

One property, on `Folder`, `Model` and parts beside the other `AutoLod` ones: `AutoLodImpostorDistance` (new). Zero works
it out, minus one never, more than zero is metres. It is the rule `FoliageSpecies.ImpostorDistance` already has in lane
world. Views, tile size and channels are not properties.

Studio gets one view on a selected mesh: mesh, impostor and difference side by side, turned together, with the error numbers
below, the atlas, and its bytes. The viewport gets a switch that draws all impostors now, and one that tints them.

## Unknowns and risks

| # | Question or risk | Probe | If it goes badly |
|---|---|---|---|
| U1 | Do three views ghost, and does one shared point fix it? | Stage 1, both ways | Nearest view with a dithered step |
| U2 | Are 8 x 8 views enough? Does whole need 16 x 16? | Stage 1 sweep | One size, 16 x 16, 16 assets in the budget |
| U3 | Thin branches vanish where views disagree, and crowns thin in mips | Covered area at four sizes | Raise coverage by level, then lower the cut |
| U4 | Can the G-buffer shaders draw a tile with only a new vertex stage? | Stage 4, one normal-mapped part | Keep the draft's bake shader and add maps to it |
| U5 | Does the square shadow itself at low sun? | Stage 2, sun at 10 degrees | Store a back depth, one more channel |
| U6 | How many different far meshes does a real scene hold? | Count in the island demo | Compression moves up |
| R2 | Texture mip streaming bakes too often | Count bakes while walking | Bake from a pinned mip |

Published trouble to expect: one open tree impostor was brighter than its mesh in sunlight, mean 76 against 57 of 255,
because it had no canopy shadow on itself [4]. Ours reads the sun's map, so stage 2 measures brightness.

## How it is measured

**Picture.** `ImpostorPicture.cpp` (new) draws mesh and impostor from the same eye and compares them, reusing
`RenderImageComparison.hpp`. Directions fall between the baked ones: 16 around, at -60, -20, 0, 20, 50 and 85 degrees.
The sphere is 64, 32, 16 and 8 pixels wide. Lens 70 degrees, plus one orthographic pass. Meshes are built in the
test: a leafy tree, a bare tree, a lattice tower, a ring, a crate.

| Measure | Solid shapes | Trees |
|---|---|---|
| Overlap of the two outlines at 64 and 32 px (shared area over joined area) | at least 0.92 | at least 0.75 |
| Mean colour error, 0 to 1, over 4 x 4 blocks | at most 0.06 | at most 0.06 |
| Covered area, and mean brightness, against the mesh, all sizes | 0.95 to 1.05 | 0.90 to 1.10 |
| Turn test, half a degree a frame: impostor's change over the mesh's change | at most 1.5 | at most 1.5 |

All are targets. One open implementation holds its solid model to 0.92 and 0.06, and its shrub scored 0.72 to 0.80 [4].

**Cost.** A suite of `just bench` (new): 100,000 trees at 1920 x 1080, `bench` preset, RTX 4090, quiet machine. It draws
the field three times: coarsest mesh, impostor with three views, impostor with one. Targets: camera pass at most 1.0 ms, and
at most half the coarsest mesh.

## Stages

GPU tests run as `just render-check "[impostor]"`. Captures go to `.cache/v028-rendering/shots/world/`.

| # | Build | Test and capture | Pass |
|---|---|---|---|
| 1 | The draft's look-up on five meshes, no lights. Per-view step against shared point. 8, 12 and 16 views | Picture sweep. Sheet of mesh, impostor, difference. Turn strip | One way passes the picture table at 64 and 32 px. **If none does, stop and tell the user** |
| 2 | Plants in the lit frame: fade, lean depth, sun shadow, tight sphere | Walk from 200 m to 10 m. Sun at 10 and 60 degrees. Bench | Brightness row holds, bench targets met, no frame in the walk changes over 1.5 times the all-mesh walk |
| 3 | Parts: the ladder rule, `impostors` node, box space, ids | A field of turned, unevenly scaled parts, with and without | Picture table holds. 10,000 parts of 20 meshes in at most 5 impostor draws a view. Ids equal the mesh's |
| 4 | Bake through the G-buffer shaders, PBR and glow | Rough metal, normal map, glowing sign, packed mesh | Lit colour error at most 0.06 for each. The draft's bake shader is deleted |
| 5 | Pages, budget, eviction, keys, a row a frame | 60 meshes in a 256 MiB budget, camera turning | Never over budget, no holes, bake at most 1 ms GPU a frame, no bakes once still |
| 6 | Mirrors, portals, local shadows, motion, orthographic | Tree in a mirror and through a portal, a lamp beside it, a part moving under the upscaler | Mirror picture meets the table. Motion error at most 0.5 px at the centre |
| 7 | The property, Studio view, saving, bindings, demo stop, docs page | Studio capture, save and load | A person finds a bad impostor in the view without help. Old files without automatic LOD draw the same pixels |
| 8 | **Droppable.** Boxy props: a baked 12-triangle box as a LOD mesh | Crate, cabinet, generator at 64 to 256 px, against today's level three | Kept only if its error is half of level three's or its cost is, with the other no worse |

Stage 1 comes first because looks can end the whole plan. Stages 4 and 5 may swap.

## Not doing

Skinned or animated impostors, baked sunlight, a second atlas size, cards an author adjusts by hand, and any change to
collision, replication or the server. HLOD cells stay merged meshes, as lane world decided. A cell mesh may use an
impostor when it is small enough on screen, like any other mesh.

## Decided

Answered by the user on 2026-12-23.

| # | Question | Answer |
|---|---|---|
| 1 | Thin, open shapes that failed stage 1, a bare tree and a lattice tower? | They have no impostor and keep their simplest mesh. A measurement when the atlas is baked decides, not a name or a list |
| 2 | Six-view cards as a second way of drawing? | No. Octahedral only |
| 3 | On by default? | Yes, wherever automatic LOD is on |
| 4 | Bake on the player's machine, no files? | Yes. Nothing is written and nothing is shipped |
| 5 | Video memory? | 256 MiB at most: 16 far meshes at 16 MiB each. When it is full the one longest unused goes, and its mesh is drawn as its simplest level |

Stage 1 chose 16 by 16 views over the whole sphere with 64 pixel tiles, and one point shared by three views.

## What was built

| Planned | Built | Why |
|---|---|---|
| Pages of four meshes, 12 x 12 views each | One set of images a mesh, 16 x 16 views | Stage 1 needed 16 x 16, and 64 meshes are at most 64 draws |
| 16 meshes at 16 MiB each | 64 at 4 MiB each, packed into BC7 on the device. 16 as before where it cannot read that | A mixed wood has some 42 meshes, and those without an atlas stayed coarse meshes. Half a sphere of 12 x 12 views would have been 28 meshes and no view from below |
| Refusal by kind of mesh only | Also by picture: the finished atlas is compared with the mesh from 16 directions between the baked ones, over all of them and in the worst one | Answer 1. The average alone let the lattice tower through |
| Chosen in `ViewRecordingPack.cpp` | Chosen in `PartImpostors::Select`, when the camera's rows are put in order | The row leaves the camera's list once, and every other pass keeps it |
| Two more steps towards the shared point | One | The picture is as good, for a third less GPU time |
| Any mesh past its size | Also only if the view saves 8,192 triangles, unless an author gave a distance | An atlas for three crates is a waste |
| Parts' shadows, mirrors and pictures from the square | The sun's middle and far maps, mirrors, doorways and mouths draw the square, by the camera's rule for sizes. The near map and the lamps' draw the mesh | The far map holds the whole world. The other lists are short and the mesh is always there |
| Glow in a fourth image | A part that glows keeps its mesh | It would cost every other impostor a third more memory |
| Studio panel with mesh, impostor and difference side by side | Two switches in the viewport, one that tints impostors and one that draws everything as one. The differences are measured by `ImpostorPicture.cpp` | The bake already refuses what looks wrong |
| Stage 8, a baked box for boxy props | Not built | Answer 2, and a crate passes as it is |

## Sources

Opened 2026-12-23. No code is copied from any of them.

1. Epic, [Impostor Baker plugin](https://dev.epicgames.com/documentation/en-us/unreal-engine/impostor-baker-plugin-in-unreal-engine).
2. [DUS Imposter Research](https://github.com/caoboyeehaw/DUS-Imposter-Research), MIT. One author's numbers, 1080p with 4x MSAA.
3. Bruneton and Neyret, [Real-time Realistic Rendering and Lighting of Forests](https://maverick.inria.fr/Publications/2011/BN11a/article.pdf), sections 5 and 9.
4. [Pull request 14, DarrellBest-Org/godot](https://github.com/DarrellBest-Org/godot/pull/14). One contributor's numbers, RTX 3080.

Ryan Brucks' article at https://www.shaderbits.com/blog/octahedral-impostors opens with its title but no text, and so do
two archived copies. It is not used as evidence. His [ImpostorBaker](https://github.com/ictusbrucks/ImpostorBaker) shows no licence,
so do not take code from it.
