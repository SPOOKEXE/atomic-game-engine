# Cluster geometry plan

**Status: proposed for v0.30.** Branch: new. Checked against `ff3c16521` on 2026-12-31. Nothing here is built.
Keeps E1 to E6 and the owners of [light features](light-features.md), and V1 to V10 of [video features](video-features.md).

`[M]` measured here, `[C]` read in code, `[W]` from a page or video, `[G]` target or guess. The ball is a rough stone of radius 1
made by a probe, built with meshoptimizer 1.3 on one thread of a busy Ryzen 9 9900X, seen at 60 degrees and 1440 lines.

## Goal

A mesh of any size is drawn with about as many triangles as it covers pixels. No change of level is seen. Only the pieces a view needs
are in memory, for things that stand, move and bend.

Light gains real edges where a normal map only shades, shadows of the same shape, and coarse forms for rays with a known error.

Uses: a scanned cliff of 10 million triangles, a hall of a hundred such stones, an armoured animal of a million that walks.

| | small | busy | huge | past it |
|---|---|---|---|---|
| dense things in the world, triangles in distinct meshes | 100, 10 M | 5,000, 100 M | 100,000, 300 M | |
| cut and cull, GPU `[G]` | 0.3 ms | 0.5 ms | 0.8 ms | error doubles, counted |
| draw into the G-buffer, GPU `[G]` | 0.8 ms | 2.0 ms | 2.5 ms | the same |
| CPU a frame `[G]` | 0.05 ms | 0.10 ms | 0.15 ms | |
| pages in memory | 200 MB, all of it | 512 MiB pool | 512 MiB pool | parents are shown |
| always in memory, beside the pool | 1 MB | 10 MB | 38 MB | |
| on disk, 14.3 B a source triangle `[M]` | 143 MB | 1.4 GB | 4.3 GB | |
| sent a frame, still / flying | 0 / 8 MiB at most | 0 / 8 MiB | 0 / 8 MiB | the rest waits a frame |

