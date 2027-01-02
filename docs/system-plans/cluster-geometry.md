# Cluster geometry plan

**Status: proposed for v0.30.** Branch: new. Checked against `c98f7164b` on 2026-12-31. Nothing here is built.
Keeps the rules and owners of [light features](light-features.md) and [video features](video-features.md).

`[M]` measured here, `[C]` read in code, `[W]` from a page or video, `[G]` target or guess. The ball is a rough stone of radius 1
made by a probe, built with meshoptimizer 1.3 on one thread of a busy Ryzen 9 9900X, seen at 60 degrees and 1440 lines.

## Goal

A mesh of up to 48 million triangles is drawn with about as many triangles as it covers pixels. No change of level is seen. Only the pieces a view needs
are in memory, for things that stand, move and bend.

Light gains real edges where a normal map only shades, shadows of the same shape, and coarse forms for rays with a known error.

Uses: a scanned cliff of 10 million triangles (a `.glb` of about 0.3 GB), a hall of a hundred such stones, an armoured animal of a million that walks.

| | small | busy | huge | past it |
|---|---|---|---|---|
| dense things in the world, triangles in distinct meshes | 100, 10 M | 5,000, 100 M | 100,000, 300 M | |
| cut and cull, **all views together**, GPU `[G]` | 0.3 ms | 0.5 ms | 0.8 ms | error rises, counted |
| draw into the G-buffer, GPU `[G]` | 0.8 ms | 2.0 ms | 2.5 ms | the same. Maps and mirrors pay from their own passes |
| CPU a frame `[G]` | 0.05 ms | 0.10 ms | 0.15 ms | |
| pages in memory | 200 MB, all | 512 MiB pool | 512 MiB pool | parents are shown |
| beside the pool | 1 MB | 10 MB | 38 MB | |
| on disk, 14.3 B a source triangle `[M]` | 143 MB | 1.4 GB | 4.3 GB | |
| sent a frame, still / flying | 0 / 8 MiB at most | 0 / 8 MiB | 0 / 8 MiB | the rest waits a frame |

At 2560 by 1440 on the machine of the light features. Nanite's demo takes about 2.5 ms for cull and raster of 25 million triangles near 1400 lines ([talk](https://advances.realtimerendering.com/s2021/Karis_Nanite_SIGGRAPH_Advances_2021_final.pdf)) `[W]`.

