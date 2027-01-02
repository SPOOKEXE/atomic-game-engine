# Procedural generation plan

**Status: proposed for v0.30, nothing of it is built.** Checked against `8ef3b6cb4` on 2027-01-02: a search for the new
names of both parts found none in the tree. What exists is one generator, the forest village behind `ProceduralService`
([skill](../../skills/atomic-compute-procedural/SKILL.md)), scatter on paint
([SURFACE_MASKS.md](../engine/SURFACE_MASKS.md)) and `VegetationLayer` ([VEGETATION.md](../engine/VEGETATION.md)).

| part | what | slices |
|---|---|---|
| [A. Layered generation](#part-a-layered-generation) | land, rivers, places and paths without an edge, made in chunks that read each other | L1 to L11 |
| [B. Placement graph](#part-b-placement-graph) | rules that put up to a million things on ground, paint and parts | PG1 to PG10 |
| [C. What both leave open](#part-c-what-both-parts-leave-open) | rules that bind both, and six gaps | none yet, each names the slice it belongs to |

**Ids.** L and PG are unique. D, K, U and P count anew in each part: write "A-U7" or "B-P5" from outside.

**Order.** L1, L2 and PG1 can start alone. PG2 reads today's `TerrainWorks` and waits for nothing. `PlacementSource` is made
in L7, or in PG5 if that comes first. The probe A-U7 (equal bits of scripts on x64 and arm64) is for both parts.

Both keep rules V1 to V10 of the [video features page](video-features.md). Tags: `[M]` measured here, `[calc]` worked out,
`[W]` a page or paper, `[U]` asked for, `[C]` read in our code, `[G]` a guess with a probe.

## Part A. Layered generation

Was a plan of its own, checked against `3894cd540` on 2026-12-31.

Tags: `[M]` measured here, `[calc]` worked out, `[W]` a page or paper, `[U]` asked for, `[G]` a guess with a probe. Known is `[C]`, read in the code.

### Goal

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

### Decisions for you

| # | question | recommended | if not |
|---|---|---|---|
| D1 | Do endless lands get real rivers? | yes, down to a lake or the sea (L5) | gullies only, L5 goes |
| D2 | Layers on round planets? | only places and paths (L10). The planet's map already has its rivers | a second way to make the same valleys |
| D3 | Somebody jumps to land that is not made yet | they are held in place, up to 3 s, and all others play on | coarse ground at once, which moves under their feet |
| D4 | An engine update makes better land | a saved world keeps its land; new worlds get the new one | hills move under houses that players built |

Assumed, say if wrong: only edits are saved; today's generators and planets stay to the bit; secrets go into `Server` layers, as a cheater can work out what a client makes.

### Known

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
100 km apart see steps of 8 mm (P13 of the [planets plan](../engine/PLANETS.md)).

### Unknown

U1 to U3: a program of its own, `g++ -O2`, one thread's own time, load 65.

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | can the CPU keep up with wear? | the video moved it to the card | time `Furrows` with a mask | over 5 µs a place: the card | **yes** `[M]`: 0.2 µs without, 0.6 with 3 octaves, 1.1 with 6, no slower at 8,000 km |
| U2 | does a halo make rain agree on two tiles? | it is the obvious way | rain on two tiles of 2.6 km, each draining at its edges, compare the shared one | under 0.5 m: use it | **no** `[M]`: 183 m apart on average with a halo of 2 km, in 1,300 m of relief |
| U3 | does the least of many basins give one land? | it needs no agreement | 9 basins 5.1 km apart, each grown alone with a margin | a place that ends at a basin's edge: a wider margin | **yes** `[M]`: with 2 km none of 102,400 places did, 21 with 1 km; 0.5 s a basin. Looks are not judged. Open: a river from the next basin, L5 |
| U4 | is ground closed when a level leaves layers out? | roads cannot be made to the horizon | a mesh over 3 levels with another height each, count open edges | open edges: levels leave nothing out and `Horizon` is capped | open, L4 |
| U5 | what does a graph cost a chunk? | V7 | wear graph over 1,681 places, against the plain function | over 1.2 times: join nodes | open, L3 |
| U6 | do fans and strands of a river look right? | the water video | four pictures and a count, P11 | fails twice: deposit only fills lakes | open, L5 |
| U7 | does a script give equal bits on x64 and arm64, native or not? | the one probe for this part, Part B and all script steps that decide | hash 10,000 rows in the four ways | no: script steps may not shape ground or place anything solid, unless the authority alone runs them | open, first in L7 |

### Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| join | layers | ground | `LayerView` (new), the finished chunks over a box, in `TerrainSnapshot` | `procedural` | before a chunk is meshed | the old ground stays |
| join | layers | [terrain graph](terrain-system.md), T2 | heights in batches, and wear, flow and deposit as nodes | T2 owns the graph and its editor. **T3 is done here** | L3 | L3 builds K6 itself |
| join | Rows and Field layers | [placement graph](#part-b-placement-graph) | each is a `PlacementSource`: key = 64-bit hash of a row's text id, signature = of the chunks in the box, mark = `ChunksChanged` (new) | that plan owns what stands on the ground | L7, or its PG5 if later | painted masks, as today |
| join | interest (K13) | planner | places, needs, speed | `world` | each tick on a server, each frame for a camera | no viewer: nothing is made |
| join | level, flow, deposit | [water look](water.md) | read on the CPU for sheets; a copy on the card, 4 bytes a cell | this page the numbers, that page the picture | a tile stands | dry ground |
| link | edit | a row | text `layer/x/z/cell`: the candidate's cell in its chunk before any is dropped, never a row's index | the layer | on edit | the row is gone: kept, no effect |
| map | kind | saved text | `ang` document, version of each node | the instance | at load | unknown version: refused, said in the log |
| map | chunk | a side of a planet | side and two numbers | `scene/planets` | L10 | flat only |

Not touched: physics, navigation, audio, input, weather, [tasks](../engine/TASKS.md), [cells](../engine/WORLD_STREAMING.md).

The [rules of Part C](#rules-that-hold-in-both-parts) hold here.

### Model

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

#### What a script sees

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

#### What Studio shows

`World Layers` (new) in Windows, Engine. Left: the stack, with chunks, MB, ms a chunk and running steps. Right: a layer's chunks from above
(wanted, waiting, running, standing, cache) with rows and fields, and the box that a picked one read. A layer opens in the graph editor. A slider makes again what hangs on it, coarse first.

**Use and avoid.** Hand `TaskScope` at most two tasks a background worker, so that the order stays the planner's. Padding and levels are ideas of [LayerProcGen](https://runevision.github.io/LayerProcGen/) `[W]`: MPL 2.0, no code of it is used.

### Placement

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

### Instruments

| counter or span | at which dispatch point | unit | proves |
|---|---|---|---|
| `layers.started`, `layers.held`, `layers.bytes` | planner | count, MB | P2, P3 |
| `layers.waited` | where a tick waits | count, ms | 0 in flight, and jumps never add to it |
| `layers.behind` | ground set, as `planet.levels-behind` | levels, ms | the flight |
| records `generation.chunk`, `generation.plan`, `generation.wait` (new) | hook family `generation` (new), by the mask rule of the [video features page](video-features.md) | layer, key, queued, ran, bytes, how it ended | the Studio list |

Reports (new): `just bench suite.engine.procedural.bench.layers`, `just bench demo.highlands`, a flight of 10 minutes, and `just bench server.highlands`.

### Goes away

| old part | disposition | proof | in slice |
|---|---|---|---|
| `ProceduralJobs` (K3), the 13 methods of `ProceduralService`, `mono.studio/src/ProceduralEditor.cpp` and `ProceduralPanel.cpp` | delete with their tests. `World Layers` is the panel; `SetSpline` becomes a `TerrainRoad`, `SetSource` and `SetOverride` edits of rows | `ForestVillage` as a stack | L10 |
| village recipes in saved worlds (`mono.engine/game/src/Game.cpp:1542`) and undo of them (`mono.studio/src/Commands.cpp:1296`) | modernise: read into a stack; undo as for instances | an old world gives the same trees | L10 |
| portable files: `Artifact.hpp`, `BakedProceduralScene`, `mono.client/src/ProceduralContent.cpp` | keep, freed of the queue's header | `mono.engine/script/tests/BakedProceduralScene.cpp`, made without the queue | L10 |
| `GenerateRegion` with the village rules | modernise into layers | the suite of regions gives the same trees | L10 |
| `Furrows` loops in two generators | replace by the wear function | P5 | L3 |
| `TerrainWorks::Make` for a whole world | modernise: for a square. `Shape`, `CoverAt` and its signature stay, as wide as placement's PG2 made them | ground and cover of 25 roads and 60 pads to the bit | L6 |

`RiverNetwork` and `IsleMap` stay.

### Slices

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

### Not doing

Ground made on the card (U1). A callback for each place; script machines on workers; an instance for each row; layers in 3D or in time; T4 and T5 of terrain.

### Tried and rejected

Rain on tiles with a halo (U2). Basins with a margin of 1 km (U3). One pass over a finite map (K8): it has an end.

## Part B. Placement graph

Was a plan of its own, checked against `8e072235a` on 2026-12-31.

Tags: `[C]` read in our code, `[M]` measured here, `[U]` asked for, `[W]` from the web, `[G]` a guess with a probe. Every
limit in ms or MB is a **target** until PG1 measures it.

### Goal

An author writes rules once ("ivy on steep faces, ferns at the foot, nothing under water or on a road"), and up to a
million things stand by them. When the water, a road, a house or a rock moves, only the places that read it change `[U]`.

| rows of one layer | first build, wall | owner's thread, each tick | memory, CPU and card | past it |
|---|---|---|---|---|
| 1,000 | 2 ms | under 0.05 ms | 0.1 and 0.05 MB | |
| 100,000 | 30 ms | under 0.3 ms | 8 and 3.2 MB | |
| 1,000,000 | 300 ms | under 0.5 ms | 80 and 32 MB | the highest keys are left out, counted, said once in the log |

Scene: smooth ground, 8 nodes, foliage out; machine and build as V2. A million takes 8 more frames to reach the card (K7).

| more budgets | limit |
|---|---|
| nothing moves | 0 tiles run, 0 bytes sent, 0 passes, under 0.01 ms |
| one rock of 1,000 dressed ones is moved | its own rows and at most 4 tiles run again, shown within 100 ms |
| water rises 1 m a second for 10 s over a 1 km shore, 100,000 rows | only tiles the waterline crosses run, under 0.5 ms a tick on the owner |

Real use today: `IsleStrew` in `builtin_demos/SurvivalIsles` lays some ten thousand stones with 525 lines `[C]`.
From [Unreal PCG](https://dev.epicgames.com/documentation/en-us/unreal-engine/using-pcg-generation-modes-in-unreal-engine) `[W]`: points with
attributes, big grids that feed small ones, areas round viewers. Proof: 40 dressed pillars.
From the Blender landscape film `[W]`: few numbers on one asset, plants that leave as water rises. Proof: four live numbers.

### Decisions for you

| # | question | recommended | if not |
|---|---|---|---|
| D1 | what does the dress of a rock do while the rock is dragged? | it rides along, and dresses itself anew 0.2 s after the rock rests | anew all the time: ivy flickers under the mouse |
| D2 | you moved one tree by hand, then changed the rule. What wins? | your tree. It stays, also when the rule would no longer put one there | the rule: hand work is lost with each change |

Assumed, say if wrong: saved are rules, numbers and hand edits, and rows only after Bake. A client changes only layers it made itself.
`VegetationLayer` stays.

### Known

A bare name is a header under `mono.engine/<module>/include/engine/`, of `scene` unless said.

| # | part | where | gives | must change |
|---|---|---|---|---|
| K1 | node graphs | `mono.engine/ang/include/engine/ang/Runner.hpp:230` | types, compile, runner, hooks. A visit costs 144 to 250 ns (line 107) | |
| K2 | scatter on paint | `SurfaceMasks.hpp:500` | even points on any mesh, the same alone or in a big box, a key for each, a `Frame` that rides (481) | one spacing for all; painted parts only |
| K3 | paint for a worker | the same, `HoldScatterGround` (517), `TakeMaskChanges` (431), `MaskTileBounds` (334) | an unchanging copy, and which box changed | unpainted surfaces too |
| K4 | smooth ground | `SmoothTerrain.hpp:325`, `RecipeOver` (213), `TerrainEditSignature` (390) | height and normal on a worker, a signature of a box. Tops only | |
| K5 | rivers, roads, pads | `ShoreAt` in `RiverNetwork.hpp:167`, `CoverAt` in `TerrainWorks.hpp:181` | distance to the edge, **promised to 6 m only** (`SHORE` 131, `COVER` 163) | "reeds within 20 m" asks more squares |
| K6 | foliage | `FoliageField.hpp:54` | 32 bytes a plant; 16,384 a batch; 2,048 batches and 1,048,576 plants a field. A batch is a shared handle | |
| K7 | foliage on the card | `mono.engine/render/src/foliage/FoliageDevice.hpp:59`, `engine/render/foliage/FoliageView.hpp:28` | 8,388,608 plants, 131,072 sent a frame (63), 4,096 fields a world, of which `vegetation` may take 3,072 (`engine/vegetation/Streaming.hpp:79`) | a second row for PG8 |
| K8 | instanced parts | `InstanceGroup.hpp:40` | 48 bytes a point, 1,048,576 a group, blocks of 4,096 sent alone (43), written in place (`WriteInstancePoints`, 175). 1,024 groups a world | tiles share a group, below |
| K9 | plants by climate | `PlacePlants`, `engine/vegetation/Placement.hpp:133` | species, crowding, shade, no seams | becomes a node too |
| K10 | trunks by tick | `PUBLISH_TICKS`, `engine/vegetation/Streaming.hpp:54` | colliders on the same tick everywhere, marked `HostDerived` | |
| K11 | a new `WaterLevel` | `mono.engine/vegetation/src/LayerStream.cpp:87` | it is in the settings' signature, so **the whole layer grows again** | |
| K13 | small parts | `Changed` (`engine/ecs/Store.hpp:2182`), `CloneInstance` (1410), `Tagging.hpp:79`, `mono.engine/render/src/compute/ScriptComputeBridge.hpp:56` | one bit test for a marked row; a copy of a `Model`; 64 tags a world; GLSL from a script | prefabs are only [a plan](prefab-package-system.md), so models are copies |
| K14 | noise with equal bits | `engine/core/math/Noise.hpp:39` | for whatever decides | |
| K15 | graphs in scripts | `engine/script/NodeGraphService.hpp:49` | documents, editing, limits | `newPlacement` (new) beside `newImage` |

### Unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | what does a row cost? | the ladder | 1 M rows through grid, height, slope, density and spacing, one thread, C++ at `-O2` | over 5 us: a kernel for the card first | `[M]` 1.25 us of thread time at load 70, so 1 M is by arithmetic 0.15 s on 8 threads |
| U2 | how much is spent on the rim? | tile size | the same run, tiles of 32 spacings | over half: larger tiles | `[M]` 43 % of the places tested; at 64 spacings 25 % |
| U3 | can Luau take part? | V5 | a loop over a buffer of 4,096 rows, Luau 0.749 | over 100 ns: preview only | `[M]` 8 ns a row with `--!native`, 212 without |
| U4 | does the graph runner fit one tile? | up to 30 nodes | arithmetic, K1 | over 5 %: fuse nodes | 7.5 us of 620 us a tile: 1.2 % |
| U5 | what does scatter on a real mesh cost? | U1 was a height | `just bench suite.engine.scene.bench.surfacemasks` | over 5 us a point: a smaller first scene | open, first act of PG1 |
| U6 | how many tiles really change under a moving river or road? | the point of the plan | PG2 counts them against a full run | over 3 times those whose rows changed: finer stamps | open |
| U7 | does a script give equal bits on x64 and arm64? | a `script` in front of `colliders` | the probe U7 of [Part A](#part-a-layered-generation) | no: it stays refused there | open, not ours |
| U8 | what does rewriting 1 M rows on the card cost? | PG8 | the kernel of PG8 over 1 M plants, timed by the profiler | over 0.3 ms: only plants with a mesh | open |

### Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| map | text of `PlacementGraph` (new) | a compiled plan | `ang` document with a version | `placement` (new) | on change | refused by name, the old plan stays |
| join | paint, ground, roads, parts, water bodies | tile | a copy or a shared handle, and a **stamp** | the source | when a tile starts | tile waits with its old rows |
| join | layered generation, any module | nodes `given`, `source` | `PlacementSource` (new): name, box in; columns and signature out. Layers give rows (id, place, turn, kind) and fields (height, slope, flow, deposit, height of still water, way to a path); `ChunksChanged` (new) is the mark | who registers it | when a chunk stands | the node is empty and says so |
| join | rows | foliage, instance groups, colliders | packed rows | `placement` | owner's thread, inside a budget | old rows stay |
| link | hand edit | row | the row's 64-bit key, its place and its node | layer | on save, load, regrow | see "Edits by hand" |
| join | `vegetation` | node `place.stand` | rows in, rows with species out | `vegetation`, a named lateral edge | registry made | unknown node: the graph is refused |
| join | server | clients | graph, numbers, edits, never rows | replication, as for `VegetationLayer` | on change | the client keeps what it had |

Not touched: physics solver, wire format, save container, `ScatterService` (cover without rows), [distant cells](../engine/HLOD.md).
"Nothing grows under me" and how a plant leaves or comes back belong to [foliage look](foliage.md). Rows under a house stay and are hidden; `colliders`
and `GetRows` (new) ask its `IsBlocked` (new). Rows go only by rules of their own graph.

#### Who does what

This part owns placement sets, rows that become prefabs, tiles with their rims and owners, hand edits and local
constraints. It brings no scheduler and no artifact format of its own: `TaskScope`, stamps and the outputs that exist
do that. [Part A](#part-a-layered-generation) owns the chunks and the village generator.

### Model

**Rule:** a row is a function of its name and of what its tile read, so a tile runs again when something it read has
changed, and for no other reason.

- **Name.** Key = hash of seed, node text, surface and grid cell, as in K2. No order, worker or time is in it.
- **Read.** Each tile keeps a stamp for each source: the box it asked and the signature it got. A writer's mark gives a
  box; a grid finds the tiles it meets; an equal signature stops there. A tile whose rows hash as before publishes nothing.

A `PlacementGraph` (new) is the kind. A `PlacementLayer` (new) is the row that uses it: graph, seed, numbers, where, edits. Layers
can share one graph and its plan.

**Rows.** A `PointSet` (new) is columns: place, normal, key always, and up to 16 named ones (`f32`, `u32`, `vec3`). A node
adds a column or shortens the set, and shares the rest by handle. It runs over whole
columns, which made interpreted plans cheap in [X100](https://www.cidrdb.org/cidr2005/papers/P19.pdf) `[W]`; U4 agrees.

| group | nodes, version 1 (all `place.`) |
|---|---|
| make | `paint`, `surface` (parts by tag or folder), `ground`, `spline` (a road, a river, points), `box`, `given` (buffer or `PlacementSource`), `children` (round or below each row) |
| ask, gives a column | `slope`, `facing`, `height`, `above_water` (new), `to_water` (new), `to_road` (new), `to_pad` (new), `to_parts` (new), `noise`, `mask`, `material`, `source` |
| decide | `keep` (column in a range, soft ends by the key), `space` (a radius a row, tall first), `limit`, `choose` (kind by weights), `join`, `without` (not near rows of another set) |
| shape | `turn` (to the normal, up, along a spline), `scale`, `tint`, `move` |
| out | `foliage`, `instances`, `colliders`, `models`, `sounds`, `buffer` |
| yours | `script` (Luau or JavaScript, a batch), `card` (GLSL, only shown), and any graph as a node |

**Water and roads.** `above_water` and `to_water` read each `WaterBody`, and `RiverNetwork` on `Island`, `Isles` and planets. On an endless land they read the
still water of its layers. `to_road` and `to_pad` read `TerrainWorks`; where the stack has a Works layer (its L6) they read that one, by the same `PlacementSource`.
PG2 looks further than 6 m by asking the squares beside; `TerrainWorks` stays as it is, and nothing waits for L6.

**Spacing** is K2's: random ranks, three rounds, so nothing beyond five radii counts.

**Tiles.** 32 to 64 spacings, to a power of two from 16 to 512 m, chosen for each make node. Small
tiles read the rows of larger ones, never the other way: trees push grass, grass never pushes a tree. Each node says how far it looks;
compile adds it up, and a tile asks its sources that much wider. A row belongs to the tile its place lies in, low side included.

**Blocks.** Tiles that share an `InstanceGroup` cannot grow alone, so a tile owns whole blocks and fills them up with `HIDDEN_INSTANCE_POINT`: at least
196 KB on each side, for the 2,170 rows of a full tile of 64 spacings. A million such rows are 91 MB. A point says its own mesh and size, since
chance goes by its number.

**On things that move.** Rows made on a part are named in the part's own frame. When it starts to move, its rows are packed once into a
field and a group of its own, and ride: one `CFrame`, no run. 0.2 s after it rests the nodes that ask the world (slope, water, roads) run again, and
its rows go back into the shared ones; those that still hold keep key and place. **At most 512 parts ride at one time**, however many are dressed:
half of the 1,024 free fields and 1,024 groups (K7, K8). The dress of a 513th is hidden until it rests, and counted.

**Live numbers.** A number marked live (water height, amount) may change each tick. The tile keeps its columns from before
the first node that reads one and starts there. It also keeps the least and greatest height it tested, so a rise from 2.0 to 2.1 m starts
only tiles with rows between them. A tile in work is not queued twice.

**Edits by hand**: remove, move, change kind, pin, add, 40 bytes each, at most 65,536 a layer, by key. When a rule change makes the
key vanish, the edit takes the nearest row of the same node within half a spacing. With none, it stands as an added
thing (D2), and a removal waits in a list in Studio. A felled tree is the same record in
this layer; [plant graph](plant-graph.md) makes only the falling `Model`.

**Decide or show** (V4). `colliders`, `models` and `buffer` decide; the rest is shown. Compile walks back from a deciding output and
refuses by name: `card` before any of them; `script` before `colliders` until U7 is answered; and every output but `models` behind a layer with
`Runs = Server`. Behind a `script`, `buffer` answers on the authority alone. What decides uses only `+ - * /`, the root and K14. Colliders stand near bodies on a
tick counted from the start, as K10, and the tick waits for them. `models` are made by the authority alone, as ordinary instances: at most 4,096 a layer and 64 a
tick. One whose row stays is never touched, so an opened chest stays open.

**When**: `Near` (tiles round viewers, default), `Load` (all of `Bounds` before the start), `Baked` (rows saved as ordinary fields and groups,
no graph needed). Far tiles keep the rows with the lowest keys: the same trees, but fewer, thinned over a band (V9).

Rivals: a graph run for each object is a thousand runs for a thousand rocks (V1). A Luau library over `MaskService:Scatter`, as `IsleStrew`, does not
know what to run again.

#### In a script

```luau
local g = NodeGraph.Graph.newPlacement()
local faces = g:AddNode("place.surface", { spacing = 0.6 })
local slope = g:AddNode("place.slope")
local steep = g:AddNode("place.keep", { column = "slope", from = 60, to = 120, soft = 10 })
local mine = g:AddNode("place.script", { module = "AboveTide", reach = 0 })
local ivy = g:AddNode("place.foliage", { species = "Ivy", turn = "normal" })
g:Link(faces, "rows", slope, "rows") -- and so on
g:CommitTo(graph) -- a PlacementGraph

layer.Graph, layer.Surfaces = graph, "Pillars" -- a tag
layer:SetNumber("Water", 4) -- live
layer:RemoveNear(position, 2) -- a hand edit
local rows = layer:GetRows(low, high) -- buffers by column

-- ModuleScript AboveTide, under the graph. Called once for a batch.
return function(rows, count, numbers)
	for i = 0, count - 1 do
		local y = buffer.readf32(rows.Position, i * 12 + 4)
		buffer.writef32(rows.Keep, i * 4, if y > numbers.Water then 1 else 0)
	end
end
```

A `script` node runs on the owner's thread, since a VM has one, and the tile then goes on on a worker. In front of `models` or `buffer` 4 batches run a tick, in the
order of layer and tile, and nothing is cut off by time (V6). Shown work gets 1 ms a tick. A script sees rows and numbers, no world. With `Check` on, a
batch runs again in two swapped halves, and a difference is an error: hidden state. An error, or running out of `StepBudget`, keeps the
old rows and is logged once.

Studio shows the canvas that exists, rows and ms on each node, rows of a chosen node as dots, sliders, `Bake` and waiting edits; click a thing to move it.

### Placement

| data | lives | who marks change | crosses, bytes a frame | decides or only shown |
|---|---|---|---|---|
| graph, numbers, edits | ECS | the writer | 0, saved and sent on change | decides |
| stamps, kept columns, keys | CPU, for each tile | tile run | 0 | decides |
| foliage rows, 32 bytes | CPU list and card | tile whose hash moved | still 0; 32 KB a tile of 1,000 | only shown |
| instance points, 48 bytes, whole blocks | the same | the same | still 0; 196 KB a touched block | only shown |
| live numbers for `card` | card | the writer | 64 bytes a layer while they move | only shown |

The owner's thread, in `PreSimulation`, finds changed sources, orders tiles by distance, copies handles, runs `script` batches
and publishes: what decides by count, what is shown in 0.3 ms, one tile at least. It waits only for a due tile with colliders near a body. `TaskScope` workers run whole tiles
and wait for nothing.

At 83 m a second (300 km/h), grass at 0.5 m out to 56 m asks for 20,000 new rows a second: 25 ms of one worker. So rows are made on the CPU, everywhere.

`card` is a **late step**: a GLSL function over rows already on the card. From a row and the live numbers it writes scale, tint and offset to a
second copy that is drawn. A game writes it: frost by height, a wave of colour. It runs
when a number moved. Nothing comes back.

### Instruments

| counter or span | at which dispatch point | unit | proves |
|---|---|---|---|
| `placement.tiles.run`, by reason: new, paint, ground, part, road, water, number, graph, edit | tile start | count | only what changed runs |
| `placement.rows.tested`, `.out`, `.thinned`, `.hidden` | end of a run | count | cost a row, limits |
| `placement.waiting`, `placement.missing` (nearest) | survey | tiles, metres | holes in front of a viewer |
| spans `placement.run`, `.script`, `.publish` | the three stages | ms | budgets |

Counters are always on. Records `placement.tile`, `.publish` and `.edit` go into a new hook family `placement`, off by default, in
`docs/hooks.toml`; the mask is widened as the video page says. K7 and K8 count the bytes sent. `layer.Changed` gives a script the changed boxes once a tick.

### Goes away

| old part | keep, modernise, replace, delete | proof | in slice |
|---|---|---|---|
| `IsleStrew` in `builtin_demos/SurvivalIsles` | replace by a graph | same kinds, counts within 10 %, none on a road or in a house | PG9 |
| `FoliageField.Generator` | delete | only tests register one `[C]` | PG9 |

### Slices

| id | what | done when | command | cost limit | stop when |
|---|---|---|---|---|---|
| PG1 | module `placement` at L8: rows, 14 nodes, sources `paint`, `surface`, `ground`, output `foliage`, mode `Load`, bench | P1: one hash at 1, 3 and all workers and in two presets. P2: 64 tiles equal one big box. P3: the ladder is measured and written here | `just test engine.placement.tiles` (new); `just bench suite.engine.placement.bench` (new) | the ladder | U5 over 5 us a point |
| PG2 | stamps, watched sources, live numbers, wider road and water search (K5) | P4: after 200 random edits of all sources the rows equal a fresh build. P5: tiles run are under 3 times those changed. P6: a still world runs 0 | `just test engine.placement.live` (new) | 0.5 ms a tick on the owner | P5 fails twice: finer stamps, then ask |
| PG3 | rows on parts: faces, ride along, `children`, `instances`, demo `Pillars` (new) with 40 rocks | P7: a dragged rock runs 0 tiles; 0.2 s after rest its dress equals a fresh one; a 513th hides. P8: each of 5,000 rows lies within 5 cm of `ClosestSurface` (`SurfaceMasks.hpp:176`), also after a ride | `just test engine.placement.ride` (new) | 100 ms to dress 5,000 rows | P8 fails: rows ask the drawn mesh, not its collider |
| PG4 | tiles round viewers, sizes, far thinning, colliders by tick | P9: over 10 km at 83 m/s no tile is missing within 100 m. P10: two worlds, 1 worker and all, have the same colliders on every tick. P11: over a change of tile size no row jumps and no pixel by over 10 of 255 | `just test engine.placement.stream` (new); P11 also `just render-check "[placement]"` | the ladder | workers are idle and P9 still fails |
| PG5 | service, `script` node, `given`, `PlacementSource`, `buffer`, both languages | P12: one hash in Luau and JavaScript. P13: `Check` catches hidden state, and a sleep in a script moves no `models` tick. P14: of 10,000 random documents none crashes, and each refused pair is named | `just test engine.placement.script` (new) | 4 batches a tick, 1 ms for shown ones | native Luau is over 50 ns a row in the engine |
| PG6 | Studio: canvas, dots of a node, sliders, edits by hand, bake, undo | P15: an edit survives a new density, a new spacing and a reload. P16: a changed slider shows in 100 ms at 100,000 rows | `just test studio.placement` (new) | no work while the panel is hidden | D2 is answered otherwise |
| PG7 | outputs `models`, `sounds`; node `place.stand` from vegetation | P17: 200 huts on slopes under 10 degrees; an opened one stays open through a rule change elsewhere. P18: the hashes of vegetation stand | `just test engine.placement.models` (new) | 64 models a tick | a clone of 10 parts is over 0.1 ms |
| PG8 | `card` late step on foliage, by the function `Place` of [card scene](card-scene.md) | P19: a live number over 1 M plants sends 64 bytes a frame and costs under 0.3 ms on the card. P20: the hash of rows and colliders is the same with the step and without | `just render-check "[placement]"` | 32 bytes a plant it touches | U8 over 1 ms |
| PG9 | what goes away, the guide, the skill row | P21: both have 0 callers | `just dead-code`, `just check-pr` | | counts differ by over 10 % after two tries |
| PG10 | three rounds of optimisation, then this page is pruned | all limits hold or are changed here with a number | `just bench suite.engine.placement.bench` | | a round gains under 5 % |

`Density` 0 to 4, 0 is empty; `Distance` 8 to 4,096 m; `Bounds` up to 32 km a side; `spacing` 0.05 to 512 m. Anything else or not
finite is refused and the old one stays. At most 256 nodes, 65,536 rows a tile, 256 layers and 4,194,304 rows a world: half of what the card holds.

The walk: in `Pillars`, drag a rock across the river: ivy stays on it, reeds leave the bank. Raise `Water` by 2 m: ferns go. Remove a tree, double
the density: it stays gone. A second player sees the same.

### Not doing

- Rows on a round planet, yet. Their lattice is private to `mono.engine/vegetation/src/RoundCells.hpp`. After PG4, if a scene asks.
- Ground in caves (K4). Paint on a part works there.

### Tried and rejected

| idea | number | why | reopen when |
|---|---|---|---|
| all rows made on the card, as [Horizon Zero Dawn](https://www.guerrilla-games.com/read/gpu-based-procedural-placement-in-horizon-zero-dawn) does `[W]` | it would save 25 ms of a worker a second (Placement) | the server needs the rows, and has no card | a flight waits for tiles with all workers busy |

## Part C. What both parts leave open

### Rules that hold in both parts

The village generator keeps these already (`mono.engine/procedural/AGENTS.md`). They bind new code too.

- **Chance is asked for by name.** A random number comes from seed, stream name, whole-number cell and counter, as
  `CounterWord` in `mono.engine/procedural/src/Random.hpp` does. Nothing calls a shared "next number", so a new candidate
  shifts no other. Each decision has a stream of its own: place, turn, kind, tint.
- **An algorithm of chance never changes.** Its first version has fixed test vectors. Another one gets another name.
- **What decides is equal to the bit**, or is rounded to a stated grid before it is hashed or stored. What only lies within
  a tolerance may be shown and never steers a tick.
- **Merges sort by stable key** before they add up or write. Workers write ranges that do not overlap.
- **Whole or not at all.** A cancelled, late or failed run publishes nothing, and what stood before stays. One that fails is
  never kept as an empty success.
- **Checked before it runs.** Counts and lengths of a file, a script or the network are bounded before memory is taken. A
  cycle, a wrong type or a bad number is refused at compile, not found while it runs.
- **A worker touches no world.** It gets copies or shared handles that do not change, and holds no VM value, row or device handle.
- **Names cross files and the network**, numbers of one process never do.

### Open

| id | what is missing | why it matters | goes into |
|---|---|---|---|
| C1 | **Nobody notices when two machines make other land.** `Everywhere` chunks are made by server and client and nothing is sent. Neither part compares them. The old plan had it: compare a digest, throw the local result away, take the authority's bytes, and log generator and key | A body would stand on ground that its player does not see. P1 and A-U7 test for it beforehand, no one catches it in play. Replication has digests to build on (`mono.engine/replication/src/Audit.cpp`) | L7 or L8 |
| C2 | **Land is never kept on disk.** Chunks live in memory alone. Part B has `Baked`, Part A has neither a bake to ordinary assets nor a cache between two starts | After a jump 7 to 20 s of work are done again at each start `[calc]`, Part A. An author also cannot turn a made valley into plain ground and go on by hand. The village path shows how: `RGA1` and `PRD1` files, `UseBaked`, a key that refuses a stale bake (`Artifact.hpp`, `BakedProceduralScene.hpp`) | after L8, if the times of L8 ask for it |
| C3 | **How long old generators stay.** A-D4 keeps the land of a saved world, so the steps it was made with must stay in the program. For how many versions is not said | each change of a shipped step adds a copy that has to be kept and tested. With C2 a world could be baked before its version goes | with A-D4 |
| C4 | **A script cannot see how far it is.** `Progress` and `Cancel` of `ProceduralService` go away in L10. The new surface has `ReadRows`, which is nil until a chunk stands, and no count of what is waiting. The same holds for `GetRows` | a game cannot draw a loading bar for its own land | L7 and PG5: one call that gives wanted, running and standing, as counts |
| C5 | **Edits of rows that vanished are not shown.** In Part A such an edit is kept and has no effect. Part B lists its waiting edits in Studio, Part A lists nothing | hand work seems lost. The old plan offered three ways: point it at another row, make it a thing of its own, or drop it | L9, in `World Layers`, like PG6 |
| C6 | **A model that is missing.** PG7 makes ordinary instances of a row's model and does not say what happens when it is not there, nor whether a row can hand numbers or tags to the thing it makes | never half a hierarchy: the whole `Model`, a fallback the graph names, or nothing with one line in the log. Columns given to the copy as attributes are what the [prefab plan](prefab-package-system.md) would need | PG7 |

### Other makers on the same kernel

The old plan wanted navigation tiles, baked animation, generated pictures and sounds to run on one kernel with land and
placement. None does, and none has to: graphs (`ang`) and tasks ([TASKS.md](../engine/TASKS.md)) are shared already. Ask again
when a second system needs chunks that read each other, a ceiling and a planner. Navigation tiles are the likeliest
([navigation plan](navigation-ai-system.md)): they are made by square and go stale by box.

### Not doing

One virtual machine for all graphs. Players' machines that generate for others. A solver over the whole world. Machine
learning in what decides. Native plug-ins from a game.
