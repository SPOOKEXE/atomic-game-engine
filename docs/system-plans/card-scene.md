# Card scene plan

**Status: proposed for v0.29.** Branch: faster, with one new part (fields). Checked against `ff11eac87` on 2026-12-31. "The card" is the graphics card.

## Goal

A world of a million things costs the processor nothing when only the eye moves, every view draws only what it sees, and a script can fill
the sky with a billion rocks in ten lines.

| budget | small | busy | huge |
|---|---|---|---|
| scene | 4,001 parts, a quarter moving, 1280x720 | 131,072 things on 16 km, 1280x720 | 1,048,576 parts; a ring of 7.35e11 rocks; 2560x1440 |
| card | whole frame 0.26 ms today, stays under 0.28 `[G]` | whole frame 13.8 ms today, under 5.5 with levels `[G]` | lists: 0.5 ms for the camera, 1.5 for 64 sights; ring 4 ms with its drawing `[G]` |
| main thread, eye moving | not above today | 0.5 ms for lists and texture asks `[G]`; today: CS1 | 1 ms `[G]` |
| sent a frame | 1,000 moved rows, 80 KB, as today | moved rows, 240 bytes a sight: 15 KB for 64 | the same, and 32 KB of cells |
| card memory | as today | 15 MB, today 14 | parts 114 MB, at most 159, today 109; ring 92, or 155 while rocks move |

Frames in `RasterUpscaled` on an RTX 4090, `docs/engine/RENDERING_PRESETS.md:60`. Uses: an imported place of 150,000 parts from its edge; asteroids behind `Space Demo`.

