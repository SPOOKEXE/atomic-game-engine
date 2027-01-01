# Layered generation plan

**Status: proposed.** Checked against `3894cd540` on 2026-12-31. Rules V1 to V10 are those of the
[video features page](../video-features.md).

Tags: `[M]` measured here, `[calc]` worked out, `[W]` a page or paper, `[U]` asked for, `[G]` a guess with a probe. Known is `[C]`, read in the code.

## Goal

A world without an edge, made as you come near: mountains cut by water, rivers that join, places and paths between them. Any other data can be a layer.
It is the same on every machine and at each return `[U]`.

All limits are targets. `release`, 2560 by 1440, Ryzen 9 9900X, RTX 4090, one player.

| budget | limit | scene | today |
|---|---|---|---|
| still viewer | 0 chunks started, 0 bytes sent to the card, under 0.01 ms | the shipped stack of layers | no such stack |
| owner thread | 0.3 ms a frame | flying at 83 m/s, 100 m up | the same |
| behind | ground never over 1 level coarser than wanted for over 1 s | the same, 10 minutes | not measured |
| background work | 2 workers | the same | 0.6 `[calc]` |
| after a jump, 4 background workers | 3 s to the ground under the body, 10 s to 10 km, 15 s to the horizon | 2 m up | 7, 17 and 20 s of work `[calc]` |

**Sizes (V2)**, in rows held (places, points of paths, spawns), at 64 B a row:

| rows | owner thread, moving | memory |
|---|---|---|
| 1,000 | 0.05 ms | 1 MB |
| 100,000 | 0.1 ms | 10 MB |
| 1,000,000. Past it the furthest go, logged once | 0.3 ms | 96 MB |

Ceilings: 256 MB on a client, 512 MB on a server, 16,384 chunks. `[calc]` A client holds some 920 chunks, 32 MB. A server keeps only what decides within the 512 m of
`ViewDistance` round each player: 39 chunks, 0.5 MB, so 2,496 and 28 MB for 64 players far apart. All else it reads is cache.

## Decisions for you

| # | question | recommended | if not |
|---|---|---|---|
| D1 | Do endless lands get real rivers? | yes, down to a lake or the sea (L5) | gullies only, L5 goes |
| D2 | Layers on round planets? | only places and paths (L10). The planet's map already has its rivers | a second way to make the same valleys |
| D3 | Somebody jumps to land that is not made yet | they are held in place, up to 3 s, and all others play on | coarse ground at once, which moves under their feet |
| D4 | An engine update makes better land | a saved world keeps its land; new worlds get the new one | hills move under houses that players built |

Assumed, say if wrong: only edits are saved; today's generators and planets stay to the bit; secrets go into `Server` layers, as a cheater can work out what a client makes.

## Known

| # | part | where | gives | must change |
|---|---|---|---|---|
| K1 | a kernel for regions | `mono.engine/procedural/include/engine/procedural/Region.hpp:308` | `GenerateRegion`: one owner a cell, a halo, whole numbers, ids from cells before anything is dropped, seeds from names | makes forest villages alone |
| K3 | the queue behind `ProceduralService` | `mono.engine/script/include/engine/script/ProceduralJobs.hpp:76` | 64 regions, 8 requests, each published by hand | replaced in L10 |
| K4 | graphs | `mono.engine/ang/include/engine/ang/Runner.hpp` | the `Tick` domain, budgets, cancel, `RunTimeline` | nothing |
| K5 | tasks | `mono.engine/parallel/include/engine/parallel/Tasks.hpp:70` | `TaskLane::Background` on half of the pool, in the order of starting | the planner keeps the order |
| K6 | the ground's function | `mono.engine/scene/include/engine/scene/terrain/TerrainVolume.hpp:269` | `TerrainGround`: one place a call, in doubles | a call for a batch |
| K7 | wear without a simulation **exists** | `Furrows` in `mono.engine/scene/src/terrain/GroundNoise.hpp:106` | furrows down the slope: 6 octaves on `Island`, 3 on `Isles` | in two generators; no mask, no ridges, no sliders |
| K8 | rain | `mono.engine/scene/src/terrain/IsleMap.cpp:37` | flood, drain, balance, creep, coarse to fine | one island; keeps no flow, makes no deposit |
| K9 | rivers | `mono.engine/scene/include/engine/scene/terrain/RiverNetwork.hpp:52` | one network a world, floats within 75 km | cannot be endless |
| K10 | roads and pads | `mono.engine/scene/include/engine/scene/terrain/TerrainWorks.hpp:80` | cut and fill, bridges, cover | 256 roads a world, floats within 75 km, made whole |
| K11 | levels | `mono.engine/scene/include/engine/scene/terrain/TerrainSurface.hpp:50` | two levels read equal samples; a vertex slides to its parent | a height that depends on the level, U4 |
| K12 | ground for bodies | `mono.engine/scene/include/engine/scene/planets/PlanetWait.hpp:26` | `AwaitsGround` holds bodies on a planet without its map | for a chunk too |
| K14 | recordings | `mono.engine/world/include/engine/world/Recording.hpp:66` | `RecordedBarrier`: what came in at each barrier | a list of chunks that stood |
| K13 | who wants what | `mono.engine/world/include/engine/world/CellDemand.hpp:113` | `InterestSource`: players, cameras, windows of wormholes | nothing |

