# Placement graph plan

**Status: proposed.** Hardens the placement part of [procedural generation](procedural-generation.md).
Checked against `8e072235a` on 2026-12-31. Nothing is built. Keeps rules V1 to V10 of [the video page](../video-features.md).

Tags: `[C]` read in our code, `[M]` measured here, `[U]` asked for, `[W]` from the web, `[G]` a guess with a probe. Every
limit in ms or MB is a **target** until PG1 measures it.

## Goal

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

## Decisions for you

| # | question | recommended | if not |
|---|---|---|---|
| D1 | what does the dress of a rock do while the rock is dragged? | it rides along, and dresses itself anew 0.2 s after the rock rests | anew all the time: ivy flickers under the mouse |
| D2 | you moved one tree by hand, then changed the rule. What wins? | your tree. It stays, also when the rule would no longer put one there | the rule: hand work is lost with each change |

Assumed, say if wrong: saved are rules, numbers and hand edits, and rows only after Bake. A client changes only layers it made itself.
`VegetationLayer` stays.

## Known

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

## Unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | what does a row cost? | the ladder | 1 M rows through grid, height, slope, density and spacing, one thread, C++ at `-O2` | over 5 us: a kernel for the card first | `[M]` 1.25 us of thread time at load 70, so 1 M is by arithmetic 0.15 s on 8 threads |
| U2 | how much is spent on the rim? | tile size | the same run, tiles of 32 spacings | over half: larger tiles | `[M]` 43 % of the places tested; at 64 spacings 25 % |
| U3 | can Luau take part? | V5 | a loop over a buffer of 4,096 rows, Luau 0.749 | over 100 ns: preview only | `[M]` 8 ns a row with `--!native`, 212 without |
| U4 | does the graph runner fit one tile? | up to 30 nodes | arithmetic, K1 | over 5 %: fuse nodes | 7.5 us of 620 us a tile: 1.2 % |
| U5 | what does scatter on a real mesh cost? | U1 was a height | `just bench suite.engine.scene.bench.surfacemasks` | over 5 us a point: a smaller first scene | open, first act of PG1 |
| U6 | how many tiles really change under a moving river or road? | the point of the plan | PG2 counts them against a full run | over 3 times those whose rows changed: finer stamps | open |
| U7 | does a script give equal bits on x64 and arm64? | a `script` in front of `colliders` | the probe U7 of [layered generation](layered-generation.md) | no: it stays refused there | open, not ours |
| U8 | what does rewriting 1 M rows on the card cost? | PG8 | the kernel of PG8 over 1 M plants, timed by the profiler | over 0.3 ms: only plants with a mesh | open |

## Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| map | text of `PlacementGraph` (new) | a compiled plan | `ang` document with a version | `placement` (new) | on change | refused by name, the old plan stays |
| join | paint, ground, roads, parts, water bodies | tile | a copy or a shared handle, and a **stamp** | the source | when a tile starts | tile waits with its old rows |
| join | layered generation, any module | nodes `given`, `source` | `PlacementSource` (new): name, box in; columns and signature out. Layers give rows (id, place, turn, kind) and fields (height, slope, flow, deposit, height of still water, way to a path); `ChunksChanged` (new) is the mark | who registers it | when a chunk stands | the node is empty and says so |
| join | rows | foliage, instance groups, colliders | packed rows | `placement` | owner's thread, inside a budget | old rows stay |
| link | hand edit | row | the row's 64-bit key, its place and its node | layer | on save, load, regrow | see "Edits by hand" |
| join | `vegetation` | node `place.stand` | rows in, rows with species out | `vegetation`, a named lateral edge | registry made | unknown node: the graph is refused |
| join | server | clients | graph, numbers, edits, never rows | replication, as for `VegetationLayer` | on change | the client keeps what it had |

Not touched: physics solver, wire format, save container, `ScatterService` (cover without rows), [distant cells](../../engine/HLOD.md).
"Nothing grows under me" and how a plant leaves or comes back belong to [foliage look](foliage-look.md). Rows under a house stay and are hidden; `colliders`
and `GetRows` (new) ask its `IsBlocked` (new). Rows go only by rules of their own graph.

### What it takes over from procedural-generation.md

"Placement sets", "Prefab integration", "Core, halo, and ownership", "Authored overrides", the local half of "Constraints and
validation", and phases 3 and 4 where they place things. It allows no script node and wants its own scheduler and artifacts: here there is one
for batches, and `TaskScope`, stamps and the outputs that exist. Layered generation takes the chunks and the village generator.

## Model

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
this layer; [plant graph](../plant-graph.md) makes only the falling `Model`.

**Decide or show** (V4). `colliders`, `models` and `buffer` decide; the rest is shown. Compile walks back from a deciding output and
refuses by name: `card` before any of them; `script` before `colliders` until U7 is answered; and every output but `models` behind a layer with
`Runs = Server`. Behind a `script`, `buffer` answers on the authority alone. What decides uses only `+ - * /`, the root and K14. Colliders stand near bodies on a
tick counted from the start, as K10, and the tick waits for them. `models` are made by the authority alone, as ordinary instances: at most 4,096 a layer and 64 a
tick. One whose row stays is never touched, so an opened chest stays open.

**When**: `Near` (tiles round viewers, default), `Load` (all of `Bounds` before the start), `Baked` (rows saved as ordinary fields and groups,
no graph needed). Far tiles keep the rows with the lowest keys: the same trees, but fewer, thinned over a band (V9).

Rivals: a graph run for each object is a thousand runs for a thousand rocks (V1). A Luau library over `MaskService:Scatter`, as `IsleStrew`, does not
know what to run again.

### In a script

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

## Placement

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

## Instruments