References. The renderer behind Nanite keeps the scene on the card, writes only what changed, lists each view in one dispatch and
draws twice against hidden things ([slides, 2021](https://advances.realtimerendering.com/s2021/Karis_Nanite_SIGGRAPH_Advances_2021_final.pdf)):
896,322 things in, 3,668 left, 2.5 ms at about 2496x1404 `[W]`. An earlier one listed 250,000 moving things
in 0.28 and 0.26 ms on an Xbox One ([slides, 2015](https://advances.realtimerendering.com/s2015/aaltonenhaar_siggraph2015_combined_final_footer_220dpi.pdf)) `[W]`. The Live Nanite film's label says 476 billion asteroids `[W]`.

## The hole

Rows that stay on the card, sending only what moved, lists by eye, indirect draws and levels chosen by the card **exist** (K1 to K6). What is missing:

1. Ordinary parts are listed on the processor, and while the eye moves each row is read again for texture detail (K8).
2. Mirrors, doorways and captures draw **every** point of a group (K5).
3. Nothing makes rows from a rule; a group ends at 1,048,576 points that somebody sent.
4. The passes against hidden things are off, and were slower (K7).

The 10 ms of the busy scene are most likely triangles and not rows. A probe that builds the same land counts 30,807
things in view, **211 million triangles**, 7.6 million if each covered a pixel `[M]`. None of its meshes has a level. Lists alone cannot fix that.

## Decisions for you

| # | question | recommended | if not |
|---|---|---|---|
| D1 | May a dense mesh without levels get them by itself? | No. Studio warns, and clusters solve it later without a visible step | on for meshes over 5,000 triangles: old worlds get faster and look a little different (E4) |
| D2 | How small may a rock of a field be drawn? | 3 pixels: 0.68 million rocks, 15 million triangles in the ring. Below that a game puts a dust texture or fog | 2 pixels: 1.99 and 41 million, about three times the cost, and 105 MB more for still rocks, 210 for moving ones |
| D3 | Can a player hit or pick a rock of a field? | No, it is a picture. A script that needs one makes a part and hides the rock by its cell and number | the same rule must run on the server, a plan of its own |

Assumed: fields save as their properties, never as rows. A device without compute shows no fields and draws parts as today. No patch of SDL.

## Known

| # | part | where | gives | must change |
|---|---|---|---|---|
| K1 | rows | `presentation/InstancePacking.hpp:154`, `capture/ViewRecordingPack.cpp:71` | 80 bytes a part, in place for good, moved ranges sent alone | a word with its look and whether it moves |
| K2 | order | `RenderInstances.cpp:2126`, `resources/IndexResidency.hpp:22` | 4 bytes a slot for the scene and again for the camera, in 3 versions | the camera's half goes |
| K3 | runs | `RendererState.hpp:2581`, `RenderInstances.cpp:1740` | parts that look alike share a draw | runs become the draws of the card |
| K4 | meshes | `MeshTable.hpp:590` | one vertex and one index buffer for all | |
| K5 | groups | `groups/InstanceGroups.hpp:41`, `group-cull.comp`, `group-args.comp` | 48 bytes a point in, rows made on the card, lists for camera, four sun maps and a lamp, levels, size, distance, motion from rows of before | others get a list too (`GroupEye::All` today) |
| K6 | levels of parts | `resources/LodSelection.hpp:236`, `lod-select.comp` | the card picks a level for each part, but rows and pieces of **all** levels are sent each frame: 11.1 MB for one mesh of 163,840 pieces | the kernel picks by row, nothing is sent |
| K7 | hidden things | `RenderOcclusion.cpp`, `occlusion-cull.comp`, `ViewRecordingPack.cpp:653` | two phases, 12 full size depth textures, blockers chosen by size on the processor, camera only, no levels or groups | CS7. The module's `AGENTS.md`: doubled `gbuffer` in two demos |
| K8 | texture detail | `resources/TextureDemand.cpp:20` to 90 | every textured row asks, "near a microsecond" each by its comment: size, distance, 30 frames ahead, a quarter of the detail out of view | the kernel asks |
| K9 | binds | `RenderTypes.hpp:149` | all 16 samplers taken, up to 12 by the material; over 592 bytes pushed a draw | CS8 |
| K10 | rays | `raytrace/RayPoints.hpp:20` | the 16,384 nearest points, as rows made on the processor | owner: path light |
| K11 | wet parts | `ViewRecordingPack.cpp:563`, `RenderInstances.cpp:866` | a part with a `SurfaceWetness` has an image of its own, so a draw of its own. Rain alone gives none | processor case |
| K12 | own paths | `FoliageDevice.hpp:59`, `TerrainDevice.hpp:49`, `GpuBodies.hpp:216` | plants, smooth ground, bodies, each with its cull | nothing |
| K13 | SDL | `mono.vendor/sdl/src/gpu/SDL_sysgpu.h:29`, `mono.vendor/sdl/src/gpu/vulkan/SDL_gpu_vulkan.c:5545` | 8 storage buffers, 16 samplers, 4 uniform blocks a stage; one call holds many indirect draws, Metal loops; no count of draws from a buffer; no table of all textures | |

## Unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | are the 10 ms triangles? | levels or lists first | counted on the processor; on the card: CS1 | under half gone with levels: plan again | 211.1 million, 28 times one a pixel `[M]`; card open |
| U2 | what does a moving eye cost at 131,072 rows, a) in lists, b) in texture asks? | CS4 | CS1 prints both spans, main thread and workers | a) or b) under 0.5 ms in all: that half of CS4 is not built | open; b) is up to 131 ms of work shared by all cores `[G]` |
| U3 | what does listing a million points cost an eye? | all budgets of the huge scene | CS1, and `just bench suite.engine.render.bench.instancegroups` alone on the machine | over 1 ms: 32 sights | open |
| U4 | how many draws and looks have the big worlds? | CS8 | counter `render.draw-calls` in `just bench @big` | under 2,000: CS8 is not built | open |
| U5 | how much is hidden once levels are right? | CS7 | a count in CS7 for the towns | under a fifth of the triangles: passes off | land: hills hide 39 % of the things, 83 of 211 million triangles, but 2 % of the 7.6 million `[M]` |

The land probe tests the top of each thing against the hills only, shapes by hand: read it to a tenth.

## Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| join | shadow pages | here | up to 32 areas and faces with a mask; what counts as moving | here lists, they own maps | before a map is drawn | past the budget, the processor's list |
| join | cluster geometry | here | rows whose look has clusters go to a list of theirs, no draw; the depth picture. **They need CS3 alone** | they own what is inside a mesh | per sight | the look draws whole |
| join | foliage look | here | the depth picture | here | after the blockers | plants draw all |
| join | placement graph, PG8 | here | `Place`; for plants only scale, tint and offset are used | function here, rows there | a number moved | the plant as it was |
| join | path light | here | rows of the nearest points and rocks, later built on the card | they own what a ray meets | late is fine | a ray misses a rock |
| join | texture detail | here | asks by look, 2 or 3 frames late | they own memory | each frame | a jump of the camera asks by row once |
| join | upscaling | here | the row of before of each listed rock | they own motion | with the list | motion of the eye alone |
| link | row | look | a number, never used again within 3 frames | here | when a part changes | the look says "none", nothing is drawn |

Not touched: physics, queries, picking, replication (rows of the card decide nothing), sound, interface, weather, bodies, particles.

## Model

**Rule:** the processor says what exists, the card says which of it an eye draws, and what comes back is late and only tunes detail.

```
part changed  -> its row, its look word            (as today, plus 4 bytes)
rule + eye    -> cells in sight (processor)        -> Place() now and before -> rows, listed
rows, 8 sights at a time -> 4 bits a row and sight -> sums over blocks of 256 -> filed in order -> a draw for each look, level and sight
```

- **A look** is a line of 64 bytes in a table: middle and half size of the mesh, up to four levels with their triangles, hide distance, room for bones and shaders
  that move vertices. It is the `GroupCullKind` of K5, in a buffer and no longer 32 in a pushed block. Bounds come from row and look.
- **Filed in order.** Today's group cull adds to its lists as threads arrive. Ordinary parts can lie in one plane, where the first drawn wins, and
  would flicker. Bits, sums, then filing give the same list on every run.
- **Two ways, one answer.** Plain parts go by the card from 4,096 rows on; below, and without compute, the processor lists as today and stays the reference (E4). Parts with levels go by the card at any count.
- **Room for lists, by count.** All lists of a frame lie in one pool: 8 bytes a row at first, up to 32. The card knows the sums before it files. A sight that does not fit whole draws from the uncut order at the finest level:
  dear, but no hole. It is counted, and the pool doubles for the next frames.
- **Asks for textures.** The same pass keeps, for each look, the finest texels a pixel over **all** its rows, listed or not: row scale included, seen or not (a quarter), now and 30 frames ahead, and the greatest worth. Seven numbers:
  each case of K8 is a least or a most, so it can be taken row by row.

**The processor keeps:** which parts exist, the order of looks, see-through parts from back to front, coats, wet parts (K11), parts whose last level is a billboard, panes of mirrors and doorways, the few thousand rows whose visibility a script asked for, looks past 8,192.

**Materials without a table of all textures.** Sort by look, as today: a draw for each look and level. Maps of depth alone need no material: all their looks share one call (K4). If U4 finds thousands, first the pushed values move into a table by look, so that neighbours with the same
textures share a call. Then pictures of equal size and format under 512 pixels join arrays; larger ones change size as detail streams, so they stay apart.

### Sights

One budget for all plans: **64 sights a frame**, 8 batches of 8. Each has a priority and a mask: still, moving or both.

| order | sight | most |
|---|---|---|
| 1 | cameras of views; the two eyes of a headset are one sight round both | 4 |
| 2 | sun areas with movers, near to far, then the rest | 12 |
| 3 | mirrors, doorways, bent wormholes (six or none), by share of the picture | 20 |
| 4 | lamp faces, by share of the picture | 24 |
| 5 | render cameras, neural captures, impostor bakes | what is left |
| 6 | small maps of far lamps | what is left |

Rows 1 to 4 are 60 at most, so they always fit. Past the budget the processor lists parts as today (`SunCasters`, `LampCasters`, `KeepSeen`), groups draw uncut, and both are counted. A cube is never split.

### Fields

A field has cells of 8 by 8 by 8 things in up to 16 size classes. Each class has things and gaps twice as large as the one before, so each reaches twice as far
and costs no more: 735 billion rocks are 4,010 cells and 2.05 million calls of the rule `[M]`.