**Coordinates.** Ground is worked out in doubles from whole corners, to 134,217 km at 1 m (`mono.engine/scene/src/terrain/TerrainVolume.cpp:25`). Missing: K9 and K10;
 the origin follows players by itself only beside a planet (`mono.engine/scene/src/streaming/WorldOrigin.cpp:418`); one world has one origin, so players
100 km apart see steps of 8 mm (P13 of the [planets plan](PLAN-procedural-planets.md)).

## Unknown

U1 to U3: a program of its own, `g++ -O2`, one thread's own time, load 65.

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | can the CPU keep up with wear? | the video moved it to the card | time `Furrows` with a mask | over 5 µs a place: the card | **yes** `[M]`: 0.2 µs without, 0.6 with 3 octaves, 1.1 with 6, no slower at 8,000 km |
| U2 | does a halo make rain agree on two tiles? | it is the obvious way | rain on two tiles of 2.6 km, each draining at its edges, compare the shared one | under 0.5 m: use it | **no** `[M]`: 183 m apart on average with a halo of 2 km, in 1,300 m of relief |
| U3 | does the least of many basins give one land? | it needs no agreement | 9 basins 5.1 km apart, each grown alone with a margin | a place that ends at a basin's edge: a wider margin | **yes** `[M]`: with 2 km none of 102,400 places did, 21 with 1 km; 0.5 s a basin. Looks are not judged. Open: a river from the next basin, L5 |
| U4 | is ground closed when a level leaves layers out? | roads cannot be made to the horizon | a mesh over 3 levels with another height each, count open edges | open edges: levels leave nothing out and `Horizon` is capped | open, L4 |
| U5 | what does a graph cost a chunk? | V7 | wear graph over 1,681 places, against the plain function | over 1.2 times: join nodes | open, L3 |
| U6 | do fans and strands of a river look right? | the water video | four pictures and a count, P11 | fails twice: deposit only fills lakes | open, L5 |
| U7 | does a script give equal bits on x64 and arm64, native or not? | the one probe for this page, `placement-graph` and all script steps that decide | hash 10,000 rows in the four ways | no: script steps may not shape ground or place anything solid, unless the authority alone runs them | open, first in L7 |

## Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| join | layers | ground | `LayerView` (new), the finished chunks over a box, in `TerrainSnapshot` | `procedural` | before a chunk is meshed | the old ground stays |
| join | layers | [terrain graph](terrain-system.md), T2 | heights in batches, and wear, flow and deposit as nodes | T2 owns the graph and its editor. **T3 is done here** | L3 | L3 builds K6 itself |
| join | Rows and Field layers | [placement graph](placement-graph.md) | each is a `PlacementSource`: key = 64-bit hash of a row's text id, signature = of the chunks in the box, mark = `ChunksChanged` (new) | that plan owns what stands on the ground | L7, or its PG5 if later | painted masks, as today |
| join | interest (K13) | planner | places, needs, speed | `world` | each tick on a server, each frame for a camera | no viewer: nothing is made |
| join | level, flow, deposit | [water look](water-look.md) | read on the CPU for sheets; a copy on the card, 4 bytes a cell | this page the numbers, that page the picture | a tile stands | dry ground |
| link | edit | a row | text `layer/x/z/cell`: the candidate's cell in its chunk before any is dropped, never a row's index | the layer | on edit | the row is gone: kept, no effect |
| map | kind | saved text | `ang` document, version of each node | the instance | at load | unknown version: refused, said in the log |
| map | chunk | a side of a planet | side and two numbers | `scene/planets` | L10 | flat only |

Not touched: physics, navigation, audio, input, weather, [resumable tasks](resumable-tasks.md), [cells](world-streaming.md).

L1 deletes four sections of [procedural generation](procedural-generation.md): "Spatial and chunk generation", "Runtime generation", "Invalidation and retention" and "Scheduling,
cancellation, and progress". Its "Determinism contract" stays and holds here.

## Model

**Rule: a chunk is a pure function of its kind, its seed, its whole-number key, its edits and the finished chunks below it in the box it declared, so
nobody can see when, where or in what order it was made.**

A layer has one of three shapes. A **function** keeps nothing and is asked for batches of places: plan, wear, climate. A **field** keeps a grid of
cells with named channels. **Rows** are records with fixed columns: places, paths, spawns.

- **Request.** A layer declares its inputs once: layer, level, padding in metres. Reading outside it fails. A circle is refused.
- **Levels.** Level 1 may read level 0 of its neighbours, to drop one of two places that are too close.
- **One owner.** A row belongs to the half-open chunk of its anchor, a path to the lower key of its two places.
- **Places.** A chunk is two 32-bit numbers and a level; a row lies in steps of 1/256 m from its corner.
- **Modules.** Kernel and planner live in `procedural` (L3), which gains a direct edge to `parallel` and gets wants as plain boxes. The shipped layers live in
  `mono.engine/scene/src/terrain/layers/` (new), beside wear and rain: `scene` (L7) gains `procedural` and `ang`. Both edges point down.
- **Bits.** Only `+ - * /`, `floor` and the root for what decides, compiled as terrain is.
- **Who runs it.** `Everywhere`: server and clients, nothing is sent. `Server`: never sent. `Client`: only shown.

**Shipped stack**, `Highlands` (new). Sizes are a first guess `[G]`; L5 and L6 set them.

| layer | shape | chunk | reads, padding | near a viewer | bytes a chunk |
|---|---|---|---|---|---|
| Plan: height, uplift, rock, moisture | function | - | - | everywhere | 0 |
| Trunks: a node each 5.1 km, its way down, land above it | rows, 2 levels | 41 km | itself, 8 nodes | 21, and 37 of level 0 | 4 KB |
| Basins: rain on one node's land and 2 km more | field, 16 m | 5.1 km | Trunks, 1 node | made, read, then cache | 1.9 MB |
| Tiles: least of the basins, level, flow, deposit | field, 16 m | 1.28 km | Basins, 4.6 km | 229, to 10 km | 39 KB |
| Tiles, far | field, 64 m | 5.1 km | far Basins | 545, to 64 km | 39 KB |
| Places | rows, 2 levels | 1 km | Tiles, 256 m | 9 | up to 4 KB |
| Paths, at most 2 km long | rows, 3 levels | 1 km | Places and Tiles, 2 km | 9 | up to 16 KB |
| Works: paths and pads by square | rows | 256 m | Paths, 2 km and the widest `to_road` (new) | 69 | up to 8 KB |

