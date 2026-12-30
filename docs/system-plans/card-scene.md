# Card scene plan

**Status: proposed for v0.29.** Branch: faster, with one new part (fields). Checked against `ff3c16521` on 2026-12-31. "The card" is the graphics card.

## Goal

A world of a million things costs the processor nothing when only the eye moves, every view draws only what it sees, and a script can fill
the sky with a billion rocks in ten lines.

| budget | small | busy | huge |
|---|---|---|---|
| scene | 4,001 parts, a quarter moving, 1280x720 | 131,072 things on 16 km, 1280x720 | 1,048,576 parts, and a ring of 7.35e11 rocks, 2560x1440 |
| card, whole frame in `RasterUpscaled` | today 0.26 ms, stays under 0.28 `[G]` | today 13.8 ms, under 5.5 with levels `[G]` | listing the parts for the camera 0.5 ms, the ring 4 ms with its drawing `[G]` |
| main thread for listing and texture asks, eye moving | not above today `[G]` | 0.5 ms `[G]`, today unknown (U2) | 1 ms `[G]` |
| sent a frame | 1,000 moved rows of 80 bytes: 80 KB, as today | moved rows and 240 bytes an eye, 2.9 KB for 12 eyes | the same, and 32 KB of cells for the ring |
| card memory | as today | 15.7 MB, of it 11 today | parts 126 MB, of it 88 today. Ring 84 MB, 147 while its rocks move |

Today's times are of an RTX 4090, `docs/engine/RENDERING_PRESETS.md:60`. The others are targets.

Real uses: an imported place of 150,000 parts seen from its edge; a belt of asteroids behind `Space Demo`.

