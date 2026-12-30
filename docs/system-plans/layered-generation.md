# Layered generation plan

**Status: proposed.** Branch: new. Checked against `3894cd540` on 2026-12-31. Rules V1 to V10 are those of the
[video features page](video-features.md).

Tags: `[M]` measured for this plan, `[calc]` worked out, `[W]` a page or paper, `[U]` asked for, `[G]` a guess with a probe. All of Known is `[C]`, read in the code.

## Goal

A world without an edge, made as you come near: mountains cut by water, rivers that join, places, and paths that lead from one to
the next. Any other data can be a layer too. It is the same on every machine and at each return `[U]`.

All limits are targets. `release`, 2560 by 1440, Ryzen 9 9900X, RTX 4090, one player.

| budget | limit | scene | today |
|---|---|---|---|
| still viewer | 0 chunks started, 0 bytes sent to the card, under 0.01 ms | the shipped stack of layers | no such stack |
| owner thread | 0.3 ms a frame | flying at 83 m/s (300 km/h), 100 m up | the same |
| behind | ground never over 1 level coarser than wanted for over 1 s | the same, 10 minutes | flat ground does not measure it |
| background work | 2 workers | the same | 0.6 `[calc]` |
| from nothing to whole ground | 3 s | 2 m up | not measured |

**Sizes (V2)**, in rows held (places, points of paths, spawns), at 64 B a row:

| rows | owner thread, moving | memory | past the last line |
|---|---|---|---|
| 1,000 | 0.05 ms | 1 MB | |
| 100,000 | 0.1 ms | 10 MB | |
| 1,000,000 | 0.3 ms | 96 MB | the furthest chunks go. Counted, and said once in the log |

All layers of a world together: 256 MB on a client, 512 MB on a server, 16,384 chunks.

## Decisions for you

| # | question | recommended | if not |
|---|---|---|---|
| D1 | Do endless lands get real rivers? | yes, each valley drains to the next, down to a lake or the sea (L5) | gullies only, as in the forest video: L5 goes, and the water video is not met |
| D2 | Layers on round planets? | only places and paths (L10). The planet's map already has its rivers | a second way to make the same valleys |
| D3 | Somebody jumps to land that is not made yet | they are held in place, up to 3 s | coarse ground at once, which moves under their feet as it gets finer |
| D4 | An engine update makes better land | a saved world keeps its land; new worlds get the new one | hills move under houses that players built |

Assumed, say if wrong: only edits are saved, and `Island`, `Isles`, `Hills` and planets stay to the bit. A cheater can work out what a client makes, so secrets go into `Server` layers.

## Known

| # | part | where | gives | must change |
|---|---|---|---|---|
| K1 | a kernel for regions | `mono.engine/procedural/include/engine/procedural/Region.hpp:308` | `GenerateRegion`: one owner a cell, a halo, whole numbers, edits by id, seeds from names (`CounterWord`) | makes forest villages alone. Its module becomes the layers' kernel |
| K3 | the queue behind `ProceduralService` | `mono.engine/script/include/engine/script/ProceduralJobs.hpp:76` | 64 regions, 8 requests, each published by hand | replaced in L10 |
| K4 | graphs | `mono.engine/ang/include/engine/ang/Runner.hpp` | the `Tick` domain, budgets, cancel, `RunTimeline` | nothing |
| K5 | tasks | `mono.engine/parallel/include/engine/parallel/Tasks.hpp:70` | `TaskLane::Background` on half of the pool, in the order of starting, `CancelFlag` | no priorities: the planner keeps the order |
| K6 | the ground's function | `mono.engine/scene/include/engine/scene/terrain/TerrainVolume.hpp:269` | `TerrainGround`: one place a call, in doubles | a call for a batch |
| K7 | wear without a simulation **exists** | `Furrows` in `mono.engine/scene/src/terrain/GroundNoise.hpp:106` | furrows down the slope, each octave steered by the last: 6 on `Island`, 3 on `Isles` | written into two generators; no mask, no map of ridges, no sliders |
| K8 | rain | `mono.engine/scene/src/terrain/IsleMap.cpp:37` | flood, drain, balance, creep, coarse to fine in 44, 14 and 6 rounds | one island; keeps no flow, makes no deposit |
| K9 | rivers | `mono.engine/scene/include/engine/scene/terrain/RiverNetwork.hpp:52` | one network a world, within 75,008 m of zero, floats | cannot be endless |
| K10 | roads and pads | `mono.engine/scene/include/engine/scene/terrain/TerrainWorks.hpp:80` | cut and fill, bridges, cover | within 75,000 m, 256 roads a world, floats, made whole |
| K11 | levels | `mono.engine/scene/include/engine/scene/terrain/TerrainSurface.hpp:50` | closed ground, as two levels read equal samples; a vertex slides to its parent | a height that depends on the level, U4 |
| K12 | ground for bodies | `mono.engine/scene/src/terrain/TerrainStreaming.hpp:39` | bodies on a planet without its map wait (`AwaitsGround`) | nothing |
| K13 | who wants what | `mono.engine/world/include/engine/world/CellDemand.hpp:113` | `InterestSource`: players, cameras, windows of wormholes | nothing |
| K15 | paths by cost | `builtin_demos/SurvivalIsles/libraries/IslePlan/init.luau:778` | cheapest way over a slope, old roads at 0.35 of the price | a script, for one island |