**Error (E1).** The views are `IceThrone` (the queen's dress has 106,136 triangles), `Courtyard`, and `DenseHall` (new). Today's error against `reference-trace`
is **not measured**: S1 does that, with `RaytraceMaxTriangles` raised so that the reference is not thinned. Wanted `[G]`:
at rest, root mean square between the cut at 1 px and the finest mesh at most 0.5 % of white. In a slow flight 99.9 % of the pixels of every frame are within 4 of 255 of it.

## The hole

| today | so |
|---|---|
| 4 levels at most, one for a whole part, switched in one frame, the coarsest an eighth by default (K3) | too coarse near, too fine far, a pop. The largest mesh a file holds, 5,592,405 triangles, never goes below 699,050. Our 10 M ball at 160 radii needs 150, on 191 pixels `[M]` |
| pieces of all 4 levels are written and sent every frame, 68 B each (K4) | that mesh has 163,840 pieces: 11.1 MB a frame for each part, camera still or not |
| a mesh is whole in memory or absent, 36 B a triangle on the card and 36 B again in the host copy | with its levels 67.5 B on the card. Clusters with **all** levels: 19 to 20.4 B `[M]` |
| levels come from edge length with no error known, rays and the sun map make coarse copies of their own (K5 to K7) | no error they share |

**For and against.** Decision 19 of [the architecture](../CODE_ARCH.md) says "no virtualized geometry", unless our own content contradicts it. For: the
[card scene](card-scene.md) counts 211 million triangles in view in its busy land, where one a pixel is 7.6. Against: plain levels cure most of that, and of 1,159 model files
in our demos the largest has 145,800 triangles, 48 have 16,384 or more `[M]`. So S1 measures first and may end the plan. The 11.1 MB a frame go either way: card scene's CS4 stops that cost, and S2 deletes the pieces.

## Decisions for you

| # | question | recommended | if not |
|---|---|---|---|
| D1 | reopen decision 19? | yes, if S1 passes. You then change that row | S2 alone: levels with a known error, one simplifier, old pieces gone |
| D2 | who gets clusters? | imports of 16,384 triangles or more, when cooked anew. Worlds of today keep their picture (E4) | on for all: every demo is judged again |
| D3 | take in meshoptimizer 1.3 (MIT, C++, CMake)? | yes, before S1: a submodule at the tag, linked by its bench alone, from S2 privately by `assets` | partition, simplifier and bounds are written and proven here |
| D4 | what is the dense scene? | `DenseHall`: stones carved by a cook recipe with a seed. Nothing large in git | scans from outside: better proof, needs licences |
| D5 | what do collision and scripts see of a mesh too large for a mesh file? | a stand-in, a cut of at most 65,536 triangles, its error in the report | such a mesh is refused, as today |

Assumed, say if wrong: clusters are picture only. Collision reads the base mesh as today, and the server never loads clusters.

## Known

Paths are in `mono.engine`.

| # | part | where | gives | must change |
|---|---|---|---|---|
| K1 | mesh table | `render/include/engine/render/resources/MeshTable.hpp:286`, `MeshTable.hpp:292` | one buffer pair, at most 16 M vertices and 64 M indices, host copy kept | dense meshes leave it |
| K2 | pieces of 64 triangles in file order, with a box, none for bending or morphing meshes | `render/src/resources/MeshTable.cpp:72`, `MeshTable.cpp:104` | culling inside a mesh | goes |
| K3 | levels | `scene/include/engine/scene/lod/LevelOfDetail.hpp:70`, `AutoLodEnabled` | see above | small meshes only |
| K4 | choice on the card | `render/src/resources/LodSelection.hpp:236`, `resources/shaders/lod-select.comp` | tests the view only. It reads **no depth**, though the module's guide says it does | goes |
| K5 | simplifier | `assets/src/MeshDecimate.cpp`, used by `assetc`, `AutomaticMeshLod.cpp`, `ProxyMesh.cpp` | 1 M to 0.5 M in 4.9 s, to 0.125 M in 10.7 s of CPU `[M]` | S8 |
| K6 | rays | `render/src/raytrace/RayMesh.cpp:151`, `render/src/raytrace/RayScene.cpp:656` | corners merged on a grid, from host vertices. Bending meshes whole. At most 1,048,576 triangles | takes a cut |
| K7 | sun map | `render/src/nodes/CasterShapes.cpp` | own coarse casters | asks for a cut |
| K8 | hidden things | `render/src/RenderOcclusion.cpp` | off by default: in two demos it doubled `gbuffer` and saved nothing (module guide) | card scene owns it |
| K9 | G-buffer | `render/src/nodes/GeometryNodes.cpp:611` | all 8 colour targets in use | |
| K10 | mesh file | `assets/include/engine/assets/Mesh.hpp:240` | at most 4 M vertices, 16 M indices. Importers refuse the same counts (`bake/src/Importers.hpp:24`). An asset ends at 1 GiB (`assets/include/engine/assets/Manifest.hpp:139`) | S2 |
| K11 | cache | `delivery/include/engine/delivery/Cache.hpp:59` | a cached file is read by ranges, each chunk checked. Videos use it | pages use it |

SDL gives a stage 16 samplers, 8 storage buffers and 4 uniform slots (`mono.vendor/sdl/src/gpu/SDL_sysgpu.h:29`), no count from a buffer for indirect draws, no mesh shaders (and no plan for them, `mono.vendor/sdl/include/SDL3/SDL_gpu.h:179`), no bindless and no 64 bit atomics on images.

**Building, measured `[M]`,** with meshoptimizer's sample builder on one thread. 1 M: 1.4 to 1.7 s, 0.10 GB, 16,285 pieces in 14 levels down to 120 triangles, 20.4 B a source triangle in memory.
10 M: 14.5 to 17.7 s, 0.95 GB, 163,427 pieces in 18 levels down to 74, 19.0 B. All levels together are 2.00 times the source, 9.5 B each: 6.0 for corners, 3.0 for indices, 0.5 for heads.
On disk 14.3 B a source triangle with zstd 3 over the whole file (1 M ball), by pages a little more `[G]`.

**The cut, measured `[M]`.** 10 M ball, triangles inside the view:

| distance, radii | pixels covered | 0.5 px | 1 px | 2 px | 1 px: triangles facing the eye, a pixel |
|---|---|---|---|---|---|
| 2.5 | 930,630 | 1,173,404 | 542,546 | 249,364 | 0.25 |
| 10 | 49,352 | 152,470 | 54,502 | 16,486 | 0.53 |
| 160 | 191 | 604 | 150 | 74 | 0.42 |

This holds with the normals weighted 0.1 in the error. At 0.5 the view at 10 radii needs 235,000, over two a pixel. How 0.1 looks is not judged yet (U3).

## Unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | which way of drawing is fastest, and does it beat good levels? | the whole frame cost, decision 19 | S1, 200 stones, three ways and levels | D1, model | open |
| U2 | how much time goes to triangles under 2 pixels? | an SDL patch | S9, one cut at 0.5, 1 and 2 px, plain material | a patch, or none | open |
| U3 | does the weight 0.1 show in shiny things? | far triangles, 4 times | S2, `IceThrone` with weights 0.02, 0.1 and 0.5 | the default | counts above, looks open |

## Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| join | [card scene](card-scene.md) | clusters | a list of the things with clusters in a view: row, mesh, look. They get no draw there. Also the small picture of depth, which stays even if CS7 is dropped | card scene owns list, sights and depth, clusters all inside a mesh and one draw a look | before the cut | past 16 sights the base mesh is drawn, counted |
| join | [shadow pages](shadow-pages.md) | clusters | a sight with its texel size; back: which row got finer pieces | shadow pages own maps | when a page is drawn | the parent is drawn, the page again when finer pieces land |
| map | cut | [path light](path-light.md)'s tree of a mesh | triangles, and their error in metres, by which a ray starts off the surface | cut here, tree there | on a worker, when the error wanted doubles or halves | older tree stays |
| join | levers | [frame budget](frame-budget.md) | rows, in S9 | frame budget | next frame | the player's choice |
| link | part | cluster file | name derived from the mesh's name, as for levels | cook | with the mesh | base mesh, reported |
| join | delivery, [world streaming](../engine/WORLD_STREAMING.md) | pages | whole file to the cache, then ranges from disk (K11) | delivery | late | parent stays, counted |
| join | clusters | [HLOD](../engine/HLOD.md), [impostors](../engine/IMPOSTORS.md) | proxies come from a cut. Under one piece a thing is theirs | they | at the switch | the root is drawn |

The build is a step of [asset pipelines](../engine/ASSET_PIPELINE.md). Not touched: physics, replication, sound, weather, texture detail.

## Model

**Rule:** a piece is drawn when its own error is under the limit in pixels and that of its parent is not. If a finer piece is not here, the parent counts as fine enough.

Errors never grow towards the finer side, and a group shares one error and one ball. So each piece decides alone, neighbours agree, and there is no crack.

```
cook:   mesh -> pieces of 128 -> groups of 8 to 32 -> halve inside a locked border -> again, to at most 8 pieces (the root)
frame:  things (card scene) -> nodes of 64 groups -> groups -> pieces -> hidden? -> one list and one indirect draw for each look
        late pass: only what last frame's depth hid, against the new depth
```

- **Piece:** at most 128 triangles and 128 corners, one material. Seams hold their place.
- **Source:** `Importer` rows get a second door, `Dense` (new), for `.glb` and recipes. It maps the file and hands corners of 32 B and indices to the builder, never as a `MeshData`. Out come the cluster file and the stand-in (D5) as `.amesh`. The cliff of 10 M takes 0.95 GB with its source `[M]`, 48 M about 4.6 GB `[G]`. 48 M is the limit: at 21.8 B a triangle before zstd it still fits an asset (K10). More is refused.
- **Error:** metres in the mesh, times the largest stretch of the part, over the distance to the ball. One for pictures, shadows, rays.
- **Format:** corners on one grid for the whole mesh, so shared borders fall on the same point. The step is at most 1/131,072 of the radius and never over 1 mm. Texture places 16 bit, normals 2 B, 3 B a triangle. Colours, wear and joints are extra words where a mesh has them, joints 8 B a corner.
- **Fixed steps:** four indirect dispatches down, two times, on one set of buffers, as SDL waits at each new one: 23 groups cost 0.7 ms before (module guide).
- **One limit for all views:** 131,072 pieces a frame (16.8 M triangles). The eye, or both eyes with one cut, is sure of 65,536, shadow maps of 32,768, all mirrors, doorways, other worlds and captures of 32,768 by pixels covered. What one leaves goes to the next. All views are cut in the same steps, a view being a number in each row.
- **The error of a view moves slowly.** It stays on the card. Over 85 % of its share it grows by 5 % a frame, under 70 % it falls by 5 % a frame to the level asked for, between them it rests. 5 % of error moves the counts of the table above by at most 11 %, less than the gap, so it does not swing. The free 15 % are 9,830 pieces for the eye; a new 10 M ball that fills the view takes 7,795 `[M]`.
- **Never a hole.** If a camera cut or a crowd would still overflow, the first step, which counts for 8 larger errors too, takes the first that fits, and counts a jump. If none fits: roots, nearest first, the rest counted as left out.
- **Drawing** (U1). The vertex stage reads pages itself, with no vertex attributes. A look finds its start in a uniform: the browser may refuse a first instance in indirect draws ([spec](https://www.w3.org/TR/webgpu/#indirect-first-instance)).

| storage buffers of the vertex stage, 8 at most | today (`render/src/RenderInstances.cpp:124`, `resources/shaders/motion-rows.glsl:20`) | clusters |
|---|---|---|
| G-buffer, depth, mirrors, shadow maps | 6: rows, order, joint places, joints, colours, deform. And 5 vertex attributes | 5: rows, list, joint places, joints, pages with the colours. Deformed meshes stay on the old path |
| motion | 8: and rows of the last frame with their joints, last deform | 6: the five, and rows of the last frame |

| way to draw | for | against |
|---|---|---|
| A: an instance is a piece, 384 corners, no indices | nothing written but the list | 384 corner runs in place of about 83 |
| B: a step writes indices, back faces and triangles between pixels left out | corners shared | 12 B a triangle: 192 MiB for a full list, so lots of 4 M, 48 MiB |
| C: a command a piece, as today | corners shared, card's own indices | 20 B a piece, empty draws for unused ones. Metal and the browser send them one by one |

meshoptimizer gives pieces, partition, simplify, bounds and codec. Its sample builder stays in the bench: ours runs groups in parallel, in an order that does not depend on threads.

## Placement

| data | lives | who marks change | crosses, bytes a frame | decides or only shown |
|---|---|---|---|---|
| groups: ball, error, page, 32 B each, 1,000 a million triangles; roots, 8 pieces of 1.2 KB at most | card, always | mesh loaded | once, 9.6 MB at 300 M and 28 MB for 3,000 meshes | shown |
| pages of 128 KiB, about 112 pieces | pool: 4,096 pages at 512 MiB | loader | at most 64 pages, 8 MiB | shown |
| wants: group and error, at most 4,096 of 8 B | written by the cut | the cut | back, 32 KiB, three frames late, never waited for | shown |
| lists, two of 131,072 rows of 8 B, and the error of each view | card | the cut | 0 | shown |

Background jobs read, check and unpack pages and may wait for the disk. The render thread chooses among at most 4,096 wants and waits for nothing: largest error first, seen before unseen, oldest unused leaves.

## Instruments

Hook `render.clusters` (new) in the family `render`: no new family, so the mask stays 8 bits. One row a view: things, groups, pieces tested, hidden and drawn, triangles, error, jumps, left out,
pages wanted, landed and dropped. `just bench` prints the same. Studio's Viewport Diagnostics gain **Clusters**, **Cluster Error**, **Overdraw** (each new). GPU time: nodes `cluster-cut` (new) and `cluster-draw` (new).

## Every place

| place | what happens |
|---|---|
| plants, [smooth ground](../engine/SMOOTH_TERRAIN.md) | own levels stay. Trunks once [the plant graph](plant-graph.md) has parts |
| water, fog, clouds | show the same cut, read shadow maps |
| early depth, soft edges, picking, motion | same vertex code. A change of cut is no motion, as only the row of the last frame counts |
| skinned | S7. A piece's ball holds its ball under each of its joints. Over 8 joints: the ball of the part |
| fur, coats, fins, morphs, cloth, soft bodies, glass | old path from the base mesh, reported: whole mesh, new shape each tick, or sorted |
| cut-out materials | S8: own look with discard, no early depth test. The simplifier does not see the holes. Reported as costly |
| mirrors, doorways, wormholes, other worlds | a view each inside the shared limit. Error doubles a step deeper. Wants of the eye come first |
| planets, parallel rays | measured from the eye's own origin. Parallel: metres a pixel, no distance |
| editable meshes | S6: built on a worker 0.5 s after the last change, whole until then |
| [mesh projection](../engine/MESH_PROJECTION.md), wear | in texture space: works. By corner: S8 |
| browser, Metal | way A or B: one draw a look |

## What an author touches

| name | legal | zero and junk |
|---|---|---|
| `ClusterMode` (new) on Folder, Model and BasePart, inherited | `Automatic` (if the mesh has a cluster file), `Always`, `Never` | unknown is `Automatic` |
| `ClusterDetail` (new), divides the error in pixels | 0.25 to 8, default 1 | clamped. Not a number is 1 |
| import settings `clusters`, `normal-weight`, `stand-in-triangles` (each new) | on or off, 0 to 1, 256 to 5,592,405 | refused with a message |
| corner stream `keep` (new) | 0 to 1: how much more error counts there | missing is 0 |

```luau
local cliff = workspace.Cliff
cliff.ClusterMode = Enum.ClusterMode.Always
cliff.ClusterDetail = 2 -- half the error
local report = cliff:GetClusterReport()
print(report.State, report.Reason, report.Triangles)
```

For many parts: `AssetService:GetClusterReports(parts)` (new). An author's own cook step may hand over groups and errors, which the reader checks. A render graph can cut for a view of its own with the node `cluster-cut`.

**The report** names each mesh that cannot be used, and why: glass, coat, morph, cloth, cut-out, more than half its corners on seams, simplifier stuck (root above 8 pieces), stacked surfaces. Studio lists them by cost. **A player** sees two lines in [the escape menu](escape-menu.md): Model detail, Low to Ultra (4, 2, 1, 0.5 px), and Model memory, 256 to 1,024 MiB, default 512. Memory is a choice and no lever.

## Levers

| lever | steps | cost: triangles, ball at 2.5 radii `[M]` | error by step | changes |
|---|---|---|---|---|
| `clusters.error` (new) | 0.5, **1**, 2, 4 px | 1,173,404, 542,546, 249,364, not run | S9 | 5 % a frame |
| `clusters.shadows` (new) | **1**, 2, 4 texels of a map | S9 | S9 | when a page is drawn anew |
| `clusters.mirrors` (new) | **1**, 2, 4 times the eye's | S9 | S9 | 5 % a frame |

## Goes away

| old part | end | slice |
|---|---|---|
| 64 triangle pieces, their commands, `lod-select.comp`, the CPU's copy of the choice (K2, K4) | delete, also if S1 ends the plan. Levels are picked by row in card scene | S2, after CS4 |
| host copy (K1) | delete for clustered meshes | S5 |
| `CoarsenMesh` (K6), coarse casters (K7) | replace for clustered meshes, then for all | S4 and S6, S8 |
| `DecimateMesh`, `ReduceMesh` (K5) | replace, behind a new bake version: old names keep old bytes | S8 |
| levels of dense meshes (K3) | go, unless an author set them (`CustomLod1MeshId`) | S3 |

## Slices

Each gate also fails with the feature off: it asks for drawn pieces above 0. `render-check` measures no time: ms are read from the bench named, as `cluster-cut` and `cluster-draw`. Tag `[clusters]`, `suite.engine.render.bench.clusters` (new),
`suite.engine.render.bench.cluster-herd` (new) and `demo.densehall` (new) come with their slices. S1 follows CS4 and shadow pages, by the order of the light features.

| id | what | done when | command | cost limit | stop when |
|---|---|---|---|---|---|
| S1 | **Does it pay?** The library and a cook with its sample builder, both for the bench alone. The `DenseHall` recipe. 1 and 200 stones of 5 M in ways A, B, C, against four levels picked by row (CS4), all 8 targets, real material. Today's error in the three views | P1: ms, triangles and error of all four. P2: with 200 stones the best way takes at most 0.67 of the time of levels at the same or smaller error | `just bench suite.engine.render.bench.clusters` | product unchanged | P2 fails: S2 without its file and `Dense`, then the plan ends |
| S2 | Cook: `Dense`, build by group, file, report, asset kind and reader. Old pieces deleted, default worlds the same to the byte | P3: 10 M in 4 s with 12 threads, 48 M in 20 s under 6 GB. P4: same bytes with 1 and 16 threads, no crack at 1,000 random cuts, errors never grow downwards. P5: the reader in `fuzz_asset_formats`, 20,000 runs clean | `just bench suite.tool.assetc.bench.asset-cook`, `just test`, `just render-check`, `just content-fuzz` | a source triangle: 21 B in memory, 15 on disk | P4 fails twice: own partition |
| S3 | Standing and moved things in the picture, all pages in memory. Switch, report, Studio views | P6: the small row of Goal. P7: default worlds the same to the byte. P8: both limits of E1, in the judge. P9: stones added until the share is full: the error moves 5 % a frame at most, then rests for 600 frames | `just bench demo.densehall`, `just render-check` | 0 bytes a frame with a still camera | a pop over the limit after two tries: dither between cuts, measured |
| S4 | Hidden pieces by card scene's depth, shadow views, mirrors, doorways, the split | P10: behind a wall drawn pieces fall by 90 %, same picture to the byte. P11: 16 views stay in 131,072 pieces and the eye keeps its share. Sun maps cost at most half of those of the finest mesh | `just render-check "[clusters]"`, `just bench demo.densehall` | 0.3 ms for the hidden test | it costs more than it saves: off by default |
| S5 | Pages: pool, wants, loading from the cache | P12: a jump into `DenseHall` with 256 MiB: no hole in any frame, under 1 px within 30 frames from a warm disk cache. P13: wants of 3 pools: no page goes and comes back in 60 still frames. The busy row holds | `just render-check "[clusters]"`, `just bench demo.densehall` | 64 pages, 8 MiB a frame | P13 fails twice: error rises until the wants fit |
| S6 | Rays from a cut, editable meshes | P14: at most 1 % of white from rays on the finest mesh, no dark specks at contact. P15: an edited mesh of 1 M shows clusters again within 3 s | `just render-check "[clusters]"` | 262,144 triangles a tree | specks stay: rays start off by twice the error |
| S7 | Bending things | P16: 100 walking animals of 1 M draw in 2 ms. P17: every bent corner in its ball in 1,000 random poses | `just bench suite.engine.render.bench.cluster-herd`, `just test` | 8 B a corner | balls too wide to cull: groups by joint |
| S8 | Cut-outs, wear by corner, authors' materials. One simplifier for levels, proxies, casters, rays | P18: no big world slower than its noise. P19: a search finds one simplifier | `just preset=ci check-pr`, `just bench @big` | none slower | a demo looks worse: its bake version stays old |
| S9 | Three rounds of optimisation against the table of Goal, then U2. The lever rows go to frame budget | P20: every number of Goal and Levers has a run beside it, and frame budget moves all three | `just bench demo.densehall` | Goal | a round gains under 3 % |

Walk for S3: import a 10 M stone in Studio, read its report, drop 50, fly with **Clusters** on, switch one to `Never`.

## Not doing

- Leaves, grass, hair: Nanite's makers say that clumps of small loose things break the idea `[W]`.
- Pages over the network by view, until a world's cluster files pass 5 GB.
- Curing surfaces stacked closer than a piece is wide: they are drawn many times, and reported.

## Tried and rejected

| idea | why | reopens when |
|---|---|---|
| a picture of ids, materials after, small triangles in compute | materials are graphs with bound textures: a full pass for each, and all 8 targets are full. Depth and id do not fit 32 bits: two rounds, or a patch for 64 bit atomics on buffers | S9 finds over 40 % of `cluster-draw` in wasted quads (U2), or SDL binds textures by number |