- **Rooms.** 786,432 rows for the camera of a view, and as many of before if the rule reads time; 262,144 for any other sight: a map, mirror, doorway or capture. Each room is filled just before its passes and used again by the next view or sight, so Studio's panes and nested
  mirrors need no more. Both eyes share the camera's. Fields are not under the budget of 64, only under their cells.
- **Nothing pops (V9).** A thing grows from nothing to full between the smallest size and 1.25 times it. Each sight has its own smallest size. At 75 % of 16,384 cells, or of the room by the late count, it rises by 1 % a frame, and it falls again under 60 %. After a cut it is set at once from the count of cells.
  Files run from large to small and near to far, so what a sudden rush drops is the smallest and farthest, and is counted.

### Use and avoid

| use | pays when | avoid | because |
|---|---|---|---|
| shared buffers for all lists | always: listing 23 groups went from 0.77 to 0.09 ms `[M]`, notes of that work | a buffer for each group | SDL waits at each new binding |

## Places

| place | what happens |
|---|---|
| plants | own path; may ask the depth picture; `Place` as late step |
| smooth ground | own path; draws first, the best blocker |
| water | its mirror picture is a sight |
| fog, clouds | read shadow maps |
| fur, shells | listed by the processor; fields wear the bare skin |
| skinned | rows as others, with the room `MaySee` gives. In groups and fields they stand at rest |
| glass | parts sorted by the processor. A field's template must be solid; Studio says so |
| mirrors, doorways, wormholes | sights of their own, cut by the hole |
| other worlds | rows and looks by world |
| planets | a ring is a field; ground and life keep their paths |
| parallel rays | the flat sight of `GroupSight` |
| browser, Metal | same kernels, at most 7 storage buffers. `firstInstance` other than zero needs [a feature](https://developer.mozilla.org/en-US/docs/Web/API/GPURenderPassEncoder/drawIndexedIndirect) that `mono.vendor/patches/sdl-browser/webgpu-backend.patch` asks for already |

E1: no light is added. `Courtyard` stays at 0.075 and `MirrorRoom` at 0.427 from the reference in `RasterUpscaled`; other worlds stay to the byte.

## What an author touches

New on `InstanceGroup`: `PlaceShader` (new), a `ShaderScript`; `FieldSize` (new), a box in metres, zero for a group of points; `Spacing` (new) between the smallest things; `SizeClasses` (new), 1 to 16; `SmallestPixels` (new), 1 to 32, 3 by default.

```luau
local belt = Instance.new("InstanceGroup")
belt.FieldSize = Vector3.new(240_000, 2_000, 240_000)
belt.Spacing, belt.SizeClasses, belt.PlaceShader = 5, 10, script.Belt
rockMesh.Parent = belt; belt.Parent = workspace -- an InstanceMesh, as today
```

```glsl
#pragma parameter float speed = 0.2
void Place(inout Placed p) { // p.Cell, p.Number, p.Class, p.Random, p.Time are given
	float away = length(p.Position.xz);
	p.Hidden = away < 40000.0 || away > 120000.0;
	p.Turn = Tumble(p.Random, p.Time * speed);
}
```

One function, three starts: a point of the group, a plant of a layer (PG8), or a chance place in a cell. It writes position, turn, scale, colour, mesh and `Hidden`. It may move a thing by half a cell at most, as
cells are cut to the view before it runs; a check in Studio paints what strays. The group's `CFrame` moves the whole field. Parameters are attributes, so a script moves a million things by one number.

Hooks: records `render.eye` and `render.field` (new) in the family `render` of `docs/hooks.toml`. A render graph can put its own compute node between list and draw.
Studio: counts by sight in the performance panel, a view `Looks` (new) that paints each draw its own colour, a warning for a template over 500 triangles at its last level. The escape menu gets nothing new.

## Ladder

The ring at 2560x1440, counts of the probe `[M]` with 4 pixels a triangle and 20 at least. CS9 hands two rows to [frame budget](frame-budget.md): `field.pixels` (3, 4, 6) and `field.shadows` (on, off), with ms and error.

| smallest | rocks listed | triangles | cells |
|---|---|---|---|
| 2 pixels, by D2 only | 1,988,780 | 41.0 million | 9,883 |
| 3 pixels, default | 683,109 | 14.9 million | 4,010 |
| 4 pixels | 317,798 | 7.5 million | 2,246 |

## Placement

| data | lives | who marks change | crosses, bytes a frame | decides or only shown |
|---|---|---|---|---|
| rows, look words | card, by world | part changed | 84 a changed part | shown |
| look table | card, 8,192 lines at most | mesh, levels or material changed | 64 a line | shown |
| bits, lists, arguments | card | each frame | 0 | shown |
| sights | pushed | each frame | 240 each | shown |
| cells | made by the processor | eye or field moved | 8 a cell, 128 KB at most | shown |
| asks | card, copied back | each frame | 32 a look, 262 KB at most | shown |
| nearest rocks for rays | card, copied back | a near cell changed | 1.3 MB for 16,384 rows | shown |

**Memory** at 1,048,576 parts, MB: rows 83.9, order 3 x 4.2 = 12.6, look words 4.2, bits 4.2, lists 8.4 up to 33.6, arguments 20 bytes a draw and sight: 0.8 for 1,000 draws in 40 sights, 21.0 at most for 16,384 in 64. Sum 114, at most 159. Today rows and
twice the order: 109.1. Ring: rooms 62.9 + 21.0, their lists 4.2, bits of 16,384 cells 4.2: 92.3, and 62.9 of before: 155.2.

| stage | thread or queue | may wait for | grain |
|---|---|---|---|
| looks, cells | jobs | rows of the frame | 256 rows, a size class |
| lists | card, before the first pass that draws | uploads | 64 rows |

## Instruments

| counter or span | at which dispatch point | unit | proves |
|---|---|---|---|
| `card.rows.listed`, `card.triangles`, by sight | copied back late | count | who draws what |
| `card.sights`, `.processor`, `.uncut` | when sights are chosen; late | count | the budget and the pool hold |
| `card.field.cells`, `.rows`, `.dropped` | cells, list | count | room |
| `card.hidden` | second pass | count | CS7 pays |
| spans `card.list`, `card.field`, `card.hidden` | the kernels | ms | budgets |

All are (new), always counted, timed only in `ProfilingTier::Full`. Every picture test below also fails when `card.rows.listed` is 0.

## Goes away

| old part | keep, modernise, replace, delete | proof | in slice |
|---|---|---|---|
| processor lists | keep under 4,096 rows and past 64 sights | P5 | CS4 |
| `GroupCullKind` pushed, lists by arrival order | replace | P5 | CS3 |
| `GroupEye::All` for mirrors, doorways, captures | delete but past the budget | P3 | CS2 |
| the plan of K6, and its use of `MeshCluster` | replace; cluster geometry deletes the pieces | P4 | CS3 |
| texture asks by row while the eye moves | replace | P8 | CS4 |
| `RenderOcclusion.cpp`, `occlusion-cull.comp`, `occlusion-args.comp`, `culling = "occlusion"` | delete; the depth picture stays, whatever CS7 finds | P13 | CS7 |

## Slices

| id | what | done when | command | cost limit | stop when |
|---|---|---|---|---|---|
| CS1 | a bench of `WideLand` as parts, as parts with levels, and as one `InstanceGroup` of its 24 kinds with levels, for 4,001, 131,072 and 1,048,576 things, eye still and moving | P1: prints draws, triangles, card ms by pass, main thread and worker ms by span. P2: U1, U2 and U3 have their answers here | `just bench suite.engine.render.bench.cardscene` (new) | no engine code | levels save under half of `gbuffer`: plan again |
| CS2 | budget of 64 sights with priority and mask; group lists for mirrors, doorways, captures, bakes | P3: 100,000 points round `MirrorRoom`: the mirror lists under a tenth, same picture to the byte; with 70 sights asked, 64 are listed in order and 6 counted, no hole | `just render-check "[groups]"` | 16 KB pushed | the lists cost more than they save there: camera, sun and lamps only |
| CS3, needs CS1 | look table, look words, bits, sums, filing, pool; parts **with levels** and with clusters, all sights | P4: a mesh of 163,840 pieces sends 0 bytes a frame, eye moving, and the levels picked are today's. P5: 12 fixed captures of built-in worlds, card way refused and allowed: lists equal but for rows within 1 mm or 0.01 pixel of a limit, 100 runs alike, pictures same to the byte. A pool too small by half: same picture | `just render-check "[card-scene]"` (new), `just test-e2e` | 0.5 ms a camera at 1,048,576 rows | not dropped: clusters stand on it. Over 1 ms: 32 sights |
| CS4, needs CS1 and CS3 | a) plain parts, camera, maps, captures. b) asks for textures by look | a) P6: busy scene, eye moving: cull and order under 0.2 ms of main thread, read from the bench; P5 again with plain parts. P7: small scene within 3 %. b) P8: asks under 0.1 ms in all; in a flight with a turn and rows of ten sizes, each texture is at the level of today or finer after 3 frames | `just bench suite.engine.render.bench.cardscene` (new), `just render-check "[card-scene]"` (new) | 262 KB back | U2 a) or b), each half alone. Then CS3 stands, and plain parts or asks stay on the processor |
| CS5 | `PlaceShader` on points | P9: one number moves 1,000,000 points with 0 points sent, motion right to 0.1 pixel. P10: a hash of the world is the same with it on and off | `just render-check "[card-scene]"` (new) | 0.5 ms | U3 over 1 ms |
| CS6 | fields, a demo of the ring | P11: against the same 20,000 rocks as parts: as close as `InstanceGroupPicture.cpp` asks of points. P12: the ring: 4,010 cells within 1 in 100, 4 ms. A flight that comes 2 % nearer a frame: each rock is under 1 pixel in its first frame, also where cells pass 16,384; mirror and second view hold the belt | `just render-check "[card-scene]"` (new), `just bench suite.engine.render.bench.cardscene` (new) | 92 MB, 155 moving | 8 ms at 4 pixels |
| CS7 | a depth picture at half size (4.9 MB a camera), made when somebody asks. Two passes: draw what that of the last frame lets through, make it new, test the rest, draw what is new; parts, groups and fields alike | P13: a wall before 100,000 parts: under 1,000 drawn, same picture to the byte also in the frame the wall goes. P14: frame time of `link.streamedtown` and `demo.oasis` not up by 3 % | `just render-check "[card-scene]"` (new), `just bench link.streamedtown`, `just bench demo.oasis` | 0.3 ms with nothing hidden | saves under a fifth of `gbuffer` in every big world: the two passes go, the depth picture stays |
| CS8 | values by look in a table, many draws a call, small textures in arrays | P15: recording under 1 ms for 8,192 looks | `just bench suite.engine.render.bench.cardscene` (new) | 1 storage buffer | U4 under 2,000 draws: not built |
| CS9 | three rounds of optimisation against the goal's table, then prune this page; lever rows to frame budget | P16: each budget met, or its number and reason here; both rows have ms and error | `just bench suite.engine.render.bench.cardscene` (new), `just bench @big` | - | a round gains under 3 % |

Ranges: `Spacing` 0.01 to 100,000 m, 10 by default; `FieldSize` 0 to 1,048,576 m, where a float steps by 6 cm at the rim. Not finite is refused, `Spacing` 0 draws nothing and warns. The walk: in Studio a person adds an `InstanceGroup` and a rock as template, sets three numbers and sees a belt; writes `Place`,
sees rocks tumble; opens a second view; saves, loads, plays and flies through.

## Not doing

Crowds with bones, collision with fields, meshing of block worlds, moving plants or ground into these lists, and what the joins give to others.

## Tried and rejected

| idea | number | why | reopen when |
|---|---|---|---|
| hidden things as in K7 | `gbuffer` doubled in Oasis and StreamedTown | blockers by size, rows sent each frame, a second pass that loads all targets | CS7 changes all three |
| keeping the rows of a field | a turn makes up to 2 million in a frame | spikes, and state that two views fight over | a rule costs over 2 ms |
| a patch for a table of all textures | none measured | three backends to patch, none for the browser (`mono.vendor/sdl/include/SDL3/SDL_gpu.h:179`) | over 4,000 draws a view after CS8 |
