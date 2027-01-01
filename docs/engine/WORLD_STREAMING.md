# World streaming

A large world is cut into named cells. Each player is sent the cells near them, and the server may put to rest, or out
of the world, what nobody is near. For the properties and methods a game uses, read [worlds and
streaming](../../skills/atomic-worlds-streaming/SKILL.md). This page says how it works, why, and what a change has to
keep. What is missing is in [the plan](../system-plans/worlds.md).

It is off until `WorldStreamingService.Enabled` is on. A world without it is one cell that is always loaded: everything
is sent, nothing rests, nothing is fetched. There is no second way to load, send or draw a world.

## Parts

| Part | Where |
|---|---|
| Cell names, grid, states, the order of demand | `world/CellGrid.hpp`, `CellState.hpp`, `CellDemand.hpp` |
| Who owns a position, groups too | `world/CellSpace.hpp`, `scene/streaming/StreamingRegions.hpp` |
| Settings, declared cells, members, leases, events | `scene/streaming/` |
| Bundle format and its limits | `assets/CellBundle.hpp` |
| Bake, fetch, check, publish, let go | `game/CellBake.hpp`, `game/CellStreamer.hpp` |
| Which cells each client is sent | `replication/SpatialInterest.hpp`, `mono.server/src/CellInterest.hpp` |
| Cells and their content on a client | `mono.client/src/ClientCells.cpp`, `ContentResidency.hpp` |
| Cells past a wormhole | `scene/streaming/PortalInterest.hpp` |
| Cells that rest or leave the world | `scene/streaming/CellSimulation.hpp`, `world/CellSpill.hpp` |
| An origin that follows the players | `world/WorldOrigin.hpp`, `scene/streaming/WorldOrigin.hpp` |
| The Studio panel | `mono.studio/src/StreamingCells.hpp`, `StreamingPanel.cpp` |

The `StreamedTown` demo uses all of it.

## Cells and groups

- A cell is a box of an even grid. Its name is the place, `cell` and three whole numbers, as `Town/cell/-12/0/7`. Names
  go into files and messages. Numbers of a process never do.
- What is in a cell is what `AssignCells` finds there. A whole subtree belongs to the cell of its pivot. So no model is
  cut in two, and no child outlives its parent.
- `StreamingMode` on an instance is `Automatic`, `AlwaysLoaded` or `Children`. What has no cell is always loaded.
- Cells are `StreamingCell` instances under `WorldStreamingService`, so saving, undo and team edits carry them as they
  carry any instance.
- A `StreamingRegion` is a box or a ball. Without `Group` it asks for the cells it touches. With `Group` it is a cell of
  its own, off the grid, because a box cut to cells would take the ground round a dungeon along.
- `CellSpace::OwnerOf` is the one answer to who owns a position. It asks groups first and the grid after them. The
  smallest group wins, then the lower number. Ask nothing else.
- A region in something that itself streams is ignored, and Validate says so.
- A world has at most 65,536 cells and 256 regions. A cell edge is 4 m to 16,384 m. A region reaches at most 4,096 m
  from its middle.

## What asks for a cell

Everything that wants cells is a named source: a player's character, a camera, a listener, a mouth, a lease of a script,
a region. Sources give one sorted list, the same whatever order they came in. A class goes before distance:

join, gameplay, travel, near safety, seen through a mouth, seen by the camera, heard, guessed ahead.

- Each source has a range to enter and a larger one to leave, so a line between cells does not load and drop each tick.
- Distance is to the cell's box and not to its middle.
- A moving viewer asks ahead by `LookaheadSeconds`.
- Seeing a mouth asks for the cells behind it, at most three mouths deep and eight views for one source. A view that
  would cover less than a 4,096th of the picture is dropped. Standing near a mouth asks for them as gameplay does.

A cell goes through `Absent`, `Requested`, `Preparing`, `Staged`, `Active`, `Cooling`, `Evicting`, or `Failed`. Each
step raises a revision. A result for an older revision is thrown away, which is what makes a cancel safe.

## Bundles

A bake writes one file for each cell, named by what is in it. A publish fetches them in blocks of two by two by two, and
a group alone.