At 2560 by 1440 on the machine of the light features. For scale: Nanite's demo takes about 2.5 ms for cull and raster of 25 million triangles near 1400 lines, and 2 ms for materials
([talk](https://advances.realtimerendering.com/s2021/Karis_Nanite_SIGGRAPH_Advances_2021_final.pdf)) `[W]`.

**Error (E1).** The views are `IceThrone` (the queen's dress has 106,136 triangles), `Courtyard`, and `DenseHall` (new). Today's error against `reference-trace`
is **not measured**: S1 does that first, with `RaytraceMaxTriangles` raised so that the reference itself is not thinned. Wanted `[G]`:
at rest, root mean square between the cut at 1 px and the finest mesh at most 0.5 % of white. In a slow flight, 99.9 % of pixels of every frame are within 4 of 255 of the finest mesh.

## The hole

| today | so |
|---|---|
| at most 4 levels, the coarsest an eighth by default (K3) | the largest mesh a file holds, 5,592,405 triangles, never goes below 699,050. Our 10 M ball at 160 radii needs 150, on 191 pixels `[M]` |
| one level for a whole part, switched in one frame | near side too coarse, far side too fine, a pop |
| pieces of all 4 levels are written and sent every frame, 68 B each (K4) | that mesh has 163,840 pieces: 11.1 MB a frame for each part, camera still or not |
| a mesh is whole in memory or absent, 36 B a triangle on the card and 36 B again in the host copy | with its levels 67.5 B on the card. Clusters with **all** levels take 19 to 20.4 B `[M]` |
| levels come from edge length with no error known, rays and the sun map make coarse copies of their own (K5 to K7) | three makers of coarse shapes, no error they share |

**For and against.** Decision 19 of [the architecture](../CODE_ARCH.md) says "no virtualized geometry", unless our own content contradicts it. For: the
[card scene](card-scene.md) counts 211 million triangles in view in its busy land, where one a pixel is 7.6. Against: plain levels cure most of that, and no demo holds a dense mesh:
1,159 model files, the largest 145,800 triangles, 48 of 16,384 or more `[M]`. So S1 measures first and may end the plan.

## Decisions for you

| # | question | recommended | if not |
|---|---|---|---|
| D1 | reopen decision 19? | yes, if S1 passes. You then change that row | S2 alone is kept: levels with a known error, one simplifier |
| D2 | who gets clusters? | imports of 16,384 triangles or more, when cooked anew. Worlds of today keep their picture (E4) | on for all: every demo is judged again |
| D3 | take in meshoptimizer 1.3 (MIT, C++, CMake)? | yes, as a submodule at the tag, linked privately by `assets` | partition, simplifier and bounds are written and proven here |
| D4 | what is the dense scene? | `DenseHall`: stones carved by a cook recipe with a seed. Nothing large in git | scans from outside: better proof, needs licences and 143 MB for each 10 M |
| D5 | what do collision and scripts see of a mesh too large for a mesh file? | a stand-in: a cut of at most 65,536 triangles is the base mesh, its error in the report | such a mesh is refused, as today |

Assumed, say if wrong: clusters are picture only and decide nothing in a tick. Collision reads the base mesh as today, and the server never loads clusters.

## Known

Paths are in `mono.engine`.

| # | part | where | gives | must change |
|---|---|---|---|---|
| K1 | mesh table | `render/include/engine/render/resources/MeshTable.hpp:286`, `MeshTable.hpp:292` | one buffer pair, at most 16 M vertices and 64 M indices, host copy kept | dense meshes leave it |
| K2 | pieces of 64 triangles in file order, with a box, none for bending or morphing meshes | `render/src/resources/MeshTable.cpp:72`, `MeshTable.cpp:104` | culling inside a mesh | goes |
| K3 | levels | `scene/include/engine/scene/lod/LevelOfDetail.hpp:70`, properties `AutoLodEnabled`, `CustomLodLevels` | see above | small meshes only |
| K4 | choice on the card | `render/src/resources/LodSelection.hpp:236`, `resources/shaders/lod-select.comp` | tests the view only. It reads **no depth**, though the module's guide says it does | goes |
| K5 | simplifier | `assets/src/MeshDecimate.cpp`, used by `assetc`, `AutomaticMeshLod.cpp`, `ProxyMesh.cpp` | 1 M to 0.5 M in 4.9 s, to 0.125 M in 10.7 s of CPU `[M]` | S8 |
| K6 | rays | `render/src/raytrace/RayMesh.cpp:151`, `render/src/raytrace/RayScene.cpp:656` | corners merged on a grid, from host vertices. Bending meshes whole. At most 1,048,576 triangles | takes a cut |
| K7 | sun map | `render/src/nodes/CasterShapes.cpp` | own coarse casters. Meshes with levels draw their finest | asks for a cut |
| K8 | hidden things | `render/src/RenderOcclusion.cpp` | off by default: in two demos it doubled `gbuffer` and saved nothing (module guide) | card scene owns it |
| K9 | G-buffer | `render/src/nodes/GeometryNodes.cpp:611` | all 8 colour targets in use. 12 of 16 samplers. The vertex stage reads 6 of 8 storage buffers | clusters need 5 |
| K10 | mesh file | `assets/include/engine/assets/Mesh.hpp:240` | at most 4 M vertices, 16 M indices, 256 joints | |
| K11 | cache | `delivery/include/engine/delivery/Cache.hpp:59` | a cached file is read by ranges, each chunk checked. Videos use it | pages use it |

SDL gives a stage 16 samplers, 8 storage textures, 8 storage buffers and 4 uniform slots (`mono.vendor/sdl/src/gpu/SDL_sysgpu.h:29`) `[C]`.
Indirect draws take no count from a buffer. No mesh shaders, no bindless, no 64 bit atomics on images.

**Building, measured `[M]`.** Clusters of at most 128 triangles, meshoptimizer's own sample builder:

| ball | CPU, one thread | peak memory | clusters, levels | coarsest | memory, B a source triangle |
|---|---|---|---|---|---|
| 1 M | 1.4 to 1.7 s | 0.10 GB | 16,285, 14 | 120 triangles | 20.4 |
| 10 M | 14.5 to 17.7 s | 0.95 GB | 163,427, 18 | 74 | 19.0 |
| 100 M | not run: 145 to 177 s if linear `[G]` | 9.5 GB `[G]` | | | |

All levels together are 2.00 times the source, 9.5 B each: 6.0 for corners, 3.0 for indices, 0.5 for heads. On disk 14.3 B a source triangle with zstd 3, 13.1 with 12 (1 M ball).
The library's author builds 1.64 billion triangles of many meshes in under 3 minutes on 16 threads ([post](https://zeux.io/2025/09/30/billions-of-triangles-in-minutes/)) `[W]`.

**The cut, measured `[M]`.** 10 M ball, triangles inside the view:

| distance, radii | pixels covered | 0.5 px | 1 px | 2 px | 1 px, near side, a pixel |
|---|---|---|---|---|---|
| 2.5 | 930,630 | 1,173,404 | 542,546 | 249,364 | 0.27 |
| 10 | 49,352 | 152,470 | 54,502 | 16,486 | 0.56 |
| 160 | 191 | 604 | 150 | 74 | 0.79 |

This holds with the normals weighted 0.1 in the error. At 0.5, the weight tried first, the same view at 10 radii needs 235,000, over two a pixel. How 0.1 looks is not judged yet (U4).

## Unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | which way of drawing is fastest without mesh shaders? | it is the whole frame cost | S1, three ways on one list | D1, model | open |
| U2 | do clusters beat good levels at the same error? | decision 19 | S1, 200 balls against levels | whether S3 is built | open |
| U3 | how much time goes to triangles under 2 pixels? | compute raster and an SDL patch | S9, the same cut at 0.5, 1 and 2 px with a plain material | a patch, or none | open |
| U4 | does the weight 0.1 show in shiny things? | far triangles, 4 times | S2, `IceThrone` with weights 0.02, 0.1 and 0.5 | the default | half: counts above, looks open |

## Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| join | [card scene](card-scene.md) | clusters | a list of the things with clusters in a view: row, mesh, look. They get no draw there. After CS7 also its half size depth | card scene owns list and depth, clusters all inside a mesh and one draw a look | each view, before the cut | the base mesh is drawn. If CS7 is stopped, S4 makes that depth |
| join | [shadow pages](shadow-pages.md) | clusters | a sight with its texel size; back: which row got finer pieces | shadow pages own maps | when a page is drawn | the parent is drawn, the page again when finer pieces land |
| map | cut | [path light](path-light.md)'s tree of a mesh | triangles, and their error in metres, by which a ray starts off the surface | cut here, tree there | on a worker, when the error wanted doubles or halves | older tree stays |
| join | [frame budget](frame-budget.md) | the levers below | pixels of error, MiB | frame budget | next frame | the player's choice |
| link | part | cluster file | name derived from the mesh's name, as for levels | cook | with the mesh | base mesh, reported |
| join | delivery, [world streaming](world-streaming.md) | pages | whole file to the cache, then ranges from disk (K11) | delivery | late | parent stays, counted |
| join | [HLOD](../engine/HLOD.md), [impostors](../engine/IMPOSTORS.md) | clusters | proxies are made from a cut. Under one cluster a thing is theirs | they | at the switch | the root is drawn |

The build is a step of [asset pipelines](asset-pipelines.md). Not touched: physics, replication, sound, weather, [texture detail](../engine/TEXTURE_LOD.md), which is asked by part.

## Model

**Rule:** a piece is drawn when its own error is under the limit in pixels and that of its parent is not. If a finer piece is not here, the parent counts as fine enough.

Errors never grow towards the finer side, and the pieces of a group share one error and one ball. So each piece decides alone, neighbours agree, and there is no crack.

```
cook:   mesh -> pieces of 128 -> groups of 8 to 32 -> halve inside a locked border -> again, to at most 8 pieces (the root)
frame:  things (card scene) -> nodes of 64 groups -> groups -> pieces -> hidden? -> one list and one indirect draw for each look
        late pass: only what last frame's depth hid, against the new depth
```

- **Piece:** at most 128 triangles and 128 corners, one material. Seams between materials and texture islands hold their place.
- **Error:** metres in the mesh, times the largest stretch of the part, over the distance to the ball. One number for pictures, shadows and rays.
- **Format:** corners on one grid for the whole mesh, so shared borders fall on the same point. The step is at most 1/131,072 of the radius and never over 1 mm. Texture places 16 bit, normals 2 B, 3 B a triangle. Colours, wear and joints are extra words where a mesh has them: joints 8 B a corner, about 5.4 B a stored triangle.
- **Fixed steps:** four indirect dispatches down, two times. All steps share one set of buffers, as SDL waits at each new one: 23 groups cost 0.7 ms before (module guide).
- **A full list never makes a hole.** The first step counts what the view wants at 1, 2, 4 and 8 times its error, and the frame takes the first that fits into 131,072 pieces (16.8 M triangles). If none fits, things take their roots, nearest first, and the rest is counted as left out.
- **Drawing** (U1). The vertex stage reads pages itself: rows, two for joints, pages and list are 5 buffers. A look finds its start in a uniform, as the browser may refuse a first instance in indirect draws ([spec](https://www.w3.org/TR/webgpu/#indirect-first-instance)).

| way to draw | for | against |
|---|---|---|
| A: an instance is a piece, 384 corners, no indices | nothing written but the list | 384 corner runs in place of about 83 |
| B: a step writes indices, back faces and triangles between pixels left out | corners shared | 12 B a triangle: a full list would take 192 MiB, so it draws in lots of 4 M, 48 MiB |
| C: a command a piece, as today | corners shared, card's own indices | 20 B a piece, unused ones stay as empty draws. Metal and the browser send them one by one |

**Use** meshoptimizer for pieces, partition, simplify, bounds and codec. **Avoid** its sample builder as it is: one thread a mesh. Ours runs groups in parallel, in an order that does not
depend on threads.

## Placement

| data | lives | who marks change | crosses, bytes a frame | decides or only shown |
|---|---|---|---|---|
| groups: ball, error, page, 32 B each, about 1,000 for each million triangles | card, always | mesh loaded | once, 9.6 MB at 300 M | shown |
| roots, at most 8 pieces of 1.2 KB, packed together | card, always | mesh loaded | once, about 28 MB for 3,000 meshes | shown |
| pages of 128 KiB, about 112 pieces. Groups may be split over two | pool: 4,096 pages at 512 MiB | loader | at most 64 pages, 8 MiB | shown |
| wants: group and error, at most 4,096 of 8 B | written by the cut | the cut | back, 32 KiB, three frames late, never waited for | shown |
| lists, two of 131,072 rows of 8 B | card | the cut | 0 | shown |

| stage | thread | may wait for |
|---|---|---|
| read, check, unpack pages | background jobs | disk |
| choose pages: largest error in pixels first, seen before unseen, oldest unused leaves | render thread, over at most 4,096 wants | nothing |

## Instruments

Hook `render.clusters` (new) in the family `render`: no new family, so the mask stays 8 bits. One row a view: things, nodes, groups, pieces tested, hidden, drawn, triangles, error used, left out,
pages wanted, landed, thrown out, bytes. `just bench` prints the same. Studio's Viewport Diagnostics gain **Clusters**, **Cluster Error**, **Overdraw** (each new). GPU time: nodes `cluster-cut` (new) and `cluster-draw` (new).

## Every place

| place | what happens |
|---|---|
| plants, [smooth ground](../engine/SMOOTH_TERRAIN.md) | own levels stay. A trunk may have clusters once [the plant graph](plant-graph.md) has parts |
| water, fog, clouds | bed and refraction show the same cut. Fog and clouds read shadow maps |
| depth before the picture, soft edges, picking, motion | same vertex code. Motion comes from the row of the last frame, so a change of cut is no motion |
| skinned | S7. A piece's ball holds its ball under each joint it hangs on, so is never too small. Over 8 joints: the ball of the part |
| fur, coats, fins, morphs, cloth, soft bodies, glass | old path from the base mesh, reported: whole mesh, new shape each tick, or sorted |
| cut-out materials | S8: own look with discard. The simplifier does not see holes in a texture. Reported as costly |
| mirrors, doorways, wormholes, other worlds | a view each, with own list. Error doubles for each step deeper. Wants of the main eye come first |
| planets, parallel rays | measured from the eye's own origin. Parallel: metres a pixel, no distance |
| editable meshes | S6: built on a worker 0.5 s after the last change. Until then the whole mesh is drawn |
| [mesh projection](../engine/MESH_PROJECTION.md), wear | in texture space: works. Paint by corner needs the extra word, S8 |
| browser, Metal | way A or B: one draw a look, no feature of a card needed |

## What an author touches

| name | legal | zero and junk |
|---|---|---|
| `ClusterMode` (new) on Folder, Model and BasePart, inherited as the automatic levels are: `Automatic`, `Always`, `Never` | enum | unknown is `Automatic`, which means "if the mesh has a cluster file" |
| `ClusterDetail` (new), divides the error in pixels | 0.25 to 8, default 1 | clamped. Not a number is 1 |
| import settings `clusters`, `normal-weight`, `stand-in-triangles` (each new) | on or off, 0 to 1, 256 to 5,592,405 | refused with a message |
| a corner stream named `keep` (new) | 0 to 1: how much more error counts there | missing is 0 |

```luau
local cliff = workspace.Cliff
cliff.ClusterMode = Enum.ClusterMode.Always
cliff.ClusterDetail = 2 -- half the error: for the hero of the shot
local report = cliff:GetClusterReport()
print(report.State, report.Reason, report.Triangles)
```

For many parts at once: `AssetService:GetClusterReports(parts)` (new). An author's own cook step may hand over groups and errors: the reader checks them and refuses what is not in order. The node `cluster-cut` has error and list size as parameters, so a render graph can cut for a view of its own.

**The report** names each mesh that cannot be used, and why: glass, coat, morph, cloth, cut-out, more than half its corners on seams, simplifier stuck (coarsest cut above 8 pieces), stacked surfaces.
Studio lists them by cost. **A player** sees one line in [the escape menu](escape-menu.md): Model detail, Low to Ultra.

## Levers

| step | error | triangles, ball at 2.5 radii `[M]` | pool |
|---|---|---|---|
| Ultra | 0.5 px | 1,173,404 | 1,024 MiB |
| High, default | 1 px | 542,546 | 512 MiB |
| Medium | 2 px | 249,364 | 384 MiB |
| Low | 4 px | not measured | 256 MiB |

S9 measures the ms and the error in light of each. Shadows and mirrors have a factor of their own, 1 to 4. They move first, the eye last. It moves by at most a tenth a frame `[G]`.

## Goes away

| old part | end | slice |
|---|---|---|
| 64 triangle pieces, their commands, `lod-select.comp`, the CPU's copy of the choice (K2, K4) | delete. A mesh under 16,384 triangles picks its level by row in card scene | S3 |
| host copy (K1) | delete for clustered meshes | S5 |
| `CoarsenMesh` (K6), own coarse casters (K7) | replace for clustered meshes in S4 and S6, for all in S8 | S8 |
| `DecimateMesh`, `ReduceMesh` (K5) | replace by the new simplifier behind a new bake version, so old names keep old bytes | S8 |
| whole levels for dense meshes (K3) | `CustomLod1MeshId` and its kin still win if an author set them | S3 |

## Slices

Each gate also fails with the feature off: it asks for drawn pieces above 0. Tag `[clusters]`, suites `engine.assets.clusters` (new) and `engine.render.clusters` (new), benches
`suite.engine.render.bench.clusters` (new) and `demo.densehall` (new) come with their slices. S1 and S2 can start now, S3 needs CS3 and CS4 of card scene. S4 and S6 use today's maps and rays until the new ones land.

| id | what | done when | command | cost limit | stop when |
|---|---|---|---|---|---|
| S1 | **Does it pay?** Bench only: 1 and 200 balls of 5 M in ways A, B, C, against four levels picked a thing as card scene will (CS4), into the 8 targets with the real material. Today's error in the three views | P1: ms, triangles and error of all four. P2: with 200 balls the best way takes at most 0.67 of the time of levels at the same or smaller error | `just bench suite.engine.render.bench.clusters` | product unchanged | P2 fails: S2, then the plan ends and decision 19 stands with numbers |
| S2 | Cook: library, build by group, file, report, `DenseHall` recipe. A new asset kind and its reader | P3: 10 M in 4 s with 12 threads, 100 M in 40 s under 12 GB. P4: same bytes with 1 and 16 threads, no crack at 1,000 random cuts, errors never grow downwards. P5: 20,000 broken files refused, the reader added to the fuzzer | `just test`, `just scene-fuzz` | a source triangle: 21 B in memory, 15 on disk | P4 fails twice: own partition |
| S3 | Standing and moved things in the picture, all pages in memory. Switch, report, Studio views. Old pieces deleted | P6: the small row of Goal. P7: default worlds the same to the byte. P8: both limits of E1 | `just bench demo.densehall`, `just render-check` | 0 bytes a frame with a still camera | a pop over the limit after two tries: dither between cuts, measured |
| S4 | Hidden pieces, shadow views, mirrors, doorways | P9: behind a wall drawn pieces fall by 90 %, same picture to the byte. P10: sun shadows cost at most half of the finest mesh | `just render-check "[clusters]"`, `just bench demo.densehall` | 0.3 ms for the hidden test | it costs more than it saves: off by default, as K8 is |
| S5 | Pages: pool, wants, loading from the cache | P11: a jump into `DenseHall` with 256 MiB: no hole in any frame, under 1 px within 30 frames from a warm disk cache. P12: wants of 3 pools: no page goes and comes back in 60 still frames. The busy row holds | `just render-check "[clusters]"`, `just bench demo.densehall` | 64 pages, 8 MiB a frame | P12 fails twice: error rises until the wants fit |
| S6 | Rays from a cut, editable meshes | P13: at most 1 % of white from rays on the finest mesh, no dark specks at contact. P14: an edited mesh of 1 M shows clusters again within 3 s | `just render-check "[clusters]"` | 262,144 triangles a tree | specks stay: rays start off by twice the error |
| S7 | Bending things | P15: 100 walking animals of 1 M draw in 2 ms. P16: every bent corner in its ball in 1,000 random poses | `just test`, `just bench demo.densehall` | 8 B a corner | balls too wide to cull: groups by joint |
| S8 | Cut-outs, wear by corner, authors' materials. One simplifier for levels, proxies, casters, rays | P17: no big world slower than its noise. P18: a search finds one simplifier | `just preset=ci check-pr`, `just bench @big` | none slower | a demo looks worse: its bake version stays old |
| S9 | Three rounds of optimisation against the table of Goal, then U3 and the levers | P19: every number of Goal and Levers has a run beside it | `just bench demo.densehall` | Goal | a round gains under 3 % |

Walk for S3: import a 10 M stone in Studio, read its report, drop 50 in a hall, turn on **Clusters**, fly, switch one to `Never`.

## Not doing

- Leaves, grass, hair: Nanite's makers say that clumps of small loose things break the idea `[W]`.
- Merging tiny things: under a root of about 100 triangles, proxies and impostors take over.
- Pages over the network by view. Reopen when a world's cluster files pass 5 GB for a player.
- Threads on the card that feed themselves: 25 % faster, on behaviour no API promises `[W]`.

Honest limits: surfaces stacked closer than a piece is wide are drawn many times. Cut-outs lose the early depth test.

## Tried and rejected

| idea | why | reopens when |
|---|---|---|
| a picture of ids, materials after | materials are graphs with bound textures: a full pass for each, slopes by hand, all 8 targets full | S9 finds over 40 % of `cluster-draw` in wasted quads, or SDL binds textures by number |
| small triangles in compute now | depth and id do not fit 32 bits: two rounds, or a patch for 64 bit atomics on buffers. Useful only with a picture of ids | the same, and U3 |
| mesh shaders by a patch | SDL's authors have no plan for them (`mono.vendor/sdl/include/SDL3/SDL_gpu.h:179`). Not in the browser | A, B and C all miss 2.5 ms in the huge row |