**Rivers without an edge.** A node drains to the lowest of its 8 neighbours; with none lower it is a lake, or the sea. The land above it is counted 8 nodes up, so a river stops growing after 40 km.
A basin is grown alone, with the trunk through it as its floor, and the ground at a place is the least of the basins that reach there. So two tiles cannot disagree (U3).
**Level** is the height of still water: where a lake spills, or a river's bed and a depth from its flow; no water reads as minus infinity. Water flows down the slope of the level, so a lake is still and no
direction is kept. Level, flow and deposit decide: they are worked out on the CPU, `Everywhere`. The copy on the card is only shown.
The coarse basin is the first stage of the fine one, so far valleys are the near ones. Deposit follows [Yuan and others, 2019](https://hal-univ-tlse3.archives-ouvertes.fr/hal-02136641) `[W]`: rain takes, slow water leaves it.
On deposit, water goes to all lower neighbours: fans and strands `[G]`, U6.

**Wear** is K7 as one node: 1 to 8 octaves, a fade that keeps small furrows off the ridges and beds of large ones, and a second output from bed to ridge for colour and
plants. The fade is an idea of [runevision](https://blog.runevision.com/2026/03/) `[W]`; no code is copied. Its gullies break off, so basins make the rivers.

**Paths.** A link joins two places unless a third lies nearer to both. It is searched on 8 m cells of Tiles, before wear: 9 ms for 2 km `[M]`. Links have three ranks by key; ground of a lower rank
costs 0.35, so paths join. A `TerrainRoad` that somebody placed is a row of rank 0.

**Far away (V9).** A layer says the widest cell it counts for. Paths stop at cells of 8 m, some 770 m away `[calc]`. The last chunk that counts one fades it out over 4 cells, and
vertices already slide to the parent's shape, so nothing jumps if U4 holds.

**When it stands (V4).** What decides is wanted by position, 4 s ahead at the present speed, and stands on a fixed tick after that. If it is late, that tick waits, counted. A chunk wanted later than
that (a jump, a join, an edit, a slider) is **never** waited for: the old chunk stays, or bodies are held where none stood (K12), and the tick goes on for all others. It stands at the first barrier after it is done, and
layer and key go into that `RecordedBarrier` (K14), as input does. A replay waits for them at the same barrier. What is only shown stands when done.

### What a script sees

```lua
--!strict
local layers = game:GetService("ProceduralService")
layers.Seed = 7
layers:UseStack("Highlands")                      -- instances: open, copy, change

local camps = Instance.new("GenerationLayer")
camps.Name = "Camps"
camps.Shape = Enum.LayerShape.Rows
camps.ChunkSize = 512                             -- metres
camps.Runs = Enum.LayerRuns.Server
camps.Step = "mygame/camps"                       -- or Graph = an ang document
camps:SetInputs({ { Layer = "Paths", Padding = 128 }, { Layer = "Tiles", Padding = 16 } })
camps.Parent = layers

layers:DefineStep("mygame/camps", { Columns = { Size = "u8" } }, function(chunk)
	local paths: buffer = chunk:ReadRows("Paths")   -- whole buffers in, one buffer out (V5)
	return placeCamps(paths, chunk.Seed)            -- once a chunk; each row names its cell
end)

local rows, count = layers:ReadRows("Camps", corner, size)            -- nil until it stands
local flow = layers:ReadField("Tiles", "Flow", corner, 16, 64, 64)    -- float32, as ReadHeights
layers.ChunksChanged:Connect(function(layer, came, went) end)         -- once a tick, all of them
layers:EditRow("Places", "Places/12/-4/0", { Kind = 3 })              -- saved; RemoveRow, ClearEdit
```

All of it is new but `ProceduralService`. JavaScript gets the same. A script step runs on the world's thread, one chunk a tick for each layer (V6).

Ranges: `ChunkSize` 64 to 65,536 m, a power of two. `Padding` 0 to 4 chunks of the layer it reads. `Reach` (new) 0 to 64 km, 0 only for other layers. At most 32 layers, 16 columns and 4,096 rows a
chunk. A bad number or stack is refused and the old one stays.

### What Studio shows

`World Layers` (new) in Windows, Engine. Left: the stack, with chunks, MB, ms a chunk and running steps. Right: a layer's chunks from above
(wanted, waiting, running, standing, cache) with rows and fields, and the box that a picked one read. A layer opens in the graph editor. A slider makes again what hangs on it, coarse first.

**Use and avoid.** Hand `TaskScope` at most two tasks a background worker, so that the order stays the planner's. Padding and levels are ideas of [LayerProcGen](https://runevision.github.io/LayerProcGen/) `[W]`: MPL 2.0, no code of it is used.

## Placement

| data | lives | who marks change | crosses, bytes a frame | decides or only shown |
|---|---|---|---|---|
| kinds, seed, edits | world, saved | the writer | an edit's row | decides |
| chunks | memory, shared by the worlds of a process | kind, seed, edit or an input's signature | 0 | by `Runs` |
| basins | cache, first to go | same | 0 | feeds tiles |
| copy of level, flow, deposit | device, 26 KB a tile | first stands | 0 still; about 29 KB a second at 83 m/s | shown |

| stage | thread | may wait for | grain |
|---|---|---|---|
| wants and what they read, soonest first | owner, when a viewer enters another smallest chunk | nothing | under 0.3 ms |
| step of a chunk | one background worker | nothing: its inputs stand | 0.05 to 500 ms, stops between rounds |
| standing | owner, in key order | a chunk wanted 4 s ahead | a pointer |

At 83 m/s about 62 columns of ground a second come into view: 0.16 s of heights and 0.47 s of meshing `[calc]`, so 0.6 of a worker. Basins add 0.07, paths 0.02.
A body's ground hangs on paths up to 2 km off, whose search reads tiles 2 km further: up to 14 basins, 7 s of work. Within 10 km there are 34. The far ones are 641 at 1/16 of the cells, 31 ms each.

A chunk goes when unwanted for 10 s, or at the ceiling: cache first, then the furthest.

## Instruments

| counter or span | at which dispatch point | unit | proves |
|---|---|---|---|
| `layers.started`, `layers.held`, `layers.bytes` | planner | count, MB | P2, P3 |
| `layers.waited` | where a tick waits | count, ms | 0 in flight, and jumps never add to it |
| `layers.behind` | ground set, as `planet.levels-behind` | levels, ms | the flight |
| records `generation.chunk`, `generation.plan`, `generation.wait` (new) | hook family `generation` (new), by the mask rule of the [video features page](../video-features.md) | layer, key, queued, ran, bytes, how it ended | the Studio list |

Reports (new): `just bench suite.engine.procedural.bench.layers`, `just bench demo.highlands`, a flight of 10 minutes, and `just bench server.highlands`.

## Goes away

| old part | disposition | proof | in slice |
|---|---|---|---|
| `ProceduralJobs` (K3), the 13 methods of `ProceduralService`, `mono.studio/src/ProceduralEditor.cpp` and `ProceduralPanel.cpp` | delete with their tests. `World Layers` is the panel; `SetSpline` becomes a `TerrainRoad`, `SetSource` and `SetOverride` edits of rows | `ForestVillage` as a stack | L10 |
| village recipes in saved worlds (`mono.engine/game/src/Game.cpp:1542`) and undo of them (`mono.studio/src/Commands.cpp:1296`) | modernise: read into a stack; undo as for instances | an old world gives the same trees | L10 |
| portable files: `Artifact.hpp`, `BakedProceduralScene`, `mono.client/src/ProceduralContent.cpp` | keep, freed of the queue's header | `mono.engine/script/tests/BakedProceduralScene.cpp`, made without the queue | L10 |
| `GenerateRegion` with the village rules | modernise into layers | the suite of regions gives the same trees | L10 |
| `Furrows` loops in two generators | replace by the wear function | P5 | L3 |
| `TerrainWorks::Make` for a whole world | modernise: for a square. `Shape`, `CoverAt` and its signature stay, as wide as placement's PG2 made them | ground and cover of 25 roads and 60 pads to the bit | L6 |
| the four sections named under Joins | delete | links | L1 |

`RiverNetwork` and `IsleMap` stay.

## Slices

| id | what | done when | command | cost limit | stop when |
|---|---|---|---|---|---|
| L1 | kernel, planner and ceiling in `procedural`, with places and links; no ground. Edge `procedural` to `parallel` | P1: 1,000 chunks have one hash at 1, 3 and all workers, in 20 shuffled orders and beside zero and 8,000 km. P2: 0 starts for a still viewer. P3: a stack 3 times the ceiling stays under it | `just test`, suite `engine.procedural.layers` (new), `just test-architecture` | 20 µs a chunk over its step | a hash differs after two repairs |
| L2 | records, counters, `World Layers` | P4: one record for each finished chunk of 1,000, 0 when off; the panel hidden costs 0 ms | `just test`, `just hooks-check` | 0.5 ms with the panel open | over 2 ms open |
| L3 | first a test that pins a hash of `Island` from today's code; then K6 in batches, wear as a graph node, the edges of `scene` | P5: `Island` and `Isles` keep their bits. P6: wear on 6 octaves under 1.3 µs a place and 1.2 times the plain function | `just test`, then `just bench suite.engine.procedural.bench.layers` | as P6 | U5 over 1.5 times after nodes are joined |
| L4 | endless land from Plan and wear; each level its own height | P7: 0 open edges over 3 levels at 200 places. P8: no pixel jumps by over 10 of 255 as a level changes | `just test-pr` (P8 needs the card) | 1.25 times the heights on such a level | U4 fails twice |
| L5 | Trunks, Basins, Tiles; level, flow, deposit | P9: two tiles equal to the bit on 1,000 edges. P10: from 10,000 places water reaches a lake or the sea and never climbs. Level never rises along a flow. P11: a line of 300 m over a flat valley floor cuts 3 strands or more on 3 of 4 seeds, and you pass four pictures | `just test`, then you | 0.6 s a fine basin, one worker | U6 |
| L6 | Paths and Works by square, bridges | P12: 500 links, each ends at both places, 0 breaks at an edge, no climb over `Grade`. P13: at 8,000 km a road is within 1/256 m of its row | `just test` | 25 ms a path | 100 ms a path |
| L7 | instances, script steps, `PlacementSource`, edits, save and join | P14: a stack from a script gives the hash of the C++ one. P15: 100 edits outlive a restart and a late join; a removed one gives back the row | `just test`, `just bindings-check`, `just procedural-fuzz` | 1 ms a script chunk | U7 says no |
| L8 | speed, jumps, server | P16: the flight of the budgets. P17: 64 players 40 km apart, running, 8 of them jump 100 km at once: 0 waits, 512 MB, 2 ms a tick. P18: after a jump a body lands on the ground a slow walker finds, and a replay of three jumps ends in the same state | `just bench demo.highlands`, `just bench server.highlands`, `just test` | budgets | over 4 s ahead needed |
| L9 | sliders on the live land | P19: coarse land follows a slider in 150 ms, fine land in 3 s, a preview of 512 by 512 in 100 ms | `just test`, then a walk in Studio | 0 ms hidden | coarse land over 1 s: preview a picture |
| L10 | places and paths on a planet; the village as a stack; the old queue goes | P20: 0 breaks over the 12 edges of the six sides. P21: `just dead-code` finds none of K3 | `just test`, `just dead-code` | - | D2: no |
| L11 | three rounds against the budgets, docs, skill | all budgets and sizes above | `just check-pr`, `just bench demo.highlands` | - | a round gains under 5 % |

L3 needs L1. L4 needs L3, L5 and L6 need L4, L8 needs L5 and L6. L2 and L7 need L1 alone. L9 needs L2 and L5.

Walk for L9: in `World Layers` press `Highlands`, fly up a valley, drag `Rain` (0 to 2, 0 is no rivers), `Hardness`, `Deposit` (0 to 1), `Gullies` (0 to 8), undo.

## Not doing

Ground made on the card (U1). A callback for each place; script machines on workers; an instance for each row; layers in 3D or in time; T4 and T5 of terrain.

## Tried and rejected

Rain on tiles with a halo (U2). Basins with a margin of 1 km (U3). One pass over a finite map (K8): it has an end.