- Bytes are checked whole, into a description of their own, before anything touches the world. Then the cell comes in
  whole, between two ticks. Half a cell never exists.
- A cell's row keeps its old bundle until a whole bake succeeds. One refused cell keeps every last good one.
- A new bundle on a row of a running world is fetched and made ready while the old cell stays, and then swapped.
- A viewer builds a cell by itself only when its policy is `PresentationOnly` and all in it is scenery. The server
  checks at start that the published bundle is what its world holds, and sends the cell itself if not. Every other cell
  reaches a client by replication.
- A world file that leaves its cells in bundles is format 4. Older builds refuse it. Studio writes whole worlds and
  opens both.
- `just cell-fuzz` gives the reader broken files.

## What each client is sent

The server holds the whole world and narrows what each client gets. Services, privacy, `ReplicatedFirst` and cells are
one question, asked once for each publish.

- Leaving range is a forget and never a destroy: the thing lives and its handle stays.
- A client that is 20 publishes behind has its range cut by a fifth, down to a quarter. After 120 good ones it grows a
  step. So on a bad link the far comes late and the near in time. Numbers: `SpatialPressure`.
- A row with no place, such as a chat member, counts as half way out. Behind the parts of a new cell it came after the
  scripts had looked for it.
- A connection with no player is sent the cells round the doors to other worlds ([wormholes](WORMHOLES.md)).
- A client's lease counts only for what that client builds itself and is never sent. A game that lets a client ask for
  more uses a `RemoteEvent` and decides on the server.

## Cells with nobody near

Three rings round whoever plays, decided every fourth tick, ahead of everything that simulates, from the state of the
world alone. That is why a replay does the same.

| Ring | What happens |
|---|---|
| Within `SimulationRange` | It runs |
| Further out | One whose `Simulation` lets it rests. Bodies, characters, animations and scripts stop where they are, still solid and seen |
| Past `LeaveRange` for `GraceSeconds` | One with `UnloadWhenEmpty` or `OfflineAdvance` leaves the world and comes back under the same handles |

- Nothing rests unless a game asks for it. A player's own character never does. What welds and joints connect rests
  together.
- A moving body that is about to reach a stored cell brings it back in the same tick. One that slides into a resting
  cell stops at the edge with its speed kept.
- A resting script's `task.wait` goes on where it was. A script that left with its cell starts from the top. Waits on a
  tween, on `WaitForChild` or on an answer from outside run on.
- Cloth, soft bodies and particles do not rest.
- Time away is never caught up by itself. `CellResumed(cell, seconds)` tells the game, and only for `OfflineAdvance`
  cells.

### The spill

A cell that left is held as the bytes of `ecs::Store::Shelve`: every row, speeds and handles too. A host writes them to
a folder of that run.

- **It is not a save.** It is gone when the world closes. What a game must keep goes into a DataStore.
- What the world does never waits on the disk. A cell is in memory until its file is whole. It is read ahead at 1.25
  times its range, and at once on the world thread if it is needed sooner.
- A full or broken disk keeps the cell in the world. The log says so and nothing is tried for 30 seconds. That is the
  one way in which a live run and its replay can differ.
- `--cell-spill-megabytes` is 8,192 for each world. `--cell-spill-directory` names the place, else `/var/tmp`.
- A start deletes only folders a crash left behind: right name, its lock free, and nothing in it but what a spill
  writes.
- A checkpoint holds the stored cells too, because another host cannot read this disk.

## Players and the edge

Everything that moves a player's body goes through `HoldAtRegions`. A player stops at the edge of a group that is not
all there for them: not in the world, not loaded by the script, or not yet on their machine. The server knows the last
from what the client acknowledged, writes it on the player (`RegionPasses`), and the client's prediction stops at the
same row.

A plain cell holds nobody. Its ground is always in the server's world, or comes back in the tick it is needed.

A far distance never loads an `Inside` or `Manual` group. Walking over a dungeon does not load it. A mouth in it counts
as its door, and the rider waits in the throat.

Travel into another world is the body transfer of [wormholes](WORMHOLES.md). A body that arrives in a stored cell has
the cell back before its first step (`ReadyCellAt`).