**Coordinates.** Ground is worked out in doubles from whole corners, to 134,217 km at 1 m (`TERRAIN_LATTICE_REACH` in
`mono.engine/scene/src/terrain/TerrainVolume.cpp:25`), 16 times the 8,000 km of the video. The origin follows players in whole steps
(`mono.engine/world/include/engine/world/WorldOrigin.hpp:36`). What is missing:

- roads and rivers are floats within 75 km (K9, K10). At 8,000 km a float steps by half a metre;
- the origin follows by itself only beside a planet (`mono.engine/scene/src/streaming/WorldOrigin.cpp:418`), and weather holds it still;
- one world has one origin: players 100 km apart see steps of 8 mm (P13 of the [planets plan](PLAN-procedural-planets.md)).

## Unknown

U1 to U3: a program of its own, `g++ -O2`, no fused products, one thread's own time, desktop load 65.

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | can the CPU keep up with wear on each height? | the forest video moved it to the card | time `Furrows` with a mask on noise with its slope | over 5 µs a place: ask for the card again | **yes** `[M]`: 0.2 µs without, 0.6 with 3 octaves, 1.1 with 6, no slower at 8,000 km. A chunk's key with steps of 1/256 m gives the same bits there |
| U2 | does a halo make rain agree on two tiles? | it is the obvious way | rain on two tiles of 2.6 km at 16 m cells, each draining at its edges, compare the shared one | under 0.5 m: use it | **no** `[M]`: 183 m apart on average with a halo of 2 km, 483 m with 256 m, in 1,300 m of relief. Water comes from far |
| U3 | does the least of many basins give one land? | it needs no agreement | 9 basins 5.1 km apart, each grown alone with a margin | a place that ends at a basin's edge: a wider margin | **yes** `[M]`: with 2 km none of 102,400 places did, 21 with 1 km. Looks are not judged. 0.5 s a basin. Not tried: a river from the next basin, L5 |
| U4 | is ground closed when a level leaves layers out? | roads cannot be made to the horizon | a mesh over 3 levels with another height each, count open edges | open edges: levels leave nothing out and `Horizon` is capped | open, L4 |
| U5 | what does a graph cost a chunk? | V7 | wear graph over 1,681 places, against the plain function | over 1.2 times: join nodes into one loop | open, L3 |
| U6 | do fans and strands of a river look right? | the water video | four pictures beside the sheet of that video | fail twice: deposit only fills lakes | open, L5 |
| U7 | does a script give equal bits on x64 and arm64, native or not? | a script step may decide | hash 10,000 rows in the four ways | no: script steps may not shape ground or place anything solid | open, L7 |

## Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| join | layers | ground | `LayerView` (new), the finished chunks over a box, in `TerrainSnapshot` | `procedural` | before a chunk is meshed | the task waits; the old ground stays |
| join | layers | [terrain graph](terrain-system.md), T2 | heights in batches, and wear, flow and deposit as nodes | T2 owns the graph and its editor. **T3 is done here** | L3 | L3 builds K6 itself |
| join | layers | [placement graph](placement-graph.md) | points: id, place, turn, kind. Fields: height, slope, flow, deposit, way to a path | that plan owns point sets and what stands on the ground | a chunk stands | painted masks, as today |
| join | interest (K13) | planner | places, needs, speed | `world` | each tick on a server, each frame for a camera | no viewer: nothing is made |
| join | flow, deposit | shaders | two bytes a cell, by tile | `render` | a tile first stands | dry ground |
| link | edit | a row | text `layer/x/z/number` | the layer | on edit | the row is gone: kept, counted, no effect |
| map | kind | saved text | `ang` document and the version of each node | the instance | at load | unknown version: refused, no land, said in the log |
| map | chunk | a side of a planet | side and two numbers, as planets name plants | `scene/planets` | L10 | flat only |