References. The renderer behind Nanite keeps the scene on the card, writes only what changed, lists each view in one dispatch and
draws twice against hidden things ([slides, 2021](https://advances.realtimerendering.com/s2021/Karis_Nanite_SIGGRAPH_Advances_2021_final.pdf)):
896,322 things in, 3,668 left, 25 million triangles, 2.5 ms at about 2496x1404 `[W]`. An earlier one listed 250,000 moving things
in 0.28 and 0.26 ms on an Xbox One with 0.2 ms of processor
([slides, 2015](https://advances.realtimerendering.com/s2015/aaltonenhaar_siggraph2015_combined_final_footer_220dpi.pdf)) `[W]`. The Live Nanite film shows
476 billion asteroids at 200 frames a second on its label, and no word on how `[W]`. Clusters are the work of [cluster geometry](light-features.md).

## The hole

Smaller than the roadmap line says. Rows that stay on the card, sending only what moved, lists by eye, indirect draws, levels chosen by the
card and one buffer for all meshes **exist** (K1 to K6). What is missing:

1. Ordinary parts are listed on the processor, and while the eye moves each row is read again for texture detail (K8).
2. Mirrors, doorways and captures draw **every** point of a group (K5).
3. Nothing makes rows from a rule; a group ends at 1,048,576 points that somebody sent.
4. The passes against hidden things exist, are off, and were slower (K7).

And one thing the roadmap line has wrong: the 10 ms of the busy scene are most likely triangles and not rows. A probe that builds the same land counts 30,807
things in view, **211 million triangles**, 7.6 million if each covered a pixel `[M]`. None of its meshes has a level. Lists alone cannot fix that.

## Decisions for you

| # | question | recommended | if not |
|---|---|---|---|
| D1 | May a dense mesh without levels get them by itself? | No. Studio warns, automatic levels stay a choice, and clusters solve it later without a visible step | on for meshes over 5,000 triangles: old worlds get faster and look a little different (E4) |
| D2 | How small may a rock of a field be drawn? | 3 pixels: 0.68 million rocks, 15 million triangles in the ring. Below that a game puts a dust texture or fog | 2 pixels: 1.99 million and 41 million, about three times the cost and 105 MB more |
| D3 | Can a player hit or pick a rock of a field? | No, it is a picture. A script that needs one makes a part and hides the rock by its cell and number | collision by rule needs the same rule on the server, a plan of its own |

Assumed: fields save as their properties, never as rows. A device without compute shows no fields and draws parts as today. No patch of SDL. The picture of a
world without fields does not change.

## Known

| # | part | where | gives | must change |
|---|---|---|---|---|
| K1 | rows | `presentation/InstancePacking.hpp:154`, `capture/ViewRecordingPack.cpp:71` | 80 bytes a part, in place for good, moved ranges sent alone, up to 4,096 followed one by one (178) | a word that says which look a row has |
| K2 | order | `RenderInstances.cpp:2126` | 4 bytes a slot, a version for each frame in flight, made on the processor from the cull | made on the card for big views |
| K3 | runs | `RendererState.hpp:2581`, `RenderInstances.cpp:1740` | parts that look alike share a draw | the runs become the draws of the card |
| K4 | meshes | `MeshTable.hpp:590` | one vertex and one index buffer for all | |
| K5 | groups | `groups/InstanceGroups.hpp:41`, `group-cull.comp`, `group-args.comp` | 48 bytes a point in, rows made on the card, a list for camera, four sun maps and a lamp, four levels, size, distance; motion from rows of before | eyes for mirrors, doorways, captures (`GroupEye::All` today) |
| K6 | levels of parts | `RenderLod.cpp`, `resources/LodSelection.hpp` | the processor picks; dense ones by clusters on the card; the plan is sent again each frame | the kernel of K5 picks |
| K7 | hidden things | `RenderOcclusion.cpp`, `occlusion-cull.comp`, `ViewRecordingPack.cpp:653` | two phases, 12 textures of full size, blockers chosen by size on the processor (`OCCLUDER_SCORE` 0.1), camera only, parts with levels and groups left out | see CS7. `mono.engine/render/AGENTS.md`: doubled `gbuffer` in two demos and saved nothing |
| K8 | texture detail | `resources/TextureDemand.cpp:34` | every row with a texture asks, "near a microsecond" each by its comment, again in each frame the eye moves | asks by look, not by row |
| K9 | binds | `RenderTypes.hpp:149` | all 16 samplers taken, up to 12 by the material; over 592 bytes of values pushed a draw; `layers:` sets make texture arrays | CS8, only if draws prove it |
| K10 | rays | `raytrace/RayPoints.hpp:20` | the 16,384 nearest points, as rows made on the processor | owner: path light |
| K11 | own paths | `FoliageDevice.hpp:59`, `TerrainDevice.hpp:49`, `GpuBodies.hpp:216` | 8,388,608 plants, 44,000,000 vertices of ground, 131,072 awake bodies, each with its cull | nothing; they may read the depth of CS7 |
| K12 | costs seen | `ViewRecordingPack.cpp:382`, `docs/engine/SCATTER.md:329` | 10.9 ms on one thread to look up 100,000 rows; a frame of 65,536 plain balls 8.1 ms on the processor, 2.5 on the card | |
| K13 | SDL | `mono.vendor/sdl/src/gpu/SDL_sysgpu.h:29`, `mono.vendor/sdl/src/gpu/vulkan/SDL_gpu_vulkan.c:5545` | 8 storage buffers, 16 samplers, 4 uniform blocks a stage; one call can hold many indirect draws (Vulkan, D3D12), Metal loops; the count of draws is not read from a buffer; no table of all textures | |

## Unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | are the 10 ms triangles? | decides if levels or lists come first | count on the processor: done. On the card: CS1 | under half gone with levels: draw calls or pixels, plan again | 211.1 million in view, 28 times more than one a pixel `[M]`; card open |
| U2 | what does a moving eye cost the main thread and the workers at 131,072 rows? | CS3 and CS4 stand on it | CS1 prints the spans of cull, order, texture detail | under 0.5 ms in all: drop CS3, keep the rest | open; 131,072 rows at a microsecond are 131 ms of work shared by all cores `[G]` |
| U3 | what does listing a million points cost an eye? | all budgets of the huge scene | `just bench suite.engine.render.bench.instancegroups`, alone on the machine | over 1 ms: cells first, then points | open |
| U4 | how many draws and looks have the big worlds? | binds | counter `render.draw-calls` in `just bench @big` | under 2,000 everywhere: CS8 is not built | open |
| U5 | how much is hidden once levels are right? | CS7 | CS1 for the land; a count in CS7 for the towns | under a fifth of the triangles: leave it off | land: hills hide 39 % of the things, 83 of 211 million triangles, but 2 % of the 7.6 million `[M]` |

The land probe tests the top of each thing against the hills only, with the sizes of shapes by hand: read it to a tenth.

## Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| join | shadow pages | here | up to 16 sights a frame; lists come back in buffers | here lists, they own maps | before a map is drawn | the seventeenth takes the uncut list, as today, and is counted |
| join | cluster geometry | here | rows whose look has clusters go to a list of theirs and get no draw | they own what is inside a mesh | per eye | the look draws whole |
| join | placement graph, PG8 | here | the function `Place`; for plants only scale, tint and offset are used | function here, rows there | a number moved | the plant as it was |
| join | path light | here | rows of the nearest points and rocks, later built on the card | they own what a ray meets | late is fine | a ray misses a rock |
| join | texture detail | here | nearest depth of each look, read 2 or 3 frames late | they own memory | each frame | a level coarser for 3 frames; a jump of the camera asks by row once |
| join | upscaling | here | the row of before of each listed rock | they own motion | with the list | motion of the eye alone |
| join | frame budget | here | the ladder below | they pick the step | when late | first step |
| link | row | look | a word in 32 bits, never used again within 3 frames | here | when a part changes | the look says "none", nothing is drawn |

Not touched: physics, queries, picking, replication (rows of the card decide nothing), sound, interface, plants, smooth ground, bodies, particles.

## Model

**Rule:** the processor says what exists, the card says which of it an eye draws, and what comes back is late and only tunes detail.

```
part changed -> its row, its look word          (as today, plus 4 bytes)
rule + eye   -> cells in sight (processor)      -> Place() twice, now and before -> rows
rows + sight -> bit and level for each place    -> sums over blocks of 256 -> filed in order -> one indirect draw a look and level
```

- **A look** is a line of 64 bytes in a table: middle and half size of the mesh, up to four levels with their triangles, hide distance, room for bones and shaders
  that move vertices. It is the `GroupCullKind` of K5, in a buffer and no longer 32 in a pushed block. Bounds come from the row and the look, so no row carries a box.
- **Filed in order.** Today's group cull adds to its lists in whatever order threads arrive. Ordinary parts can lie in one plane, where the first drawn wins, so
  that would flicker. Bits, sums, then filing give the same list on every run.
- **Two ways, one answer.** Under 4,096 rows the processor lists as today, and it stays the reference (E4). Both use one text of the test in GLSL and
  C++, checked list against list.
- **A field** has cells of 8 by 8 by 8 things in up to 16 size classes. Each class has things and gaps twice as large as the one before, so each reaches twice as far
  and costs no more: 735 billion rocks are 4,010 cells and 2.05 million calls of the rule `[M]`. Nothing is kept but the list, so a turn of the head costs nothing
  more, and the same eye at the same time sees the same rocks.
- **Room by count.** The processor knows the cells before the card runs. Over 16,384 cells it raises the smallest size for that frame, and rows past the room fall off the end,
  where the smallest far ones are. No clock decides.

**Materials without a table of all textures.** Sort by look, as today: a draw for each look and level. If U4 finds thousands, first the pushed values move into a table by look, so that neighbours with the same
textures share one call with many draws (K4, K13). Then pictures of equal size and format under 512 pixels join arrays; larger ones change their size as detail streams, so they stay apart. An atlas loses because it breaks repeats and mips.

**What stays on the processor:** which parts exist, the order of looks, see-through parts from back to front, coats, panes of mirrors and doorways, the few thousand rows whose visibility a script asked for, and any view under 4,096 rows.

### Use and avoid

| use | pays when | avoid | because |
|---|---|---|---|
| shared buffers for all lists | always: listing 23 groups went from 0.77 to 0.09 ms `[M]`, notes of that work | a buffer for each group | SDL waits at each new binding |

## Places

| place | what happens |
|---|---|
| plants | own path; ask the depth of CS7; `Place` as late step |
| smooth ground | own path; draws first, so it is the best blocker |
| water | its mirror picture is an eye like others |
| fog, clouds | read shadow maps, nothing new. |
| fur, shells | listed by the processor as now; fields wear the bare skin |
| skinned | rows as others, with room of twice the box as `MaySee` has. In groups and fields they stand at rest |
| glass | parts sorted by the processor. A field's template must be solid; Studio says so |
| mirrors | a list of their own (CS2) |
| doorways, wormholes | the same, cut by the hole; a bent wormhole's cube has six sights |
| other worlds | rows and looks by world, as K1 |
| planets | a ring is a field; ground and life keep their paths |
| parallel rays | an even camera uses the flat sight of `GroupSight` |
| browser, Metal | same kernels: at most 6 storage buffers. `firstInstance` other than zero needs [a feature](https://developer.mozilla.org/en-US/docs/Web/API/GPURenderPassEncoder/drawIndexedIndirect) that `mono.vendor/patches/sdl-browser/webgpu-backend.patch` asks for already. Many draws in a call are a loop there |

E1: this plan adds no light. `Courtyard` of `Lighting` stays at 0.075 and `MirrorRoom` at 0.427 from the reference in `RasterUpscaled`, and `Oasis`, `Concert` and `Planet` stay as they are to the byte.

## What an author touches

New on `InstanceGroup`: `PlaceShader` (new), a `ShaderScript`; `FieldSize` (new), a box in metres, zero for a group of points; `Spacing` (new) between the smallest things; `SizeClasses` (new), 1 to 16; `SmallestPixels` (new), 1 to 32, 3 by default.
`InstanceMesh` and its `Template` say what stands there, as today.

```luau
local belt = Instance.new("InstanceGroup")
belt.FieldSize = Vector3.new(240_000, 2_000, 240_000)
belt.Spacing, belt.SizeClasses, belt.PlaceShader = 5, 10, script.Belt
rockMesh.Parent = belt; belt.Parent = workspace
```

```glsl
#pragma parameter float speed = 0.2
void Place(inout Placed p) { // p.Cell, p.Number, p.Class, p.Random, p.Time are given
	float away = length(p.Position.xz);
	p.Hidden = away < 40000.0 || away > 120000.0;
	p.Turn = Tumble(p.Random, p.Time * speed);
}
```

One function, three starts: a point of the group, a plant of a layer (PG8), or a chance place in a cell. It writes position, turn, scale, colour, mesh and `Hidden`. A rule may move a thing by half a cell at most, as
cells are cut to the view before it runs; a check in Studio paints what strays. The group's `CFrame` turns or moves the whole field. A field of blocks hides those whose six neighbours are full. Parameters are attributes, so a script moves a million things by one number.

Hooks: records `render.eye` and `render.field` (new) in the family `render` of `docs/hooks.toml`: eye, rows, listed, hidden, draws, cells. To replace a step, a render graph puts its own compute node between list and draw.
Studio: counts by eye in the performance panel, a view `Looks` (new) that paints each draw its own colour, a warning for a template over 500 triangles at its last level. Players see nothing new in the escape menu; its quality row moves the ladder.

## Ladder

For the ring at 2560x1440. Counts are of the probe `[M]`, with 4 pixels a triangle and 20 at least; ms and error are measured in CS6.

| step | rocks listed | triangles | cells | error |
|---|---|---|---|---|
| 2 pixels | 1,988,780 | 41.0 million | 9,883 | needs room for 2,097,152 |
| 3 pixels (default) | 683,109 | 14.9 million | 4,010 | wanted under 0.002 from 2 pixels |
| 4 pixels | 317,798 | 7.5 million | 2,246 | |

Last lever: no shadows of fields.

## Placement

| data | lives | who marks change | crosses, bytes a frame | decides or only shown |
|---|---|---|---|---|
| rows | card, by world | part changed | 80 a moved part | shown |
| look word | card | look changed | 4 a changed part | shown |
| look table | card, 8,192 lines at most | mesh, levels or material changed | 64 a line | shown |
| lists | card: 4 bytes a row, six and one shared by all captures and pages | each frame | 0 | shown |
| sight | pushed | each frame | 240 an eye | shown |
| cells | made by the processor | eye or field moved | 8 a cell, 128 KB at most | shown |
| rows of a field | card: 786,432 for the camera, 262,144 shared by maps | each frame | 0 | shown |
| nearest depth of a look | card, copied back | each frame | 8 a look back, 64 KB at most | shown |
| nearest rocks for rays | card, copied back when a near cell changes | cells | 1.3 MB back, for 16,384 rows | shown |

For 1,048,576 parts: rows 83.9 MB, order 4.2, look word 4.2, bits and levels 4.2, lists 7 x 4.2 = 29.4: 125.9 MB. A look past 8,192 is listed by the processor.

| stage | thread or queue | may wait for | grain |
|---|---|---|---|
| looks, cells | jobs | rows of the frame | 256 rows, a size class |
| list for each eye | card, before the first pass that draws | uploads | 64 places |

## Instruments

| counter or span | at which dispatch point | unit | proves |
|---|---|---|---|
| `card.rows.listed`, `.tested`, by eye | copied back late | count | who draws what |
| `card.triangles`, by eye | the same | count | levels work |
| `card.hidden` | second pass | count | CS7 pays |
| `card.field.cells`, `.rows`, `.dropped` | cells, list | count | room |
| spans `card.list`, `card.field`, `card.hidden` | the kernels | ms | budgets |

All are (new), always counted, timed only in `ProfilingTier::Full`. Every picture test below also fails when `card.rows.listed` is 0, so it cannot pass with the new way off.

## Goes away

| old part | keep, modernise, replace, delete | proof | in slice |
|---|---|---|---|
| processor lists | keep under 4,096 rows, as reference | P5 | CS3 |
| `GroupCullKind` pushed, lists by arrival order | replace | P3, P5 | CS3 |
| `GroupEye::All` for mirrors, doorways, captures | delete but for a seventeenth sight | P3 | CS2 |
| a plan of levels sent each frame (K6) | replace; the cluster part goes to cluster geometry | P7 | CS4 |
| texture asks by row while the eye moves | replace | P8 | CS4 |
| `RenderOcclusion.cpp`, `occlusion-cull.comp`, `occlusion-args.comp` | replace, or delete with the parameter if CS7 stops | P13 | CS7 |

## Slices

| id | what | done when | command | cost limit | stop when |
|---|---|---|---|---|---|
| CS1 | a bench of `WideLand` as parts, as parts with levels, and as one `InstanceGroup` of its 24 kinds with levels, for 4,001, 131,072 and 1,048,576 things, eye still and moving | P1: prints draws, triangles, card ms by pass, main thread and worker ms by span. P2: U1, U2 and U3 have their answers here | `just bench suite.engine.render.bench.cardscene` (new) | one file, no engine code | levels save under half of `gbuffer`: plan again |
| CS2 | sights for mirrors, doorways, captures and impostor bakes | P3: 100,000 points round `MirrorRoom`: the mirror lists under a tenth, same picture to the byte | `just render-check "[groups]"` | 16 sights | the lists cost more than they save there |
| CS3 | looks in a table, bits, sums, filing; parts for the camera, then maps, then captures | P4: the busy scene, eye moving: cull and order under 0.2 ms of main thread. P5: lists equal the processor's but for rows within 1 mm or 0.01 pixel of a limit, same on 100 runs, and the pictures of `just bench @big` worlds same to the byte. P6: small scene no slower | `just render-check "[card-scene]"` (new) | 0.5 ms of card for 1,048,576 rows an eye | U2 under 0.5 ms today, or the card pays more than the processor saves |
| CS4 | levels by the kernel; nearest depth by look for textures | P7: 131,072 parts with levels send 0 bytes for them with the eye moving. P8: texture detail under 0.1 ms of main and worker time, and every texture at the level of today after 3 frames | `just render-check "[card-scene]"` (new) | 64 KB back | more than 1 in 100 textures a level off after 3 frames |
| CS5 | `PlaceShader` on points | P9: one number moves 1,000,000 points with 0 points sent, motion right to 0.1 pixel. P10: a hash of the world is the same with it on and off | `just render-check "[card-scene]"` (new) | 0.5 ms | U3 over 1 ms |
| CS6 | fields: cells, classes, shadows, rays, a demo of the ring | P11: against the same rocks as parts, 20,000 of them: as close as `InstanceGroupPicture.cpp` asks of points today. P12: the ring of 7.35e11: 4,010 cells within 1 in 100, 4 ms, no rock first seen over 4 pixels wide in a flight of 60 s | `just render-check "[card-scene]"` (new), `just bench suite.engine.render.bench.cardscene` (new) | 84 MB, 147 moving | 8 ms at 4 pixels |
| CS7 | two passes: draw what the depth of the last frame lets through, make a new one at half size (4.9 MB an eye), test the rest, draw what is new. One list for parts, groups and fields; plants may ask | P13: a wall before 100,000 parts: under 1,000 drawn, same picture to the byte also in the frame the wall goes. P14: `StreamedTown` and `Oasis` no slower | `just render-check "[card-scene]"` (new), `just bench @big` | 0.3 ms with nothing hidden | saves under a fifth of `gbuffer` in every big world: delete it and K7 |
| CS8 | values by look in a table, many draws a call, small textures in arrays | P15: recording under 1 ms for 8,192 looks | `just bench suite.engine.render.bench.cardscene` (new) | 1 storage buffer | U4 under 2,000 draws: not built |
| CS9 | three rounds of optimisation against the goal's table, then prune this page | P16: each budget met, or its number and reason here | `just bench suite.engine.render.bench.cardscene` (new), `just bench @big` | - | a round gains under 3 % |

Ranges: `Spacing` 0.01 to 100,000 m, 10 by default; `FieldSize` 0 to 1,048,576 m, where a float steps by 6 cm at the rim. Not finite is refused, `Spacing` 0 draws nothing and warns. The walk: in Studio a person puts in an `InstanceGroup`, a rock as template, sets three numbers and sees a belt; writes `Place`,
sees rocks tumble; opens a second view; saves, loads, plays, and flies through.

## Not doing

Clusters and streaming of meshes, shadow maps, a scene for rays, crowds with bones, collision with fields, meshing of block worlds, moving plants or ground into these lists.

## Tried and rejected

| idea | number | why | reopen when |
|---|---|---|---|
| hidden things as in K7 | `gbuffer` doubled in Oasis and StreamedTown | blockers by size, plan and rows sent each frame, a second pass that loads all targets | CS7 changes all three; its stop rule is the last word |
| one group for plants, bodies and particles | chosen apart | each cull knows its own thing | two of them need the same new part |
| keeping the rows of a field and making only new cells | a turn makes up to 2 million in a frame | spikes, and state that two views fight over | a rule costs over 2 ms |
| a patch for a table of all textures | none measured | three backends to patch and none for the browser; SDL names no plan for such features (`mono.vendor/sdl/include/SDL3/SDL_gpu.h:179`) | over 4,000 draws a view after CS8 |
