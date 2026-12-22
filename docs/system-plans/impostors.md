# Impostors plan

**Status: proposed, nothing built.** Checked against `9df30c8b0` and lane world's draft of 2026-12-23 04:10.
The draft was read, not run. Every number is marked measured, published, calculated or target.

## Goal

A far mesh is drawn as one flat square that looks, lights and casts a shadow like the mesh. Forests and
towns then stay full to the horizon, and walking towards one shows no jump. Any static mesh can use it, and
an author who has turned automatic LOD on has nothing more to do.

## What the talk shows

"Imposter Syndrome", Thomas Murphy, BCON26. Times are in the captions.

| Stated | Where |
|---|---|
| Six pictures: front, back, left, right, top, bottom. At most three planes show at once | 6:24 to 7:02 |
| The planes are sorted in the shader. One atlas, one draw, one texture sample | 6:00 to 7:00 |
| Rays cast at the mesh guess each plane's depth, and an author can move a plane by hand | 9:39, 15:10, 17:50 |
| Two more planes give correct shadows and reflections. Before that they were wrong | 10:54 to 12:00 |
| Emission, ambient occlusion, a slice option, tiles sized to the object, many impostors joined in one mesh | 10:04 to 13:20 |
| "Instant Imposters", an atlas of many angles, is fantastic for large scenes and forests | 8:01 |
| It steps between angles, and large or close objects drift with the camera | 8:25 to 9:26 |

Deduced, not stated:

- The word "octahedral" is not in the captions or on the frames looked at. The atlas at 6:32 and 8:32 shows many
  angles in a grid. Whether that grid is octahedral cannot be told from it.
- The speaker blames the drift on orthographic capture. His own six pictures are orthographic too (20:55). The
  real difference is that his shader meets the line of sight with planes in space, and the other one shows a
  finished picture. An octahedral impostor that follows each pixel's own line of sight, as the draft does,
  removes most of the drift. It cannot show a surface that no picture recorded.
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

Memory is calculated: views x 64 x 64 pixels x 12 bytes x 1.332 for five mip levels. The 12 bytes are three
RGBA8 images. Half: 144 x 4,096 x 12 x 1.332 = 9.4 million bytes. Reads count the draft's three images: 15 is
one depth step and 33 is four. The real talk uses larger tiles, so its cards cost more than this row.

Angle from a random view to the nearest tile, calculated over 4,000 directions:

| Grid | Mean | Worst |
|---|---|---|
| Half, 12 x 12 | 5.5 degrees | 12.1 degrees |
| Whole, 12 x 12 | 7.3 degrees | 14.1 degrees |
| Whole, 16 x 16 | 5.3 degrees | 10.3 degrees |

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
- No automatic choice by measured error is needed at run time, because there is only one mode. The error
  measure is for tests and for the Studio view.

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
| D9 | Mirrors, local shadows, motion vectors, real object ids, packed meshes | whole draft |
| D10 | Files. Every start bakes again | by design |

## Design

**Rule: an impostor writes the same surface data as its mesh, at the depth of the real surface, and never decides
light.** Everything after the G-buffer then works without knowing.

### Where it sits

It is the last step of the ladder in `mono.engine/scene/include/engine/scene/lod/LevelOfDetail.hpp`, after the
four mesh levels. It does not use up a mesh level. An authored `Billboard` texture wins over it and works as today.

An impostor is chosen when both are true:

1. The coarsest loaded mesh level has fewer pixels a triangle than its target, four by default.
2. The mesh's sphere is no wider on screen than a tile, 64 pixels.

Example (calculated): 10,000 triangles leave 1,250 at level three. Times four is 5,000 pixels, a 71 pixel square, so
the 64 pixel limit decides. An authored distance replaces both tests. Size comes from the projection, not the
distance, so zoom and orthographic cameras are right. With no atlas yet, the coarsest mesh stays.

- **Plants** keep the draft's path: `foliage-cull.comp` files them on the GPU. It picks by distance times a lens factor,
  which has no meaning for an orthographic camera, so it needs the size test too.
- **Parts** are chosen on the CPU in `ViewRecordingPack.cpp`, in the loop that builds their LOD today. That loop
  records an indirect draw for every cluster of every level of every part. A part shown as an impostor skips
  all of it and joins one list for its atlas page. `DrawSlots` in `RenderInstances.cpp` steps over it in every pass.

### Bake

- **When:** the first time a view wants it. On the GPU, one row of tiles a frame, one mesh at a time.
- **How:** the material's own G-buffer shader draws each tile, with a flat camera in the vertex stage. A small pass then
  packs the planes into the atlas. This replaces the draft's own material code (D2) and brings normal maps, PBR, packed
  meshes and authored surfaces with it. It is unproved, see U4.
- **Box space:** the bake squeezes the mesh's box into a cube, and the draw does its search in the same space. Straight
  lines stay straight under a stretch, so any size, uneven scale or rotation shares one atlas. This solves D3 and gives
  a tall pine a full tile. Normals go back through the inverse scale.
- **Key:** mesh name, owner and revision, the material's names and values, the cut-off, and the atlas version. Textures
  count by content revision, not by pointer. A tint that only multiplies is applied at draw time and stays out.
- **Invalid when** any of these changes. The old atlas stays in use until the new one is whole.
- **Stored** in memory only. A disk cache waits until stage 5 shows start-up needs one.
- **Refused, keeps its meshes:** skinned, deformed and per-frame edited meshes, transparent materials, mirrors and portal
  panes, and surfaces that read time. Moving and turning rigid parts are fine.