Not touched: physics, navigation, audio, input, weather, [resumable tasks](resumable-tasks.md), and [cells](world-streaming.md), which own instances and not chunks.

Of [procedural generation](procedural-generation.md) this page takes over "Spatial and chunk generation", "Scheduling, cancellation, and
progress", "Runtime generation" and "Invalidation and retention". Its "Determinism contract" holds here. "Placement sets" goes to the [placement graph](placement-graph.md).

## Model

**Rule: a chunk is a pure function of its kind, its seed, its whole-number key, its edits and the finished chunks below it in the box it declared, so
nobody can see when, where or in what order it was made.**

A layer has one of three shapes. A **function** keeps nothing and is asked for batches of places: the plan of the land, wear, climate, names. A **field** keeps a grid of
cells with named channels: flow, deposit. **Rows** are records with fixed columns: places, paths, spawns.

- **Request.** A layer declares its inputs once: layer, level, padding in metres. Reading outside that box fails. A circle is refused at load.
- **Levels in a layer.** Level 1 may read level 0 of its neighbours, to drop one of two places that are too close.
- **One owner.** A row belongs to the half-open chunk of its anchor, a path to the lower key of its two places.
- **Places.** A chunk is two 32-bit numbers and a level; a row lies in steps of 1/256 m from its corner.
- **Bits.** Only `+ - * /`, `floor` and the root for what decides, compiled as terrain is.
- **Who runs it.** `Everywhere`: server and clients, nothing is sent. `Server`: never sent. `Client`: only shown.

**Shipped stack**, `Highlands` (new). Sizes are a first guess `[G]`; L5 and L6 set them.

| layer | shape | chunk | reads, padding | near a viewer | bytes a chunk |
|---|---|---|---|---|---|
| Plan: height, uplift, rock, moisture | function | - | - | everywhere | 0 |
| Trunks: a node each 5.1 km, its way down, land above it | rows | 41 km | itself, 8 nodes | 9 | 4 KB |
| Basins: rain on one node's land and 2 km more | field, 16 m | 5.1 km | Trunks, 1 node | made, read, then cache | 1.3 MB |
| Tiles: least of the basins, flow, deposit | field, 16 m | 1.28 km | Basins, 4.6 km | 256, or 7 MB, to 10 km | 28 KB |
| Tiles, far | field, 64 m | 5.1 km | far Basins | 600 to 64 km | 28 KB |
| Places | rows, 2 levels | 1 km | Tiles, 256 m | 64 | up to 4 KB |
| Paths | rows, 3 levels | 1 km | Places, 3 km; Tiles | 36 | up to 16 KB |
| Works: paths and pads by square | rows | 256 m | Paths, 64 m | 64 | up to 8 KB |