## Bring a world over

1. Turn on `WorldStreamingService.Enabled`. Choose a `CellSize` near the distance a player sees across a room or a
   street, not the view distance.
2. In the World Streaming panel: Declare cells, then Validate.
3. Put what every player needs at once under something set to `AlwaysLoaded`: spawns, parts of global scripts, a sky
   box.
4. Choose `Simulation`. `SuspendWhenEmpty` for most cells, `UnloadWhenEmpty` for large ones few visit, `OfflineAdvance`
   where scripts catch up.
5. Put a region with `Group` and `Load` set to `Inside` round an interior, and one with `Always` round what must run
   with nobody near.
6. Compare, and put right any cell it refuses. Bake proxies ([HLOD](HLOD.md)). Publish.
7. Record a path through the busiest part and read Budget against `MaxActiveCells` and `MemoryBudget`.

Studio holds whole worlds and never lets a cell go, so nothing being edited can be lost. Split and Merge halve and
double `CellSize`, because the grid is even. A merge of cells that are set differently is refused.

## Rules for a change

- A boundary of a world carries copies and names, never a pointer, a handle or a `WorldId`.
- Loading may be late. It may never decide a result of the simulation. Collision and scripts are there before the
  tick that needs them.
- Cells are published in the order of their names, so workers that finish in another order change nothing.
- Cells say who wants what. Renderer, sound, physics, delivery and replication stay the owners of what they hold. There
  is no second cache, scene or protocol.
- Every count from outside has a hard limit, checked before memory is taken.
- A client hint never widens what the server sends.

## Measured

December 2026, `bench` preset, 24 threads, a machine that did other work too. Read the ratios.

| What | Number |
|---|---|
| `StreamedTown`, connect to joined, streaming off and on | 24.6 s and 1.0 s |
| Entities held by its client | 12,816 and 450 |
| One of 100 clients over 25,600 entities, whole world and cells | 22,400 and 611 bytes a tick |
| Choosing the cells of 100 clients out of 1,600 | 0.18 ms a publish |
| Load a world of 17,408 instances whole | 126 ms |
| The same from 1,024 bundles | 264 ms, paid once at start |
| Check and prepare one bundle | 0.07 ms |
| The resting step, a million instances | 0.45 ms in four ticks |
| The same with four cells leaving | 7.8 ms |
| A viewer waits for 68 cells, from a cold store on the same disk | 10.4 ms |
| Travel to a town in another process | 950 ms |

A client that walks at 8 m/s through cells of 64 m on a bad link, with a range of 192 m:

| Link | Loss | Cells late | Time without a cell within 64 m | Range it shrank to |
|---|---|---|---|---|
| 4,000 kbit/s | 10 % | 0 | 0 | 0.8 |
| 4,000 kbit/s | 30 % | 76 | 0 | 0.25 |
| 1,000 kbit/s | 0 % | 46 | 0 | 0.64 |
| 1,000 kbit/s | 30 % | 28 | 0.6 % | 0.25 |

Benches: `cellstreaming`, `cellsimulation` and `sparseworld` in `mono.engine/game/benchmarks`, `CellsOverLink.cpp` and
`SpatialInterest.cpp` in `mono.engine/replication/benchmarks`, `PortalInterest.cpp` in `mono.engine/scene/benchmarks`,
`CellInterest.cpp` and `CellTravel.cpp` in `mono.server/benchmarks`. `just bench` lists their names.

## Tried and refused

| Idea | Why not |
|---|---|
| Fading each part of a cell with `LocalReveal` | 0.67 ms a frame more at 1,024 parts and 14.5 ms at 16,384: each write sends the row again |
| The same for 512 parts at most | The worst step in the picture was as large as with none. 43 of 67 cells got no part that fades |
| Holding the other parts back until the fade ends | Worse: the proxy is gone by then. A step of 120.9 of 255 against 19.9 |
| One download for all cells of a world | The first cell brought all 5.3 MB, and a tick took 27 ms |
| Reading every instance again when a part comes or goes | 142 ms at a million instances |
| A save of what a run changed | A start begins from the file. What lasts is for the game to write |