### Atlas

Pages are 2D array textures of eight layers, one mesh a layer, all 768 x 768. The page is bound once, so a draw covers
every impostor on it. Tiles do not vary in size, because box space already fills them and one size needs no
packer. Mips are made in the scratch image and copied: SDL's mip call redoes every layer of an array.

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
| Local shadows | Square faces the lamp. Nearer than three radii, use the mesh | `local-shadows` |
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
| Parts' draw | node `impostors` (new) after `foliage` in `engine.geometry`, backend `ImpostorNodes.cpp` (new) |
| Plants' draw | stays in the `foliage` node, same look-up |
| Choice for parts | `ViewRecordingPack.cpp`, with the rule as a free function beside `SelectLevel` so a test can reach it |
| Frame documents | `PipelineLibrary.cpp`, `PipelineUpgrade.cpp`, the golden frame |

The node records nothing and allocates nothing when no impostor is on screen.

### Memory

Default budget 256 MiB, which holds 28 atlases of 8.99 MiB (calculated). The draft's limit of 64 would be 575 MiB at 12
bytes. When full, the atlas unseen longest goes, never one used this frame, and its meshes return. An evicted atlas is not
baked again for two seconds, so a full budget cannot bake every frame. Ways to fit more, in order: 8 x 8 views
(4.0 MiB, calculated) if stage 1 allows, then block compression (3 bytes, 2.25 MiB). The texture table stores no
block-compressed format today, so that is real work.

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
| R1 | Popping | Stage 1 turn test, stage 2 walk | Later start or longer fade |
| R2 | Texture mip streaming bakes too often | Count bakes while walking | Bake from a pinned mip |
| R3 | A close camera, or a zoom, on an impostor | The 64 pixel limit | Mesh, always |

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

All are targets. 0.92 and 0.06 are what one open implementation holds its solid test model to, and its shrub scored 0.72 to
0.80 [4].

**Cost.** `just gpu-impostor-bench` (new): 100,000 trees at 1920 x 1080, `bench` preset, RTX 4090, quiet machine. It draws
the field three times: coarsest mesh, impostor with three views, impostor with one. Targets: camera pass at most 1.0 ms, and
at most half the coarsest mesh. For scale: 180,000 trees took 10.6 ms on a GTX 580 at 1024 x 768 (published, [3]).

## Stages

GPU tests run as `just render-check "[impostor]"`. Captures go to `.cache/v028-rendering/shots/world/`.

| # | Build | Test and capture | Pass |
|---|---|---|---|
| 1 | The draft's look-up on five meshes, no lights. Per-view step against shared point. 8, 12 and 16 views | Picture sweep. Sheet of mesh, impostor, difference. Turn strip | One way passes the picture table at 64 and 32 px. **If none does, stop and tell the user** |
| 2 | Plants in the lit frame: fade, lean depth, sun shadow, tight sphere | Walk from 200 m to 10 m. Sun at 10 and 60 degrees. Bench | Brightness row holds, bench targets met, no frame in the walk changes over 1.5 times the all-mesh walk |
| 3 | Parts: the ladder rule, `impostors` node, box space, ids | A field of turned, unevenly scaled parts, with and without | Picture table holds. 10,000 parts of 20 meshes in at most 3 impostor draws. Ids equal the mesh's |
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

## Decisions for you

| # | Question | Recommended | If not |
|---|---|---|---|
| 1 | Six-view cards as a second way of drawing? | No. Octahedral only, with stage 8 as the boxy test. The roadmap line then needs a small edit | About one more stage, and a second shader to keep in every pass above |
| 2 | On by default? | Yes, but only where automatic LOD is already on. Those worlds will look slightly different far away | A separate switch, off, and most worlds never use it |
| 3 | Bake on the player's machine, no files? | Yes. No downloads and nothing goes stale | Ship atlases, about 9 MiB each before compression |
| 4 | 256 MiB of video memory at most? | Yes, about 28 different far meshes | 128 MiB holds 14, 512 MiB holds 56 |

## Sources

Opened 2026-12-23:

1. Epic, [Impostor Baker plugin](https://dev.epicgames.com/documentation/en-us/unreal-engine/impostor-baker-plugin-in-unreal-engine).
2. [DUS Imposter Research](https://github.com/caoboyeehaw/DUS-Imposter-Research), MIT. One author's numbers, 1080p with 4x MSAA.
3. Bruneton and Neyret, [Real-time Realistic Rendering and Lighting of Forests](https://maverick.inria.fr/Publications/2011/BN11a/article.pdf), sections 5 and 9.
4. [Pull request 14, DarrellBest-Org/godot](https://github.com/DarrellBest-Org/godot/pull/14). One contributor's numbers, RTX 3080.

Also read: [arycama](https://arycama.github.io/2024/10/05/Imposters.html) (unfinished article),
[wojtekpil, Godot](https://github.com/wojtekpil/Godot-Octahedral-Impostors) (MIT),
[agargaro, three.js](https://github.com/agargaro/octahedral-impostor) (MIT),
[UNIGINE](https://developer.unigine.com/en/docs/latest/editor2/tools/impostors_creator/). No code is copied from any of them.

Ryan Brucks' article at https://www.shaderbits.com/blog/octahedral-impostors opens with its title but no text, and so do
two archived copies. It is not used as evidence. His [ImpostorBaker](https://github.com/ictusbrucks/ImpostorBaker) shows no licence,
so do not take code from it.