| counter or span | at which dispatch point | unit | proves |
|---|---|---|---|
| `placement.tiles.run`, by reason: new, paint, ground, part, road, water, number, graph, edit | tile start | count | only what changed runs |
| `placement.rows.tested`, `.out`, `.thinned`, `.hidden` | end of a run | count | cost a row, limits |
| `placement.waiting`, `placement.missing` (nearest) | survey | tiles, metres | holes in front of a viewer |
| spans `placement.run`, `.script`, `.publish` | the three stages | ms | budgets |

Counters are always on. Records `placement.tile`, `.publish` and `.edit` go into a new hook family `placement`, off by default, in
`docs/hooks.toml`; the mask is widened as the video page says. K7 and K8 count the bytes sent. `layer.Changed` gives a script the changed boxes once a tick.

## Goes away

| old part | keep, modernise, replace, delete | proof | in slice |
|---|---|---|---|
| `IsleStrew` in `builtin_demos/SurvivalIsles` | replace by a graph | same kinds, counts within 10 %, none on a road or in a house | PG9 |
| the sections named above | replace by a link here | the page reads without them | PG9 |
| `FoliageField.Generator` | delete | only tests register one `[C]` | PG9 |

## Slices

| id | what | done when | command | cost limit | stop when |
|---|---|---|---|---|---|
| PG1 | module `placement` at L8: rows, 14 nodes, sources `paint`, `surface`, `ground`, output `foliage`, mode `Load`, bench | P1: one hash at 1, 3 and all workers and in two presets. P2: 64 tiles equal one big box. P3: the ladder is measured and written here | `just test engine.placement.tiles` (new); `just bench suite.engine.placement.bench` (new) | the ladder | U5 over 5 us a point |
| PG2 | stamps, watched sources, live numbers, wider road and water search (K5) | P4: after 200 random edits of all sources the rows equal a fresh build. P5: tiles run are under 3 times those changed. P6: a still world runs 0 | `just test engine.placement.live` (new) | 0.5 ms a tick on the owner | P5 fails twice: finer stamps, then ask |
| PG3 | rows on parts: faces, ride along, `children`, `instances`, demo `Pillars` (new) with 40 rocks | P7: a dragged rock runs 0 tiles; 0.2 s after rest its dress equals a fresh one; a 513th hides. P8: each of 5,000 rows lies within 5 cm of `ClosestSurface` (`SurfaceMasks.hpp:176`), also after a ride | `just test engine.placement.ride` (new) | 100 ms to dress 5,000 rows | P8 fails: rows ask the drawn mesh, not its collider |
| PG4 | tiles round viewers, sizes, far thinning, colliders by tick | P9: over 10 km at 83 m/s no tile is missing within 100 m. P10: two worlds, 1 worker and all, have the same colliders on every tick. P11: over a change of tile size no row jumps and no pixel by over 10 of 255 | `just test engine.placement.stream` (new); P11 also `just render-check "[placement]"` | the ladder | workers are idle and P9 still fails |
| PG5 | service, `script` node, `given`, `PlacementSource`, `buffer`, both languages | P12: one hash in Luau and JavaScript. P13: `Check` catches hidden state, and a sleep in a script moves no `models` tick. P14: of 10,000 random documents none crashes, and each refused pair is named | `just test engine.placement.script` (new) | 4 batches a tick, 1 ms for shown ones | native Luau is over 50 ns a row in the engine |
| PG6 | Studio: canvas, dots of a node, sliders, edits by hand, bake, undo | P15: an edit survives a new density, a new spacing and a reload. P16: a changed slider shows in 100 ms at 100,000 rows | `just test studio.placement` (new) | no work while the panel is hidden | D2 is answered otherwise |
| PG7 | outputs `models`, `sounds`; node `place.stand` from vegetation | P17: 200 huts on slopes under 10 degrees; an opened one stays open through a rule change elsewhere. P18: the hashes of vegetation stand | `just test engine.placement.models` (new) | 64 models a tick | a clone of 10 parts is over 0.1 ms |
| PG8 | `card` late step on foliage, by the function `Place` of [card scene](../card-scene.md) | P19: a live number over 1 M plants sends 64 bytes a frame and costs under 0.3 ms on the card. P20: the hash of rows and colliders is the same with the step and without | `just render-check "[placement]"` | 32 bytes a plant it touches | U8 over 1 ms |
| PG9 | what goes away, the guide, the skill row | P21: both have 0 callers | `just dead-code`, `just check-pr` | | counts differ by over 10 % after two tries |
| PG10 | three rounds of optimisation, then this page is pruned | all limits hold or are changed here with a number | `just bench suite.engine.placement.bench` | | a round gains under 5 % |

`Density` 0 to 4, 0 is empty; `Distance` 8 to 4,096 m; `Bounds` up to 32 km a side; `spacing` 0.05 to 512 m. Anything else or not
finite is refused and the old one stays. At most 256 nodes, 65,536 rows a tile, 256 layers and 4,194,304 rows a world: half of what the card holds.

The walk: in `Pillars`, drag a rock across the river: ivy stays on it, reeds leave the bank. Raise `Water` by 2 m: ferns go. Remove a tree, double
the density: it stays gone. A second player sees the same.

## Not doing

- Rows on a round planet, yet. Their lattice is private to `mono.engine/vegetation/src/RoundCells.hpp`. After PG4, if a scene asks.
- Ground in caves (K4). Paint on a part works there.

## Tried and rejected

| idea | number | why | reopen when |
|---|---|---|---|
| all rows made on the card, as [Horizon Zero Dawn](https://www.guerrilla-games.com/read/gpu-based-procedural-placement-in-horizon-zero-dawn) does `[W]` | it would save 25 ms of a worker a second (Placement) | the server needs the rows, and has no card | a flight waits for tiles with all workers busy |