**Rivers without an edge.** A node drains to the lowest of its 8 neighbours; with none lower it is a lake, or the sea. The land above it is counted 8 nodes up, so a river stops growing after 40 km.
A basin is grown alone, with the trunk through it as its floor, and the ground at a place is the least of the basins that reach there. So two tiles cannot disagree (U3).
The coarse basin is the first stage of the fine one, so far valleys are the near ones. Deposit follows
[Yuan and others, 2019](https://hal-univ-tlse3.archives-ouvertes.fr/hal-02136641) `[W]`: rain takes, slow water leaves it, in one pass a round. On deposit, water goes to all lower neighbours: fans and strands `[G]`, U6.

**Wear** is K7 as one node: 1 to 8 octaves, a fade so that small furrows leave ridges and beds of large ones alone, and a second output from bed to ridge for colour, plants and
gravel. The fade is an idea of [runevision](https://blog.runevision.com/2026/03/) `[W]`; his code is MPL 2.0 and none is copied. By his own words
its gullies are no unbroken lines, so wear makes the slopes and basins the rivers.

**Paths.** A link joins two places unless a third lies nearer to both. It is searched on 8 m cells of Tiles, before wear: 9 ms for 2 km `[M]`. Links have three ranks by key, and ground of a lower rank
costs 0.35, so paths join. A `TerrainRoad` that somebody placed is a row of rank 0.

**Far away (V9).** A layer says the widest cell it counts for. Paths stop at cells of 8 m, some 770 m away at a `Detail` of 3 `[calc]`. The last chunk that counts one fades it out over 4 cells towards a coarser
neighbour, and vertices already slide to the parent's shape, so nothing jumps if U4 holds.

**When it stands (V4).** What decides is wanted by position, 4 s ahead at the present speed, and stands a fixed number of ticks later: a tick whose chunk is late waits, counted. Bodies where nothing stands are held (K12).
What is shown stands when done.

### What a script sees

```lua
--!strict
local layers = game:GetService("ProceduralService")
layers.Seed = 7
layers:UseStack("Highlands")                      -- instances from here on: open, copy, change

local camps = Instance.new("GenerationLayer")     -- saved, sent and undone like any
camps.Name = "Camps"
camps.Shape = Enum.LayerShape.Rows
camps.ChunkSize = 512                             -- metres
camps.Runs = Enum.LayerRuns.Server
camps.Step = "mygame/camps"                       -- or Graph = an ang document
camps:SetInputs({ { Layer = "Paths", Padding = 128 }, { Layer = "Tiles", Padding = 16 } })
camps.Parent = layers

layers:DefineStep("mygame/camps", { Columns = { Size = "u8" } }, function(chunk)
	local paths: buffer = chunk:ReadRows("Paths")   -- whole buffers in, one buffer out (V5)
	return placeCamps(paths, chunk.Seed)            -- called once a chunk
end)

local rows, count = layers:ReadRows("Camps", corner, size)            -- nil until it stands
local flow = layers:ReadField("Tiles", "Flow", corner, 16, 64, 64)    -- float32, as ReadHeights
layers.ChunksChanged:Connect(function(layer, came, went) end)         -- once a tick, all of them
layers:EditRow("Places", "Places/12/-4/0", { Kind = 3 })              -- saved; RemoveRow, ClearEdit
```

All of it is new but `ProceduralService`. JavaScript gets the same. A script step runs on the world's thread, one chunk a tick for each layer: a count
and not a time, so that a slow machine gives the same world.

Ranges: `ChunkSize` 64 to 65,536 m, a power of two. `Padding` 0 to 4 chunks of the layer it reads. `Reach` (new) 0 to 64 km, where 0 makes the layer only when another asks. At most 32 layers, 16 columns and 4,096 rows a
chunk. A bad number or stack is refused and the old one stays.

### What Studio shows

`World Layers` (new) in Windows, Engine. Left: the stack in order, with chunks, MB, ms a chunk and one dot a worker for each running step. Right: a layer's chunks from above
(wanted, waiting, running, standing, cache) with rows and fields. A picked chunk shows the box it read. A layer opens in the graph editor. A slider makes again only what hangs
on it, coarse basins first.

### Use and avoid

Hand `TaskScope` at most two tasks a background worker, so that the order stays the planner's. Run a graph over a whole chunk, never for each place
([node graphs](node-graph-system.md)). Padding and levels are ideas of [LayerProcGen](https://runevision.github.io/LayerProcGen/) `[W]`: C#, MPL 2.0, no code of it is used.

## Placement

| data | lives | who marks change | crosses, bytes a frame | decides or only shown |
|---|---|---|---|---|
| kinds, seed, edits | world, saved | the writer | an edit's row | decides |
| chunks | memory, shared by the worlds of a process | kind, seed, edit or an input's signature | 0 | by `Runs` |
| basins | cache, first to go | same | 0 | feeds tiles |
| flow, deposit | device, 28 KB a tile | first stands | 0 still; about 28 KB a second at 83 m/s | shown |

| stage | thread | may wait for | grain |
|---|---|---|---|
| wants and what they read, soonest needed first | owner, when a viewer enters another square of the smallest chunk | nothing | under 0.3 ms |
| step of a chunk | one background worker | nothing: its inputs stand | 0.05 to 500 ms, may stop between nodes and rounds |
| standing | owner, in key order | the fixed tick | a pointer |

At 83 m/s about 62 columns of ground a second come into view: 0.16 s of heights at 1.5 µs a place and 0.47 s of meshing at 5 ms a chunk `[calc]`, so 0.6 of a worker. Basins add
0.04, paths 0.01. L8 measures it.

A chunk goes when unwanted for 10 s, or at the ceiling: cache first, then the furthest. A step that nobody wants any more is stopped.

## Instruments

| counter or span | at which dispatch point | unit | proves |
|---|---|---|---|
| `layers.started`, `layers.held`, `layers.bytes` | planner | count, MB | a still viewer reads 0; the ceiling |
| `layers.waited` | where a tick waits | count, ms | V4 costs nothing in flight |
| `layers.behind` | ground set, as `planet.levels-behind` | levels, ms | the flight |
| records `generation.chunk`, `generation.plan`, `generation.wait` (new) | a sixth family in `mono.engine/core/include/engine/core/Hooks.hpp:32` | layer, key, queued, ran, bytes, how it ended | the Studio list. Off costs one branch |

Reports: `just bench suite.engine.procedural.bench.layers` (new) and `just bench demo.highlands` (new), a flight of 10 minutes.

## Goes away

| old part | disposition | proof | in slice |
|---|---|---|---|
| the queue of K3 | delete | the `ForestVillage` demo runs as a stack | L10 |
| `GenerateRegion` with the village rules | modernise into layers. Portable files of `Artifact.hpp` stay | the suite of regions gives the same trees | L10 |
| `Furrows` loops in two generators | replace by the wear function | the hashes in `mono.engine/scene/tests/terrain/TerrainIsles.cpp` stand | L3 |
| `TerrainWorks::Make` for a whole world | modernise: for a square | ground of 25 roads and 60 pads to the bit | L6 |
| the sections named under Joins | delete | links | L1 |

`RiverNetwork` and `IsleMap` stay, for `Island` and `Isles`.

## Slices

| id | what | done when | command | cost limit | stop when |
|---|---|---|---|---|---|
| L1 | kernel, planner and ceiling in `procedural`, with places and links; no ground | P1: 1,000 chunks have one hash at 1, 3 and all workers, in 20 shuffled orders and beside zero and 8,000 km. P2: 0 starts for a still viewer. P3: a stack 3 times the ceiling stays under it | `just test`, suite `engine.procedural.layers` (new) | 20 µs a chunk over its step | a hash differs after two repairs |
| L2 | records, counters, `World Layers` with map and tasks | P4: one record for each finished chunk of 1,000, 0 when off; the panel hidden costs 0 ms | `just hooks-check` | 0.5 ms with the panel open | over 2 ms open |
| L3 | K6 in batches, wear as a graph node | P5: `Island` and `Isles` keep their bits. P6: wear on 6 octaves under 1.3 µs a place and 1.2 times the plain function | `just test`, then `just bench suite.engine.procedural.bench.layers` | as P6 | U5 over 1.5 times after nodes are joined |
| L4 | endless land from Plan and wear; each level its own height | P7: 0 open edges over 3 levels at 200 places. P8: no pixel jumps by over 10 of 255 as a level changes | `just test` | 1.25 times the heights on the one level that leaves a layer out | U4 fails twice |
| L5 | Trunks, Basins, Tiles; flow, deposit, lakes | P9: two tiles equal to the bit on 1,000 edges. P10: from 10,000 places water reaches a lake or the sea and never climbs. P11: four pictures | `just test` | 0.6 s a fine basin, one worker | P11 fails twice: U6 |
| L6 | Paths and Works by square, bridges | P12: 500 links, each ends at both places, 0 breaks at an edge, no climb over `Grade`. P13: a road 8,000 km out is within 1/256 m of its row | `just test` | 25 ms a path | 100 ms a path |
| L7 | instances, script steps, edits, save and join | P14: a stack from a script gives the hash of the C++ one. P15: 100 edits outlive a restart and a late join; a removed one gives back the row | `just test`, `just bindings-check`, `just procedural-fuzz` | 1 ms a script chunk in the shipped example | U7 says no |
| L8 | speed, jumps, server | P16: the flight of the budgets. P17: 64 players 10 km apart: 0 waits, 512 MB, 2 ms a tick. P18: after a jump a body lands on the ground a slow walker finds | `just bench demo.highlands`, `just determinism` | budgets | over 4 s ahead needed |
| L9 | sliders on the live land | P19: coarse land follows a slider in 150 ms, fine land in 3 s, and 512 by 512 places of any node in 100 ms | `just test`, then a walk in Studio | 0 ms hidden | coarse land over 1 s: preview a picture |
| L10 | places and paths on a planet; the village as a stack; the old queue goes | P20: 0 breaks over the 12 edges of the six sides. P21: `just dead-code` finds none of K3 | `just test`, `just dead-code` | - | D2 says no |
| L11 | three rounds against the budgets, docs, skill | all budgets and sizes of the first tables in `release` | `just check-pr`, `just bench demo.highlands` | - | a round gains under 5 % |

L3 needs L1. L4 needs L3, L5 and L6 need L4, L8 needs L5 and L6. L2 and L7 need L1 alone. L9 needs L2 and L5.

Walk for L9: open `World Layers`, press `Highlands`, fly up a valley, drag `Rain` (0 to 2, 0 is no rivers), `Hardness`, `Deposit` (0 to 1) and `Gullies` (0 to 8 octaves). Undo gives the old land.

## Not doing

- Ground made on the card: it needs a second noise with equal bits on every card, and U1 says there is no need.
- A callback for each place; script machines on workers; an instance for each row; layers in 3D or in time.
- Terrain diffusion (T4) and caves (T5): each can be a node later.

## Tried and rejected

Rain on tiles with a halo (U2). Basins with a margin of 1 km (U3). One pass over a finite map (K8): it has an end.
