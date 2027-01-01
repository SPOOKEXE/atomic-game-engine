# World streaming plan

## Status

Phases 0 to 5 are built: a world can be cut into named cells, baked into
bundles, put back whole before play, sent to each client only where that client
is, filled in with scenery each client builds for itself, and seen or entered
through a wormhole. Phase 6 is built: a cell can stop simulating while nobody is
near it, and leave the world for the disk while nobody is in range. Nothing of
that outlives the run: a world that starts again starts from its file. Regions
are built: boxes and balls that stay loaded, load by distance, load for who goes
in, or load when a script says so. Phase 7 is built where travel meets cells, and
phase 8 found nothing left to remove. The Studio panel is built; its limits are
listed under it below.

| Part | Where it is |
|---|---|
| Cell names, grid, spans, state machine, demand order | `world/CellGrid.hpp`, `CellState.hpp`, `CellDemand.hpp` |
| Settings, declared cells, membership, interest sources, leases, events | `scene/streaming/` |
| Regions, groups and the one query for who owns a position | `world/CellSpace.hpp`, `scene/streaming/StreamingRegions.hpp` |
| Bundle format and its limits | `assets/CellBundle.hpp`, fuzzed by `just cell-fuzz` |
| Bake, partitioned world files | `game/CellBake.hpp`, `UniverseFileOptions::BakedCells` |
| Requests, checking, staging, publication, eviction | `game/CellStreamer.hpp` |
| Which cells each client is sent, shrinking under pressure | `replication/SpatialInterest.hpp`, `mono.server/src/CellInterest.hpp` |
| Client cells and content that goes with them | `mono.client/src/ClientCells.cpp`, `ContentResidency.hpp` |
| Cells behind a wormhole's mouth | `scene/streaming/PortalInterest.hpp` |
| Cells that rest or leave the world while nobody is there | `scene/streaming/CellSimulation.hpp` |
| Where the cells that left the world are, for one run of it | `world/CellSpill.hpp`, `parallel/FileLock.hpp` |
| Travel into a streamed world | `scene/portals/PortalTransfer.hpp`, `ReadyCellAt` |
| A world origin that follows the players, cells named across a move, and what scripts see of it (X9) | `world/WorldOrigin.hpp`, `scene/streaming/WorldOrigin.hpp` |
| World Streaming panel and overlay in Studio | `mono.studio/src/StreamingCells.hpp`, `StreamingPanel.cpp` |
| `WorldStreamingService` in Luau and JavaScript | `script/src/StreamingMethods.cpp` |
| Publishing and opening in Studio | `mono.studio/src/StreamedWorlds.hpp` |
| Example | `StreamedTown.luau`, with a dungeon, a vault in it and a mill that stays loaded |

Decisions the build made that the sections below leave open:

- Cells are authored as `StreamingCell` instances under `WorldStreamingService`,
  not as a section of their own in the world file. Saving, packaging,
  replication, undo and team edits carry them as they carry any instance.
- A cell's contents are whatever `AssignCells` finds there. `StreamingMode` on an
  instance is `Automatic`, `AlwaysLoaded` or `Children`. The always-loaded group
  is everything with `AlwaysLoaded` and everything that has no cell.
- A world file that leaves its cells in bundles is format 4. An older build
  refuses it instead of opening half a world. Studio always writes whole worlds
  and opens either kind.
- The bundle's content root is on the cell's row, so a host or client takes the
  bundle the world was saved with or none.
- `game` links no transport. A product hands its delivery client over through
  `CellSourceOf`.
- A viewer builds a cell for itself only when its policy is `PresentationOnly`
  and everything in it is scenery (`IsSceneryOnly`). The server checks at start
  that the published bundle is what its world holds, and sends the cell itself
  when it is not. Every other cell reaches a client through replication.
- A script's lease on a client affects only what that client builds for itself,
  and is never sent to the server. A server script's lease may name a player and
  a priority. A game that wants a client to ask the server uses a `RemoteEvent`
  and decides there.
- The renderer and the window layer report no lost device anywhere, so there is
  no rebuild to hook. Live cells keep no device handle, so the content scan that
  fills the renderer at a join would fill a new one.

- A cell's name starts with its place. A connected client's world has no name of
  its own, so the host writes the place on `StreamingSettings::Place` and both
  sides say the same cell name.
- A row with no position, such as a chat member, scores in the middle of the
  distance falloff on the server. Scripts read those rows, and behind a few
  hundred parts of a new cell they arrived after the scripts had looked.

- Seeing a wormhole asks for the cells behind it as `PortalView`, at most three
  mouths deep and eight views for one source, and a view that would cover less
  than a 4,096th of the picture is dropped. Standing near a mouth asks for the
  same cells with their collision.
- Whoever reaches the far mouth before its ground is there waits in the throat.
- A world drawn through another world's window takes its interest from the mouth
  it is seen through, and a connection with no player there is sent those cells.

- The server simulates every cell unless `WorldStreamingService.Simulation` or a
  cell's own `Simulation` says otherwise, so a game gets this by asking for it.
- Within `SimulationRange` of a player, a lease or a window into the world a cell
  runs. Further out it rests: bodies, characters, animations and scripts stop
  where they are and stay solid, visible and in queries. Past `LeaveRange` and
  `GraceSeconds`, a cell with `UnloadWhenEmpty` or `OfflineAdvance` leaves the
  world and comes back under the same handles. A player's own character never
  rests, and subtrees joined by a weld or a joint rest together.
- The step runs before anything that simulates, every fourth tick, and reads only
  the world. That is what makes it replay.
- A moving body about to reach a stored cell brings it back in the same tick, so
  nothing falls through ground that is not there.
- A resting script's `task.wait` takes up where it stopped. A script that left
  with its cell starts again from the top when it returns. Waits on a tween, on
  `WaitForChild` or on an answer from outside run on, and cloth, soft bodies and
  particles do not rest.
- `CellSuspended` and `CellResumed(cell, seconds)` tell a game when a cell stops
  and starts. `seconds` is how long an `OfflineAdvance` cell stood still and zero
  for any other. Nothing is caught up unless the game does it there.
- A cell that leaves the world is held as the bytes `ecs::Store::Shelve` writes,
  which keep everything the rows hold, velocities too, and the handles. A host
  gives them to a `world::CellSpill`: a directory made by this run and deleted
  when the world closes. No other run reads it, and it is not a save. What a game
  has to keep goes through DataStore, written by the game.
- The directory is `atomic-cell-spill-<pid>-<nonce>` under the one
  `server.cell-spill-directory` names, or `/var/tmp`. A run holds a lock on a
  file in it for as long as it lives. The first world a process starts looks for
  directories with that name whose lock nobody holds, holding nothing but what a
  spill writes and no links, and deletes those. Nothing else is ever deleted, and
  no path in a game, a world file or a script reaches it.
- Writing is off the world thread, and a cell is in memory until its file is
  complete. A cell 1.25 times its leave range away is read ahead the same way. If
  it is needed sooner it is read at once on the world thread, so what the world
  does never depends on the disk.
- `server.cell-spill-megabytes` is how much one world may write, 8,192 unless it
  says otherwise. A cell that does not fit, or that the disk refuses, stays
  loaded or comes back, the log says why, and nothing is tried for 30 seconds.
- A checkpoint and a snapshot read stored cells back and hold them, so a world
  restored on another host goes on with everything. A hosted world has its spill
  on its host.
- A live run whose disk refused a write keeps a cell that its replay, with a
  working disk, lets go. That is the one way the two can differ.

- Travel is the portal transfer that was there before this plan:
  `script/PortalTransfer.hpp` prepares, commits, waits for the destination's
  answer, keeps a decision journal and a tombstone, and recovers by asking. Its
  tests cover duplicate and lost messages and a separate process under loss.
  What cells add: a body arriving in a stored cell has the cell back before its
  first step (`ReadyCellAt`), and cell rows (`CellMember`, `CellCoverage`,
  `Suspended`) never cross, so the destination's own streaming places what
  arrives. `StreamingMode` crosses as the author set it.
- What crosses is the list of component types `PortalTransfer.cpp` copies, each
  owned by `scene`, plus tags by name, attributes, and any type a game names
  with `RegisterPortalComponent`. A game's type crosses through its own codec,
  must hold no entity handle, and may have a check that refuses a value. A row
  on no list refuses the body before anything is frozen. A destination with no
  room for another tag refuses it whole.
- A body that flies or slides from a running cell into a resting one stops at
  the edge with its velocity kept, and goes on from there when somebody comes.
- One path (8): a world without `Enabled` is one always-loaded cell. Every
  check of `Enabled` is that cell's answer given early: everything is sent,
  nothing rests, nothing is fetched. A partitioned document is read by the one
  world reader and its cells filled by `CellStreamer`, replication has one
  interest predicate with cells narrowing it, and portals have one transfer.
  There was no second path to delete.
- The World Streaming panel (Windows, Engine) shows every declared cell with
  its policy, simulation, bundle, state, ring, the reasons it is wanted,
  members, instances and bytes, and counters for each state. Declare cells and
  Selection always loaded are recorded, so undo and team edit carry them, and
  only declarations and properties are edited. Validate lists contradicting
  ranges, repeated cells, content in undeclared cells, lost placeholders and
  cells a publish still has to bake. Record path follows the edit camera, and
  Budget says the most cells and instances a walk along it wants at once, how
  many arrive together and where it passes `MaximumActiveCells`. Picking a cell
  selects its members. The overlay draws the nearest 512 cells coloured by what
  they do, pinned ones thicker, everything the picked cell's contents touch, the
  range at which each player loads and lets go, what wormholes show them, the
  box of every lease, and every region as the turned box or ball it is, brighter
  when it is a group and pink while it is asked for. In an edit world the player is the edit camera.
- Regions have a table of their own above the cells: load rule, whether it is a
  cell of its own, size, whether it is asked for and how many players are in it.
  A region is placed and resized with the same gizmos as a part. It is picked in
  that table or the Explorer and never by a click in the view, where it is around
  what one wants to pick. Validate names a region that does nothing and why.
- Split halves `CellSize` and Merge doubles it, because the grid is even. A
  cell's policy, simulation, priority and placeholder go to all eight cells it
  becomes, so a split and a merge give back what was there. A merge of cells set
  differently is refused. It is one undo step, and a world that was baked is
  baked again after it.
- Bake proxies makes a coarse mesh of every cell and of every block of 64, which a
  viewer sees while the cells are not loaded (`docs/engine/HLOD.md`). Only what
  changed is made again, it is one undo step, and a box beside the button shows
  the proxies in the edit view. Validate counts the cells that look different from
  theirs. Split and Merge take them away and bake new ones.
- A bake and a publish first save the script tabs that are open. One that cannot
  be saved stops them.
- Rebake reads the tree once and then writes every cell's bundle over several
  frames, with progress and Cancel. Publishing uses the same baker and always
  bakes all. A bake writes nothing until every cell is encoded: files first,
  then the rows' names. One refused cell keeps every last good bundle, and the
  panel names each refused cell and why. Compare does the same without writing,
  and marks each cell same, edited, new, emptied or refused. An edit in the
  middle ends a bake.
- A cell's row keeps its baked root until a whole bake succeeds, so editing a
  cell never changes what is published. In a running world whose cells may rest,
  the cells and groups of the selection (16 at most) are leased, so none is rested
  or stored under an edit. A cell that failed to load shows why, how often it was tried and
  when it is tried again.
- Wormhole cost says what wormholes add along the recorded path, or at the eye:
  far sides seen and arrived at, how deep, loops, and cells and instances wanted
  only because of a mouth. A path is looked at in 256 places at most. Validate
  names mouths that lead nowhere or to a world that is not there, and spawns or
  cells farther apart than one world origin serves.
- Importing a world file loads its cells on the thread that prepares it, in the
  progress window, and can be cancelled. An export's window counts cell bundles.
  Opening a game, opening a universe and importing one fetch the bundles they
  lack on a thread in the same kind of window, with Cancel, and the world that
  is open stays until they are in. One with nothing to fetch opens at once, and
  a game named on the command line is waited for, since there is no window yet.
- Limits: a resize that would pass 65,536 cells or
  leave the 4 m to 16,384 m edge range is refused. Studio holds whole worlds and
  never evicts, so nothing it edits can be lost to eviction.

### Migrating a world

1. Set `WorldStreamingService.Enabled` and a `CellSize` near the distance a
   player sees across a room or street, not the view distance.
2. In the World Streaming panel, Declare cells, then Validate.
3. Put what every player needs at once (spawns, global scripts' parts, a sky
   box) under an instance set to `AlwaysLoaded`, or select it and use
   Selection always loaded.
4. Choose `Simulation` for the world and for cells that differ:
   `SuspendWhenEmpty` for most, `UnloadWhenEmpty` for large ones nobody visits
   often, `OfflineAdvance` where scripts catch up through `CellResumed`.
   Put a `StreamingRegion` with `Group` and `Load` set to `Inside` around a
   dungeon or an interior, and one with `Always` around what must run with
   nobody near.
5. Compare, and put right any cell it refuses. Then Publish. Publishing bakes
   the cells, and the server checks the bundles against its world at start.
6. Record a path through the busiest part and read Budget against
   `MaximumActiveCells` and the memory budget.

### Measured

`bench` preset, Linux, 24 threads, median of 15 at low priority. Other builds
kept the machine busy, so read the ratios and not the third digit. The
whole-world rows are the path every project used before cells. Scene: 1,024
cells of 64 m, 1,024 houses, 17,408 instances.

| Step | Time |
|---|---|
| Save, whole world | 145 ms |
| Load, whole world, 5.7 MB | 126 ms |
| Load the always-loaded part, 0.55 MB | 11 ms |
| Load that part and every cell from 1,024 bundles, 5.3 MB | 264 ms |
| Assign every subtree to its cell | 5 ms |
| Bake 1,024 bundles | 305 ms |
| Check and prepare one bundle | 0.07 ms |
| The same for each of 2 or 4 bundles, on lanes | 0.04 ms |
| `CellStreamer::Tick`, viewer standing | 0.008 ms |
| `CellStreamer::Tick`, viewer walking a metre a tick | 0.03 to 0.3 ms over two runs |

Lanes pay from two bundles, which is where `CellStreamer` starts using them. At
64 bundles they were no faster than one thread on the busy machine, so that end
needs a quiet one. Putting every cell back before play costs 2.1 times a whole
load, which a host pays once at start.

100 clients spread over 25,600 entities, 500 of them changing each tick:

| | Whole world | Cells |
|---|---|---|
| Entities held by one client | 25,600 | 704 |
| Bytes to one client each tick | 22,400 | 611 |
| Publish, for each client | 0.012 ms | 0.008 ms |

Choosing the cells of 100 clients out of 1,600 costs 0.18 ms a publish. The two
times are from the quiet machine of the tables further down.

`StreamedTown.luau`, `release` preset, one server and one client in 640 by 360:

| | Streaming off | Streaming on |
|---|---|---|
| Connect to joined | 24.6 s | 1.0 s |
| Entities held | 12,816 | 450 |
| Parts drawn | 9,804 | 246 |
| Instance rows walked over the run | 9.9 million | 2.2 million |

A join snapshot carries the entity directory, where a free id used to cost nine
bytes. Ids a client never sees are free ids to it, so 36 entities out of 11,500
were 243,539 bytes. Snapshots now write runs of equal slots, and the same join is
129,374 bytes, of which 120,693 is script source.

The tables below are from the `bench` preset with a load average of 2 to 6.

**The resting step**, `just bench suite.engine.game.bench.cellsimulation`, the same town on cells of
32 m, a simulation range of 48 m and a leave range of 128 m:

| Step, one `StepCellSimulation` and its four ticks | Time |
|---|---|
| 1,024 cells resting, nobody near | 0.056 ms |
| A lease walking 4 m a step, cells waking and resting | 0.060 ms |
| The same, 88 cells leaving and coming back | 0.18 ms |

**A sparse world**, `just bench suite.engine.game.bench.sparseworld suite.server.bench.cellinterest`. Eight players walk in a few cells
of a world of up to a million instances. A million takes 0.41 s to build, 0.29 s
to declare and 557 MB.

| Each look or publish | 63 thousand | 250 thousand | a million |
|---|---|---|---|
| `StepCellSimulation` and its four ticks | 0.023 ms | 0.094 ms | 0.45 ms |
| The same, a part made and one dropped | 0.025 ms | 0.093 ms | 0.45 ms |
| The same, four cells leaving | 0.58 ms | 1.9 ms | 7.8 ms |
| `CellStreamer::Tick` | 0.012 ms | 0.055 ms | 0.25 ms |
| Server cell interest, players walking | 0.015 ms | 0.031 ms | 0.080 ms |
| The same, a part made and one dropped | 0.018 ms | 0.034 ms | 0.084 ms |
| The same, a cell leaving or coming back | 0.048 ms | 0.065 ms | 0.12 ms |
| The same, a group region moving | 0.12 ms | 0.45 ms | 1.8 ms |

Before this bench a part made or lost, or a cell that left, made the server read
every instance again: 142 ms at a million. The step that sends cells out of the
world still walks every subtree root, which is the 7.8 ms.

**A slow link with loss**, `just bench suite.engine.replication.bench.cellsoverlink`. A client walks through
cells of 64 m with 16 rows of 128 bytes, 40 ms away each way, asking 1.5 s ahead.
One row in 64 changes ten times a second. A cell is late when it is not whole at
192 m. The session is the datagram one and not QUIC.

| Link | Loss | Speed | Cells late | Median late | Time without a cell within 64 m | Range it shrank to |
|---|---|---|---|---|---|---|
| 4,000 kbit/s | 0 to 2% | 8 m/s | 0 | | 0 | 1 |
| 4,000 kbit/s | 10% | 8 m/s | 0 | | 0 | 0.8 |
| 4,000 kbit/s | 30% | 8 m/s | 76 | 9.3 s | 0 | 0.25 |
| 4,000 kbit/s | 2% | 30 m/s | 0 | | 0 | 1 |
| 1,000 kbit/s | 0% | 8 m/s | 46 | 5.2 s | 0 | 0.64 |
| 1,000 kbit/s | 10% | 8 m/s | 40 | 10.4 s | 0 | 0.51 |
| 1,000 kbit/s | 30% | 8 m/s | 28 | 16.4 s | 0.6% | 0.25 |
| 1,000 kbit/s | 2% | 30 m/s | 108 | 3.9 s | 0 | 0.41 |
| 1,000 kbit/s | 10% | 30 m/s | 110 | 4.5 s | 2.3% | 0.25 |

What is far comes late and what is near comes in time, which is what the
shrinking range is for. A link held under about 64 KB/s by `BytesPerTick` cannot
join at all, because one snapshot chunk does not fit a tick of it.

**Portals**, `just bench suite.engine.scene.bench.portalinterest`. One camera with a range of 160 m over
cells of 32 m, rooms 500 m apart. Without mouths it wants 192 cells.

| Mouths in view | In the world | Far sides | Time | Cells wanted |
|---|---|---|---|---|
| 1 | 32 | 3 | 2.1 us | 586 |
| 4 | 128 | 8 | 3.6 us | 905 |
| 16 | 512 | 8 | 3.8 us | 1,526 |
| 4 | 2,048 | 8 | 7.2 us | 905 |
| 4 | 8,192 | 8 | 22 us | 905 |

**Cold and warm**, `just bench suite.unified.bench.cellcache`. A viewer in the middle of 1,024 cells
waits for the 68 within 128 m. The store is a folder on the same disk, so there is
no network in it, and the kernel has the files in memory.

| Where the cells are | Time | Ticks | Longest tick |
|---|---|---|---|
| Cold, from the signed store, 0.5 MB | 10.4 ms | 25 | 1.4 ms |
| A new program, from the disk cache | 10.0 ms | 18 | 1.5 ms |
| The same program, after the cells were let go | 8.5 ms | 18 | 1.4 ms |
| Back within the grace time | 0.01 ms | 1 | 0.01 ms |

A live cell is the only decoded copy kept, so the last row is the warm decoded
cache. This bench found that a publish put a world's cells in one download: the
cold row was 35 ms with a tick of 27 ms, and the first cell brought all 5.3 MB.

**Travel to another process**, `just bench suite.server.bench.celltravel`. A lobby teleports a
player to a town in a host process, 60 ticks a second on one machine, with 512
parts around the spawn.

| The town's cells | Handoff | Claimed | Character and all parts | Together |
|---|---|---|---|---|
| Held | 100 ms | 66 ms | 783 ms | 950 ms |
| On the host's disk | 100 ms | 67 ms | 783 ms | 950 ms |

They are back before the first rows are sent, so the player cannot tell.

Not measured: device memory by itself, and GPU residency by cell.

### Not built: fading in the parts of a cell

When a cell arrives, its proxy is thinned out over `PlaceholderFade` seconds and its
parts are there from the first frame. Fading the parts too was tried on 2026-12-24
and left out. The step is the largest change from one frame to the next in any
square of 16 by 16 pixels, of 255, at 1280 by 720, in the wood of
`StreamedLandRender.cpp` while the ring grows by two cells:

| What fades | Step |
|---|---|
| Nothing, the proxy goes at once | 23.1 |
| The proxy, as today | 19.9 |
| The proxy and at most 512 parts, all cells together | 19.9 |
| The same, and the other parts appear when the fade ends | 120.9 |
| The proxy and every part | 8.2 |
| No proxies at all | 123.0 |

Four cells arrive in each tick, 67 in 17 ticks, with 3,160 parts. When the
ring starts to grow, the cells of the first filling still hold 452 of the 512. So 43 of
the 67 get no part that fades, and the worst square belongs to one of those. Holding their parts back is
worse, because the proxy thins out to nothing meanwhile.

With no limit up to 1,906 parts fade together in that test, whose ticks are a twentieth of
a second. A world with 60 ticks a second and as many cells in each reaches about 5,700.

No limit at all costs too much, because `LocalReveal` is written for each part in each
frame, and each write makes the renderer pack and send that row again. The extra time on
the CPU in each frame while parts fade, with the renderer, the scene and the ECS at `-O2`,
the rest at `-O0`, and a load average of up to 47, so read the ratios:

| Parts fading | Extra time |
|---|---|
| 256 | 0.11 ms |
| 1,024 | 0.67 ms |
| 4,096 | 3.5 ms |
| 16,384 | 14.5 ms |
| 65,536 | 64 ms |

Draw calls stay the same, 9 at rest and 9 while fading.

The way to do it is to write a part once when its fade starts and once when it ends:

1. `GpuInstance::LabelReserved` is a spare word. It holds the time the fade starts,
   its length and its direction. 0 is no fade.
2. The view's block gets the clock the start was taken from. No vertex shader that
   draws parts reads a clock today.
3. `InstanceAppearance` in `instance.glsl` works the share out and puts it into the top
   five bits of the word it answers. Every pass that draws a part takes the word from
   there, so `RevealHides` and the surface shaders stay as they are.
4. The impostors leave out a part whose `Reveal` is not whole (`PartImpostors.cpp`), so
   they have to ask about the fade as well.
5. Two views of one frame, such as a mirror and the eye, have to read the same clock, or
   the shares of proxy and part stop making one whole.

The steps are read off the code and not tried.

This document does not introduce a second world model beside `world::Universe`, a
second asset cache beside `delivery`, or a second replication protocol.

## Product goal

A large world is divided into bounded, named cells. A host or client keeps only
the cells required by its current work, asks the existing delivery layer for
their content, builds them away from live ECS state, and publishes completed
changes at a deterministic world barrier.

The completed system must support:

- authored and generated cell bundles;
- distance, camera, gameplay, audio, and portal interest sources;
- bounded asset, decoded-content, simulation, replication, and GPU residency;
- seamless movement within a world and explicit handoff between worlds;
- deterministic activation of simulation-bearing content;
- reliable recovery from cancellation, loss, malformed content, and failed
  travel;
- Studio authoring, inspection, validation, and profiling;
- stable save and wire identities that do not depend on process-local ids.

## Non-negotiable rules

### Existing owners remain owners

- `world::Universe` continues to own worlds, world states, world clocks, and the
  deterministic bus barrier.
- `ecs::Store` remains the only live storage for entities and components.
- `delivery::AssetClient`, `assets::Manifest`, `assets::ChunkStore`, and
  `delivery::ContentCache` continue to fetch, verify, coalesce, and retain
  content.
- `replication::Authority` and `replication::Connector` continue to own the
  network representation of ECS state.
- the renderer continues to own GPU residency and cascaded presentation caches.
- the current game and universe formats continue to describe projects and
  worlds. Streaming extends them with named references.
- `CrossWorldService` remains the script boundary for world-to-world messages
  and travel coordination.

There must not be a parallel streaming scene graph, replication cache, portal
renderer, or package format.

### Boundaries carry copies

A world boundary never carries a pointer, reference, ECS entity handle, or
process-local `WorldId`. Requests and completions carry owned bytes and stable
names. A world is identified across a save, process, or network by its
`core::Name` text.

The same rule applies to worker completion. A worker returns a checked cell
description or owned artifact. It never mutates a live store and never retains
a view into one.

### Simulation changes only at fixed barriers

Network fetches and presentation prefetch may span frames. They cannot decide a
simulation result. Content that affects collision, navigation, scripts, or
gameplay must be present before the authority schedules its activation tick.

Parallel decode and preparation may run within a bounded job batch. Publication
is sorted and applied by the world owner at the next declared mutation barrier.
Worker completion order therefore cannot change entity order, event order, or a
recorded run.

### Names survive, numbers do not

Cells, authored entities, bundles, portals, destinations, and handoff records
use stable string names in files and messages. Dense indices are allowed after
loading and only inside one process. They are never saved or replicated.

### Hostile content is ordinary input

A server loads a project supplied by its operator. A client loads content from a
server. Both are untrusted boundaries. Parsing and validation finish before any
live entity, script, physics body, render resource, or file is created.

## Current foundation

The repository already contains most of the mechanisms this plan should join:

| Existing system | What streaming should reuse |
|---|---|
| `world::Universe` | named worlds, local and remote worlds, world states, fixed clocks, copied mailboxes, deterministic bus routing |
| `world::World` | one ECS store, one scheduler, one root, fixed-tick ownership |
| `game::SaveGame` and `game::SaveUniverse` | world files, universe manifests, relative path validation, content and DataStore declarations |
| `assets::Manifest` | content-addressed assets and bundles with signed catalogue roots |
| `delivery::AssetClient` | named requests, shared bundle fetches, cancellation, polling, source fallback, and counters |
| `delivery::ContentCache` | bounded on-disk content retention |
| `replication::Authority` | component declarations, changed-row survey, per-client interest predicate, priority, chunking, audits, and bounded per-tick work |
| `scene::VisibleToClients` | service-scope and player-private visibility policy |
| `ReplicatedFirst` | content that must outrank distance-based streaming during join |
| surface cameras and portals | portal view fitting, recursive presentation, seam transforms, body crossing, and cross-world play transitions |
| `parallel::Jobs` | fork-joined preparation with a measured serial crossover |
| profiling and metrics | CPU spans, reported worker spans, bytes, operations, heap residency, and release benchmarks |

The current replication path can stream a whole world over several ticks and
already applies an interest predicate. The spatial system narrows that existing
survey and adds explicit enter and leave lifecycle. It does not serialize ECS a
second way.

## Ownership and module cuts

The exact module split must obey the layer graph at the time it is built. The
responsibility split is fixed even if a type moves to satisfy that graph:

- `world` owns cell identity, activation state, the request schedule, mutation
  barriers, and cross-world handoff coordination;
- `scene` owns authored cell declarations, entity membership, portal references,
  and script-visible service components;
- `game` reads and writes cell declarations and bundle references in current
  project formats;
- `assets` owns canonical cell artifact formats and dependency descriptions;
- `delivery` fetches referenced artifacts and retains verified bytes;
- `replication` filters the existing entity stream by an interest snapshot and
  manages client enter and leave state;
- `physics`, navigation, audio, and render consume published ECS state through
  their existing preparation and residency paths;
- `client` supplies camera, viewport, listener, and local-player interest hints;
- `server` supplies player, bot, script, and host-policy interest hints;
- Studio edits shared declarations and displays diagnostics. It does not define
  runtime semantics.

No lower module may include a product type to learn whether it is running in
Studio, a client, or a server. Products configure the shared system through
plain settings and copied requests.

## Spatial model

### Cell identity

Each cell has a stable `CellName`, a world-space bound, and a content reference.
The initial implementation uses an axis-aligned grid because it gives constant
time lookup, predictable neighboring cells, and straightforward authoring.
Regions, below, are the one other kind of cell, over the same records and not a
separate streaming mechanism.

A canonical generated name should contain the world name and signed integer
coordinates, for example `Rings/cell/-12/0/7`. An author may assign a readable
alias, but the canonical persistent name must remain unique within the world.

Cell dimensions are world settings. Changing them is a rebake that produces new
membership and new bundle signatures. Runtime code must not silently reinterpret
old coordinates with a new cell size.

### Cell declaration

The proposed authored record contains:

| Field | Meaning |
|---|---|
| `Name` | stable persistent cell name |
| `Bounds` | finite world-space AABB used for lookup and validation |
| `Bundle` | signed manifest name for static authored content |
| `Dependencies` | bounded stable names required before publication |
| `Neighbors` | optional validated acceleration data, derived when absent |
| `Policy` | always loaded, presentation only, or simulation eligible |
| `PriorityBias` | small authored adjustment within its priority class |
| `Version` | cell schema version used by migration and diagnostics |

Bounds, coordinates, dependency counts, name lengths, and bundle sizes have
hard format limits. Bounds containing NaN, infinity, inverted axes, or values
outside `scene::WorldBounds` are refused.

### Membership

An authored entity tree has one home cell. The root of the authored subtree
carries the stable membership, and its descendants follow it. This preserves
hierarchy and prevents half a model from unloading.

The home cell is chosen from the authored streaming pivot, not recomputed from
the current transform every frame. Moving a static model across a boundary in
Studio updates its declaration as an edit. A runtime dynamic entity remains a
live ECS entity and carries dynamic occupancy separately.

Large authored objects use one home cell plus bounded visibility coverage. They
are not cloned into every covered cell. Coverage says which cells may need the
object for rendering, collision, or navigation. The entity and its component
rows still exist once.

Hierarchy crossing between independently unloadable cells is rejected unless
the child is promoted into the parent's cell or both are placed in an
always-loaded group. An unload must never leave a live child naming a removed
parent.

### Regions and groups

A `StreamingRegion` is a box or a ball that a developer places, resizes and
names like any other instance, or that a script makes. It says when what is in it
is loaded:

| `Load` | Loaded |
|---|---|
| `Always` | as long as the region is there |
| `Range` | by distance, as cells are |
| `Inside` | while a player is in it or within its `EntryMargin` |
| `Manual` | while a script says so, for everybody or for one player |

Without `Group` it asks for the grid cells it touches, by a real box or ball test,
beside whatever else asks for them.

With `Group` it is a cell of its own. This is how it goes beyond a grid-only
index, and why it has to: a box cut to grid cells would take the ground around a
dungeon with it, and a town above shares its cells with the dungeon below. What
is kept from the grid is everything behind the index. A group has a
`CellCoordinate` off the grid, `world::GroupCell(number)`, so its declaration,
members, bundle, activity, spill file, bundle requests, replication unit, events
and name (`Town/group/3`) are a cell's, in the same lists and through the same
code. There is no second loader and no second owner.

**One query says who owns a position**: `world::CellSpace::OwnerOf`, from
`scene::StreamingSpaceOf`. It asks the groups first and the grid after them.
Membership, resting, storing, what a client is sent, arrivals, Studio and the
shards of a distributed world all ask it and nothing else.

- **The edge.** The streaming pivot decides, as it does between two cells.
  Whatever is inside with its pivot belongs to the group whole, even where it
  sticks out, and something whose pivot is outside never does.
- **Overlap.** The smallest box owns the position, and the lower number when two
  are the same size. So a vault inside a dungeon is a group of its own.
- **Turned boxes** are tested in their own space.
- A region counts under Workspace, in folders and in other regions. Inside
  something that itself streams it would go with it, so there it is ignored and
  Validate says so. What is in a region's own subtree is placed one by one.
- A world has 256 regions at most, each reaching at most 4,096 m from its middle
  on an axis. More are ignored in the order of their numbers, and the log,
  Validate and the script that made one say so.
- `Number` is what names a region in a cell's name. The engine gives it once and
  saves it. A copy gets a new one.

A range source never reaches into an `Inside` or `Manual` group: walking over a
dungeon or along its wall does not load it, send it or run it. A body that is not
a player's and whose middle is about to get in brings it back first, so nothing
falls through a floor that is not there.

**A player is held at the edge** of any group that is not all there for them: not
in the world yet, not loaded by the script, or not yet with their machine. The
server holds the body, so it is true whatever the client does. It knows what the
client has from what the client has acknowledged, for every part of the group
that stands still and collides, and writes the groups that are complete on the
player (`RegionPasses`). The client's own prediction stops at the same edge by
the same row. Somebody put into the middle of such a group stands still there
until it is complete. A wormhole whose far mouth is in the box counts as being at
the door: it loads while somebody can go or see through, and the rider waits in
the throat.

When the last player has left, the group rests, and after `GraceSeconds` it goes
to the spill like any cell, under the same handles on return.

`PlayerEnteredRegion(player, region)`, `PlayerLeftRegion(player, region)`,
`RegionReady(region)` and `RegionLeaving(region)` tell a script. `RegionLeaving`
comes when nobody wants the group any more, a whole grace time before it goes.

### Authored bundles

A cell bundle is an immutable asset artifact. It contains a validated entity
description, stable local entity names, hierarchy, serializable component rows,
and content dependencies. It does not contain process-local entity ids or
component ids.

The bundle signature covers:

- canonical cell name and schema version;
- canonical entity and hierarchy order;
- component names, versions, and serialized values;
- referenced asset roots;
- declared neighbor, portal, and coverage metadata;
- the engine compatibility version used by the bake.

Editor-only selection, viewport, fold state, and preview data do not affect the
signature.

A publish downloads cells in blocks of two by two by two (`CellBundleBlock`), and
a group region alone. One cell each would be a round trip each, and a block is at
most seven cells nobody asked for, which are the next ones somebody walks into.

Repeated component and string data should use the existing package compression
and dictionary path. A new bespoke compression stream would duplicate delivery
and widen the hostile parser surface.

### Always-loaded content

World services, `ReplicatedFirst`, global scripts, shared configuration, active
players, and explicit host roots remain outside ordinary cell eviction. An
always-loaded group is small, named, budgeted, and visible in diagnostics. It
must not become a convenient place to hide an unpartitioned world.

## Runtime state model

The world store owns the authoritative runtime facts. Proposed resources and
components are:

- `StreamingWorld`: immutable cell index, configured limits, and activation
  epoch;
- `StreamingCell`: one ECS-backed row per declared cell containing stable name,
  state, revision, demand count, and measured residency;
- `CellMember`: home cell and stable authored entity name;
- `CellCoverage`: bounded cells or bounds that also need the entity;
- `DynamicOccupancy`: current cell set for a moving runtime entity;
- `StreamingInterestSource`: stable source name, kind, position or volume,
  radii, priority class, and expiry tick;
- `StreamingFailure`: bounded diagnostic code, retry count, and next eligible
  attempt;
- `CellLease`: a scoped request represented in ECS or a world resource rather
  than an owning pointer.

Only one row owns each fact. The scheduler may build temporary sorted arrays and
indexes for one barrier, but it must not retain a second mutable copy of cell
state. Derived indexes are invalidated by the specific cell row revision that
feeds them.

### Cell states

The state machine is explicit:

1. `Absent`: no request and no decoded payload.
2. `Requested`: delivery has a named request or a local bundle read pending.
3. `Preparing`: verified bytes are being parsed and artifacts are being built.
4. `Staged`: a complete checked description waits for a publication barrier.
5. `Active`: ECS state is published for the cell's declared role.
6. `Cooling`: demand has ended, but the grace window prevents churn.
7. `Evicting`: consumers are releasing resources at a barrier.
8. `Failed`: the latest request failed and carries bounded retry policy.

Presentation, replication, and authoritative simulation residency are separate
flags under this state machine. A cell may be simulated on the host, represented
on a client, and rendered only after its GPU dependencies settle. These are not
three cell objects.

Every transition carries a monotonically increasing revision. A completion for
an older revision is discarded. This makes cancellation and rapid movement safe
without asking a worker to stop at exactly the right instruction.

## Interest sets

### Interest sources

Interest is the union of bounded, named sources:

- authoritative player characters and their expected movement corridor;
- server bots and gameplay systems that require active simulation;
- client camera frusta and a near safety radius;
- audio listeners and audible source ranges;
- script leases with explicit expiry and permission;
- portal destination views and their limited recursive closure;
- pending travel destinations;
- always-loaded policy;
- Studio preview cameras and selected cells while editing.

Each source states what it needs: simulation, replication, collision,
navigation, audio, or presentation. A camera must not accidentally wake server
AI, and an off-screen gameplay source must not lose collision because it is not
visible.

Sources use stable names and deterministic ordering. A product updates source
rows before the world streaming barrier. The streaming system snapshots them
once per fixed tick and never calls back into product code while walking cells.

### Distances and hysteresis

Every source has an enter range and a larger leave range. The gap prevents a
cell boundary from loading and unloading every tick. Lookahead uses bounded
velocity and a configured horizon. Client-provided velocity is never trusted by
the server.

Distance is measured to cell bounds, not cell centers. Large cells therefore do
not disappear while the viewer still stands inside them.

The initial spatial query uses integer grid spans and visits only intersecting
cells. It must not scan every declared cell per player per tick. Regions are at
most 256, so they are asked one by one.

### Priority order

Priority classes are fixed and ordered before numeric distance:

1. always-loaded and join-critical content;
2. current authoritative collision and gameplay cells;
3. an accepted travel destination;
4. imminent movement and near safety cells;
5. visible portal destinations;
6. current camera-visible presentation;
7. audible cells;
8. speculative lookahead and Studio preview.

Within a class, order by deadline tick, distance to bounds, authored bias, then
stable cell name. Completion order never breaks a tie.

`ReplicatedFirst` keeps its existing meaning and outranks this spatial order.
Player-private service visibility remains an independent security predicate.

### Portal closure

A visible portal adds the cells intersecting its destination view. Recursion is
bounded by depth, projected screen area, total destination cells, and byte
budget. A visited pair of portal name and destination cell breaks cycles.

Portal interest is directional. Seeing through A into B does not automatically
load every cell that can see back through B. The next recursion step must pass
the same visibility and budget tests.

A body close enough to cross a portal requests destination collision and the
arrival safety region at gameplay priority. Rendering readiness alone is never
used as proof that traversal is safe.

## Request and publication pipeline

### Request discovery

At the streaming barrier, the world:

1. snapshots valid interest sources;
2. resolves cells and portal closure into a sorted demand table;
3. compares demand with current cell rows;
4. issues, upgrades, downgrades, or cancels named delivery requests;
5. records counters and the reason for each decision.

Repeated demand for one bundle becomes one `AssetClient` request with multiple
cell subscribers. Cancelling one cell does not cancel a shared request that
another cell still needs.

### Fetch and verify

The existing delivery client resolves names through the signed manifest,
coalesces requests by carrier bundle, walks configured sources, verifies
content roots, and places verified bytes in the existing bounded content cache.

Streaming adds priority hints and subscribers to that path. It does not bypass
manifest trust for local files or create a streaming-only HTTP client.

Unknown content names, untrusted catalogues, root mismatches, and exhausted
sources produce typed failure codes. Logs name the public content name and
source label, never a secret grant or private local path.

### Parse and prepare

Verified bytes are parsed into a bounded plain description. Validation includes
all counts, offsets, parent indices, component names, serialized lengths,
finite transforms, dependency depth, and aggregate memory estimates.

Only after validation may preparation build:

- ECS creation commands with stable local ordering;
- collision and navigation artifacts through their existing consumers;
- render upload descriptions through the current residency path;
- script load descriptions for the existing script host;
- replication metadata for the current authority.

Preparation may use `parallel::Jobs` only above a measured release crossover.
The owner joins any simulation-relevant batch before scheduling activation.
Presentation-only decode may finish later, but its result is published as visual
state and cannot affect the fixed-tick result.

### Staging

A staged cell is complete or absent. Partial hierarchy, partial collision, and
half-decoded component columns never enter the live store.

Staging records the request revision, bundle root, schema version, measured byte
costs, and dependencies. If any dependency changes before publication, the
staged result is stale and is discarded or prepared again.

### Deterministic publication

The owner publishes at one documented point before systems consume the new
tick. It sorts staged cells by stable name and applies each cell as one ECS
deferral scope. Creation order inside a cell follows canonical authored entity
name and hierarchy order.

Activation events are queued in the same order and delivered after all selected
cells are coherent. A script cannot observe a cell whose parent rows exist but
whose collision or required dependencies do not.

If publication of one staged description fails, the deferral is discarded and
that cell enters `Failed`. Other independent cells may publish. A required
dependency failure prevents its dependants from publishing.

### Deactivation

When demand ends, a cell enters `Cooling`. It may be reactivated without work
while its lease and decoded artifacts remain valid. Once the grace period and
budgets allow eviction, the owner:

1. emits a deterministic deactivation notice;
2. prevents new script work owned by the cell;
3. detaches or migrates allowed dynamic entities;
4. removes the authored subtree in hierarchy-safe order;
5. releases physics, navigation, audio, and render residency through current
   owners;
6. gives the cell's rows to the spill before discarding them;
7. marks the cell absent only after every required release succeeds.

An entity referenced by an active lease, handoff, persistent transaction, or
cross-cell hierarchy cannot be evicted. The diagnostic names the pinning owner.

## Dynamic entities and simulation

### First release behavior

The first release streams client presentation and replication visibility. The
server keeps authoritative simulation entities live. Static cell artifacts may
still be prepared on demand for clients, but server gameplay does not depend on
an I/O completion time.

This provides the largest memory and bandwidth win with the smallest
determinism risk.

### Simulation streaming

Server simulation streaming is an explicit later phase. A cell policy chooses
one of:

- `AlwaysSimulate` for global or time-sensitive gameplay;
- `SuspendWhenEmpty` for state that may pause exactly while no source needs it;
- `UnloadWhenEmpty` for state taken out at a known tick and put back later in the
  same run;
- `OfflineAdvance` only for a system that provides a deterministic closed-form
  catch-up operation.

There is no implicit wall-clock catch-up. A sleeping farm, cooldown, or NPC does
not advance because real time passed unless its owning gameplay system defines
and tests that rule.

Content needed by simulation is preloaded before the authority announces an
activation tick. If it cannot be ready, activation is postponed as an explicit
host decision and replicated as state. Two replays given the same activation
record therefore apply the same cell on the same tick.

### Dynamic occupancy

Moving entities update occupancy from their world-space bounds at a fixed-tick
barrier. The broadphase or another existing spatial producer should provide
candidate bounds where practical. Streaming must not maintain a second transform
walk merely to rediscover what physics already knows.

An entity straddling cells remains one entity. Occupancy contains a bounded set
of overlapping cells. Fast motion expands the query by swept bounds so an
entity cannot skip the destination safety cell.

Persistent runtime entities have stable gameplay identities independent from
authored bundle-local names. They leave the world with the cell they are in and
come back with it. What has to outlive the run the game writes to a DataStore.

## Replication integration

### One interest predicate

The host combines these existing facts in one predicate:

1. the entity belongs to a client-visible service;
2. player-private ownership permits this client;
3. `ReplicatedFirst` or always-loaded policy requires it, or its cell is in the
   client's replication interest set;
4. any component-specific suppression still permits it.

Spatial interest narrows the current `replication::Authority` survey. It does
not replace service scope, privacy, component declarations, change detection,
audits, or ownership validation.

The interest set is frozen once per publish tick. Parallel per-client lanes read
that immutable snapshot and never mutate cell state.

### Enter, delta, and leave

A client-cell pair has explicit lifecycle:

- enter sends reliable structure and the current replicated rows for that cell;
- steady state uses the existing changed-row delta path;
- leave sends a reliable interest eviction for entities owned by that cell;
- authoritative destruction remains a different message and cannot be confused
  with temporary interest loss.

The current authoritative snapshot behavior treats unmentioned entities as
stale. Interest-scoped replication must therefore track which remote cell owns
each replica and evict only that ownership set. It must not feed a partial world
snapshot into whole-world authoritative apply.

Cross-cell references are sent only when both ends are visible, or are encoded
as a stable unresolved reference that becomes live when the target enters.
Process-local entity ids never stand in for that reference.

### Priority and bandwidth

Join-critical rows remain first. Structure enters before component deltas that
refer to it. Current gameplay and near collision outrank scenery, portal detail,
audio-only cells, and lookahead.

Every connection retains the existing bytes-per-tick and message limits.
Streaming adds per-class accounting, not another unlimited queue. A low-priority
cell that cannot fit remains pending. It is not truncated into an incoherent
replica.

When bandwidth collapses, the server shrinks speculative ranges before current
gameplay range. Range changes use hysteresis and a bounded adjustment rate so
one bad tick does not make the world breathe in and out.

### Client readiness

Replication readiness and visual readiness are distinct:

- replicated ECS state may exist while an asset is still downloading;
- a placeholder may render, but collision and authority remain server facts;
- a cell becomes visually ready only when required render dependencies publish;
- the client reports readiness for travel presentation and diagnostics, not as
  permission to change server simulation.

## Asset and entity lifecycle

### Dependency graph

Each cell bundle names immutable asset roots for meshes, textures, materials,
audio, animation, scripts, terrain chunks, and nested prefab packages. The
dependency graph is bounded, acyclic after validation, and deduplicated by
content root.

Dependencies are classified:

- required for simulation;
- required for first visible frame;
- optional quality data;
- speculative next-LOD data.

The classification controls readiness and priority. Missing optional quality
data selects an explicit fallback. Missing simulation data refuses activation.

### Shared residency

One content root used by ten cells is fetched, decoded, and resident once where
the existing owner supports sharing. Cells hold leases against that residency.
Eviction releases a resource only after its final lease ends.

The delivery disk cache remains the byte cache. Renderer, audio, physics, and
navigation caches remain owned by their outputs. Streaming records leases and
pressure but does not mirror their payloads.

### Hot updates

Studio and live development may publish a new bundle root for a stable cell
name. The old active cell remains coherent while the new revision prepares.
Swap occurs at one barrier. If validation or publication fails, the old revision
stays active and the error remains visible.

Runtime production content is immutable for a session unless the host signs and
announces a catalogue revision. A client never mixes dependencies from two
catalogue roots in one staged cell.

## Portals and cross-cell visibility

### Same-world portals

The current seam transform remains the geometric truth. Streaming adds only the
residency decisions around it:

- destination presentation cells are requested from the mapped camera frustum;
- destination collision cells are requested from mapped traversal safety
  bounds;
- portal lights and effects request the same destination dependency set as the
  current portal render pass;
- visible recursion is bounded and shares the renderer's portal capacity;
- cell eviction cannot remove a destination while a crossing transaction or
  visible portal lease still names it.

Streaming does not introduce a second portal camera or material path.

### Cross-world windows

A portal into another world is a window until a travel handoff commits. The
source world receives a copied presentation snapshot or remote-world replica
through existing world and replication boundaries. It never reads the target
store directly.

The portal view request names:

- target world name;
- target portal or anchor name;
- source view description;
- recursion depth and request revision;
- bounded quality and byte budget.

The response contains owned presentation data or a named remote replica update.
It carries no `WorldId`, entity pointer, renderer pointer, or store reference.

Lighting, physics queries, and gameplay do not cross a world window implicitly.
They need explicit copied protocols. A pretty destination image is not proof
that its simulation is locally accessible.

## Seamless travel and cross-world handoff

### Travel ownership

`CrossWorldService` coordinates travel by stable world and destination names.
The Players service owns player-specific possession, roster, camera, and client
binding. The character system remains unaware of players. Generic entities may
use the same world handoff protocol when their owning gameplay system permits
it.

### Prepare and commit

Travel is an idempotent prepare and commit exchange:

1. the source allocates a stable transfer name and copies a whitelisted entity
   description, source tick, destination name, and session claim;
2. the target validates version, permissions, capacity, destination, and
   content readiness, then reserves a target identity;
3. the target returns an acceptance carrying the transfer name and reservation
   revision;
4. the source freezes transferable input at a barrier and sends commit bytes;
5. the target creates the entity at its next barrier and acknowledges the
   committed target identity;
6. only after acknowledgement does the source remove or release the old
   authority;
7. the Players service swaps possession and camera binding to the accepted
   target character.

Duplicate prepare, commit, or acknowledgement messages return the recorded
outcome. They never create a second entity. A transfer tombstone remains for a
bounded retry window.

### Transfer description

The whitelist contains only components whose owners declare them transferable.
Pointers, process-local ids, open script continuations, physics contacts, GPU
state, and transient caches never cross. References inside transferable rows are
stable names and are resolved against the target world.

Gameplay systems decide whether inventory, status effects, companions, and
persistent identities move. Streaming provides the checked envelope and
transaction, not one universal character snapshot with accidental authority
over every game.

### Failure behavior

Until commit acknowledgement, the source remains authoritative. On timeout or
target refusal it unfreezes the entity and reports a typed reason. After target
commit, a lost acknowledgement is resolved by querying the transfer name rather
than recreating or restoring both copies.

A client may prewarm the destination view and assets, but cannot claim travel,
choose a target spawn, or provide transferable state. The server validates the
active possession and portal crossing.

Session reconnect finds the committed transfer record from the host or
persistent session owner. It does not guess from the last world the client drew.

## Scripts

### Service surface

Expose one `WorldStreamingService` backed by world-owned state. Proposed script
operations are:

- query a cell name and current public state;
- map a finite position or region to stable cell names;
- request a bounded lease with purpose, priority class, and expiry;
- release a lease;
- observe activation, deactivation, failure, and budget-pressure events;
- inspect public per-cell diagnostics where permissions allow;
- ask `CrossWorldService` for travel using a stable destination name.

| Method | Answer |
|---|---|
| `GetCellName(position)` | The cell's name, or nil outside the grid |
| `GetCellsInRegion(centre, size)` | Names of the declared cells a box touches, sorted |
| `GetCellInfo(name)` | State, policy, revision, demand, last failure, size, or nil |
| `RequestRegion(centre, size, seconds, options)` | A lease number, or nil when the owner holds too many |
| `ReleaseRegion(lease)` | Whether the lease was there |
| `GetStreamingStatistics()` | Counts for the whole world |
| `KeepLoaded(centre, radius or size)` | A new `StreamingRegion` that keeps its cells loaded and running. Server only |
| `GetRegions()` | Every region that counts, by number |
| `GetRegionAt(position)` | The group region that owns a position, or nil |
| `IsRegionReady(region, player)` | Whether a group is all here: in the world, and on the machine of that player or of the client that asks |
| `LoadRegion(region, player)` and `UnloadRegion(region, player)` | Loads a `Manual` region, for everybody without a player. Server only |

The events are `CellActivated`, `CellDeactivated`, `CellFailed`,
`CellSuspended`, `CellResumed`, `BudgetPressureChanged`, `OriginMoved`, and for
regions `PlayerEnteredRegion`, `PlayerLeftRegion`, `RegionReady` and
`RegionLeaving`. A region moves by its `CFrame` and `Size` and goes with
`Destroy`, as any instance does.

The simple case is `RequestRegion` with a region and a time. The `Player` and
`Priority` options are server-only and raise an error on a client.

### Event timing

Script callbacks run on the world thread after a completed publication barrier.
Events are sorted by cell name, transition kind, and revision. They never run on
delivery or worker threads.

An activation callback sees the complete published cell. A deactivation
callback cannot retain an entity pointer or yield while assuming the cell stays
live. Scripts retain stable names and request a new lease when needed.

### Script lifecycle

Cell-owned scripts start only after all required rows exist. They receive one
activation for a revision and one deactivation before removal. Failed starts
roll the cell back or mark that script failed according to explicit bundle
policy. They do not leave half the cell running.

Global scripts live in the always-loaded group and may observe cells. They may
not keep stale ECS handles across deactivation.

## Studio authoring

Studio should provide:

- a world streaming panel showing the cell grid, stable names, bounds, policy,
  bundle root, revision, state, demand reasons, and memory costs;
- viewport overlays for home cells, coverage, interest radii, portal closure,
  current residency, and eviction pins;
- assign, split, merge, rebake, validate, and move-to-always-loaded commands;
- a cell browser that focuses existing Explorer entities rather than maintaining
  a second hierarchy;
- portal destination validation and recursion-cost preview;
- a budget simulator driven by recorded camera or character paths;
- live counters for requested, preparing, active, cooling, failed, and pinned
  cells;
- hot-swap diagnostics that preserve the last good cell when a rebake fails;
- import and export progress through the existing progress framework.

Editing a cell pins its current revision. Unsaved edits are never evicted. A
save first flushes script buffers and pending edits, then bakes cell artifacts,
then atomically updates manifest references. Failure leaves the prior project
document and content roots intact.

Undo and team editing operate on authored declarations and instance edits. They
do not record cache residency or worker completion order.

## Budgets, cancellation, and backpressure

### Declared budgets

Budgets are separate because pressure in one resource must not masquerade as
another:

- requested bundles and network bytes in flight;
- verified disk-cache bytes;
- compressed and decoded CPU bytes;
- staged cell bytes awaiting publication;
- live ECS entities and component bytes;
- physics and navigation artifact bytes;
- audio stream count and decoded bytes;
- GPU buffer and texture bytes;
- cells activated, deactivated, or structurally replicated per tick;
- portal recursion cells and pixels;
- cross-world transfers in flight.

Defaults come from platform and product settings. Every limit has a hard safety
ceiling. A game may lower limits freely and may raise them only within the
engine ceiling.

### Backpressure

Each stage stops accepting lower-priority work before its queue becomes
unbounded. Pressure propagates upstream as capacity, not as a blocking wait:

- renderer pressure stops optional visual preparation;
- staged-byte pressure stops new decode jobs;
- decode pressure stops speculative delivery requests;
- network pressure shrinks lookahead and delays low-priority enters;
- ECS activation limits spread structural publication across ticks without
  splitting one cell transaction.

Current gameplay safety work may displace speculative work. It may not exceed
hard memory bounds. If a required safety cell cannot fit, the authority applies
an explicit game policy such as blocking traversal, slowing movement, or
refusing travel. It does not continue into absent collision.

### Cancellation

Each request has a cell revision and cancellation source. Fetch, decode, and
artifact builders check cancellation at bounded work intervals. Cancellation is
cooperative and need not interrupt a system call.

Correctness comes from revision checks at publication. Even a worker that
finishes after cancellation cannot publish stale data.

Cancellation releases queue slots, temporary bytes, and leases exactly once.
Shared content stays live while any subscriber remains.

## Cache and eviction policy

### One policy, several owners

Streaming computes demand and eviction priority. Each output owner releases its
own resource. It does not hand payload ownership to a central mega-cache.

Candidate order is:

1. failed or superseded staged work;
2. speculative cells with no current demand;
3. cooled presentation-only cells;
4. distant audio and optional quality data;
5. decoded artifacts whose source bytes remain cached;
6. resting simulation cells the spill has taken;
7. never an active safety, travel, edit, or transaction pin.

Within a class use last demanded tick, rebuild cost, bytes freed, then stable
cell name. The decision is reproducible from the same recorded state.

### Grace and churn

Separate grace windows apply to cell ECS state, decoded artifacts, GPU
resources, and disk content. A camera turn should not immediately destroy work
needed on the next turn.

Diagnostics report loads, reactivations, evictions, bytes rebuilt, and demand
oscillation by reason. A high reload rate is a policy failure even when memory
stays within budget.

### Cascaded presentation caches

Cell activation invalidates only the presentation layers whose source set
changed. A transform change inside one active cell must not rescan bundle
references for the entire world. A portal destination update invalidates its
portal history and composition, not unrelated game or Studio interface layers.

A cache hit performs no upload, command-buffer rebuild, or allocation for that
layer. Baselines commit only after successful writes.

## Persistence and save format

### Authored state

The universe manifest continues to list worlds and content sources. A world file
carries the following as instances and their properties, and a format 4 file adds
one `<Partition>` element with the references that cross into a bundle:

- cell dimensions and coordinate convention;
- stable cell declarations and policies;
- bundle names and content roots;
- always-loaded group references;
- portal and destination references;
- schema compatibility requirements.

Large cell payloads remain content artifacts. They are not embedded repeatedly
inside the universe XML. Relative paths continue through the existing checked
resolution rules.

### Runtime state

Runtime state belongs to one run of a world. A start, a restart and a travel to a
fresh server begin from the authored world file, and nothing the engine wrote
while the last run was up is read.

Within a run, a cell that leaves the world is written whole to the run's spill
and read back when it is needed, under the same handles. The spill has no format
of its own to migrate: its bytes are `Shelve`'s, and only the process that wrote
them reads them. It is gone when the world closes, and the next start deletes one
a crash left.

A game that keeps something between runs, such as a player's house or an opened
chest, writes it to a DataStore under a name of its own and applies it when the
world starts.

### Versioning and migration

Every cell artifact begins with magic, format version, declared byte length,
and content root. Component rows keep stable component names and their own
serializer versions.

Loaders either migrate a known older version into the checked current
description or refuse it with a precise error. They never infer a version from
payload shape.

A migration tool rewrites project references only after every selected cell has
converted and verified. It retains the old bundles until the project save
commits. Streaming format migration is therefore recoverable.

## Failure recovery

Failures are classified as permanent for the current catalogue revision or
transient for one source attempt.

Permanent failures include malformed cell bytes, unknown required component,
invalid hierarchy, root mismatch, unsupported version, impossible bounds,
dependency cycle, and missing required simulation data.

Transient failures include source timeout, connection loss, temporary origin
failure, cancelled work, and budget pressure. Retry uses bounded exponential
backoff with deterministic jitter derived from the stable cell name. Gameplay
safety work may retry sooner within a fixed cap.

Source fallback remains delivery's job. Streaming observes the final request
state and does not retry each origin itself.

On failure:

- an active old revision remains active during a hot update;
- an absent presentation cell uses an explicit placeholder or nothing;
- an absent collision cell blocks traversal according to host policy;
- a travel destination refuses prepare before source authority is released;
- a full or failing spill disk keeps the cell in the world, or puts it back, and
  says so in the log;
- a device-loss rebuild requests current active visual cells from existing
  decoded or content residency, not from a shadow scene copy.

## Security limits

All external counts and lengths are bounded before allocation or multiplication.
The format declares and validates limits for:

- cells per world and dependencies per cell;
- entities, hierarchy depth, components, and bytes per cell;
- strings, stable names, and referenced roots;
- portals, recursion depth, and cross-cell coverage;
- compressed and decompressed sizes and expansion ratio;
- meshes, textures, scripts, audio, and nested packages;
- outstanding requests, leases, retries, and transfers per peer;
- cells and bytes a client may request outside server-selected interest.

Parsing uses checked arithmetic and scratch descriptions. Paths cannot escape
the opened project or content store. Content roots and catalogue signatures are
verified before parsing executable or GPU-facing payloads.

Client hints are clamped to server-owned positions, permissions, and budgets. A
client cannot request another player's private cell state, force an authority to
load arbitrary server content, select a transfer payload, or acknowledge its
own travel.

Portal graphs and dependencies are treated as hostile graphs. Cycle detection,
node limits, and total visited limits apply even when each individual record is
valid.

Every new binary parser receives fuzz coverage. Corpus cases include truncated
headers, huge counts, offset overlap, invalid UTF-8 where required, NaNs,
dependency cycles, hierarchy cycles, duplicate names, unknown components,
decompression bombs, and valid maximum-size inputs.

## Observability

### Per-frame and per-tick counters

Report:

- demand sources and cells by reason;
- state transitions and failures;
- request, cancellation, retry, and cache-hit counts;
- transferred, verified, decompressed, decoded, staged, published, replicated,
  uploaded, and evicted bytes;
- active, cooling, pinned, and failed residency by owner;
- replication enter, delta, leave, and deferred counts;
- portal closure depth, visited cells, and clipped requests;
- travel prepares, commits, retries, refusals, and recovery queries;
- queue depths, oldest age, and time spent under each pressure limit.

Use metrics counters for drained per-frame totals and gauges for current
residency. Do not read metrics to steer behavior.

### Profiles

Profile request discovery, spatial query, delivery pump, validation, decode,
artifact preparation, publication, deactivation, replication interest, enter
assembly, eviction, and travel transitions.

Workers measure their own scopes and the owner reports completed durations after
join. Network wait is idle time. GPU upload and device work use their existing
categories and counters rather than being folded into CPU streaming time.

All performance claims name release preset, platform, world shape, cell size,
entity count, client count, movement path, portal count, cache state, bandwidth,
and configured budgets.

## Migration from whole-world residency

Migration keeps the project runnable after each phase.

### Phase 0: baseline and invariants

- record current whole-world load, save, join, replication, render residency,
  and portal costs in release;
- add counters that distinguish structural join, steady deltas, content
  delivery, and GPU residency;
- add architecture checks that prevent product dependencies in shared streaming
  code;
- state hard format and runtime ceilings before accepting new fields.

Gate: existing projects produce byte-equivalent simulation and current
replication tests remain green.

### Phase 1: declarations and bake

- add stable cell declarations and world settings;
- add Studio grid assignment and validation;
- bake immutable cell bundles through the current asset publisher;
- keep every cell always loaded at runtime;
- round-trip declarations through game, universe, export, import, and team-edit
  paths.

Gate: partitioning and rebaking a project changes no runtime behavior.

### Phase 2: delivery and preparation

- request cell bundles through `AssetClient`;
- validate into scratch descriptions;
- add shared dependency leases and bounded decoded artifacts;
- add cancellation, revision checks, counters, and failure diagnostics;
- publish all cells before play begins.

Gate: the staged path loads the same ECS result as the existing direct world
load, including hierarchy and stable references.

### Phase 3: client presentation streaming

- add camera, audio, portal, and lookahead interest;
- add visual activation, grace, and owner-driven eviction;
- retain full server simulation and full authoritative ECS state;
- add placeholders and device-loss rebuild behavior.

Gate: visual memory follows configured bounds, gameplay results remain
byte-identical, and a recorded camera path has no missing near-safety content.

### Phase 4: interest-scoped replication

- freeze per-client spatial interest per publish tick;
- combine it with current service, privacy, suppression, and `ReplicatedFirst`
  rules;
- add reliable enter and leave lifecycle without partial authoritative apply;
- add unresolved stable cross-cell references;
- adapt range under measured connection pressure.

Gate: clients never receive private or out-of-interest rows, re-entry restores
the exact current state, and steady bandwidth scales with local interest rather
than total world size.

### Phase 5: portals

- drive destination cell demand from portal views and traversal safety;
- share current portal render and seam transforms;
- add bounded recursive closure and cycle diagnostics;
- add cross-world presentation windows using copied remote state.

Gate: portals neither bypass budgets nor permit traversal into absent collision.
Current non-Euclidean portal tests remain valid.

### Phase 6: simulation streaming

- add explicit cell simulation policies;
- preload simulation dependencies before recorded activation ticks;
- take eligible cells out to the spill, and lose none when the disk fails;
- add deterministic restore and optional game-owned offline advance;
- integrate physics, navigation, scripts, and bots at one activation barrier.

Gate: replay reproduces activation ticks and gameplay state. A disk that refuses
a cell never destroys live authority.

### Phase 7: seamless travel

- add prepare, commit, acknowledgement, tombstones, and recovery query;
- integrate destination prewarm, Players possession swap, input, and camera;
- support generic transferable entities through explicit gameplay whitelists;
- test process-to-process handoff under loss and duplicate messages.

Gate: no test can produce two authorities or lose the only authority for one
transfer name.

### Phase 8: remove the replaced path

- make an unpartitioned world one always-loaded cell through the same runtime;
- delete direct load or replication branches that the cell path replaces;
- keep compatibility readers only where version policy requires them;
- publish final budgets, profiles, and migration guidance.

Gate: there is one load path, one replication path, and one portal path.

## Test plan

### Data and format tests

- canonical cell naming handles negative coordinates and rejects collisions;
- position-to-cell mapping is exact on positive and negative boundaries;
- AABB spans include every intersected cell and no unrelated cell;
- authored bundles round-trip with stable canonical bytes;
- hierarchy and component name resolution survive reordered registration;
- old known versions migrate and unknown versions fail whole;
- malformed input never mutates a live store;
- aggregate limits reject individually valid records whose total is unsafe.

### State machine tests

- every allowed transition succeeds and every illegal transition is refused;
- stale completion revisions cannot publish;
- cancellation releases resources once;
- shared bundle demand survives one subscriber leaving;
- cooling prevents boundary churn and still yields under hard pressure;
- hot update failure preserves the prior active revision;
- dependency failure prevents dependant publication.

### Determinism tests

- randomized worker completion order produces identical activation and event
  order;
- cell input order and hash-map insertion order do not affect output;
- recorded activation ticks replay byte-identically;
- the same interest snapshot yields the same priority list;
- simulation never branches on client asset or visual readiness;
- parallel and serial preparation publish identical canonical descriptions.

### Replication tests

- `ReplicatedFirst` arrives before spatial content;
- service scope and player-private visibility still hold inside active cells;
- enter sends structure before rows;
- leave removes only replicas owned by that interest set;
- temporary leave is not authoritative destruction;
- re-entry receives mutations made while absent;
- cross-cell references resolve when targets enter and clear safely when they
  leave;
- loss, reordering, duplication, and bandwidth pressure converge;
- one hundred clients with distinct interest sets stay within per-tick bounds.

### Portal and travel tests

- visible portal closure loads only bounded destination cells;
- portal cycles terminate by visited identity and budget;
- traversal cannot commit before destination collision is active;
- cross-world windows carry copies and no process-local ids;
- duplicate prepare and commit are idempotent;
- lost acknowledgement recovers the committed target;
- refusal and timeout leave source authority live;
- reconnect finds exactly one committed authority;
- player possession and camera swap only after target acknowledgement;
- bots and generic entities can use the handoff without a Player dependency.

### Persistence tests

- a restarted world is the authored one;
- a spill left by a crash is deleted at the next start, and nothing else is;
- a cell comes back from the disk under its handles with its velocities;
- a full spill or a failed write leaves every cell in the world or in memory;
- save, export, import, package, and universe discovery preserve cell references;
- migration failure leaves old bundle roots and project files intact.

### Security and fuzz tests

- fuzz every new cell, dependency, lifecycle, and handoff decoder;
- reject huge counts before allocation;
- reject overflowed offsets and decompressed sizes;
- reject invalid floats, bounds, hierarchy, names, and dependency graphs;
- reject paths escaping the project or content root;
- reject unsigned or root-mismatched content;
- rate-limit malicious client hints and travel retries;
- verify error logs expose no grant, token, or private path.

### Studio tests

- cell assignment, split, merge, undo, redo, and save are lossless;
- unsaved edited cells stay pinned;
- failed rebake preserves the last good revision;
- overlays reflect runtime rows rather than separate editor state;
- team edits address worlds and entities by stable names;
- budget simulation reproduces a recorded path deterministically.

### Release benchmarks

Measure at minimum:

- one small world where streaming should add almost no steady cost;
- a sparse world with one million authored entities and a small active radius;
- fast linear travel through new cells;
- repeated boundary turns that stress hysteresis;
- many clients sharing one region;
- many clients spread across distinct regions;
- deep but bounded portal visibility;
- cold cache, warm disk cache, warm decoded cache, and warm GPU residency;
- constrained bandwidth with loss;
- eviction under CPU, GPU, and entity pressure;
- cross-world travel between processes.

Record frame and tick time, busy and idle time, network bytes, disk reads, decode
bytes, allocations, live and peak memory, uploads, command buffers, replication
work, cache hits, reload churn, and missed readiness deadlines.

## Release gates

World streaming is ready only when:

- small projects use the same cell path without a behavior fork;
- no world, worker, network, or save boundary carries a pointer or process-local
  number as identity;
- simulation activation is fixed-tick and replayable;
- malformed or partial content never mutates a live store;
- all queues, graphs, counts, retries, caches, and residency have hard bounds;
- client hints cannot widen authority, privacy, or server content access;
- portal and travel failure never create duplicate or missing authority;
- existing delivery, replication, portal, save, and cache owners remain the only
  owners of their data;
- release profiles show memory and bandwidth scale with active interest;
- steady still scenes stop requesting, decoding, uploading, and rebuilding;
- migration leaves one production load and replication path.

## Explicit non-goals

The first implementation does not include:

- an infinite procedural universe with no authored or bounded cell catalogue;
- peer-to-peer authority migration;
- transparent shared-memory access between worlds or processes;
- client-authoritative cell activation, collision or travel;
- keeping a world's changes over a restart;
- automatic simulation of unloaded time for arbitrary scripts;
- a second renderer for portals or streamed cells;
- a second asset cache, replication protocol, ECS, or package format;
- virtualized geometry or terrain algorithms, which have their own plans;
- arbitrary hierarchy links across independently unloadable cells;
- transferring live script stacks, physics contacts, GPU state, or native
  pointers between worlds;
- hiding required-content failure behind silent fallback geometry;
- unbounded portal recursion, dependency graphs, retries, prefetch, or cache.

## Decisions to keep visible

- Grid cells are the first spatial index. A group region is the only other kind of
  cell, and one query says which of them owns a position.
- Client presentation streaming ships before server simulation streaming.
- The engine keeps nothing of a running world past that run. Only a game's own
  DataStore writes outlive it.
- Interest loss and authoritative destruction are distinct replication events.
- Cross-world portals are presentation windows until an explicit handoff
  commits.
- A source remains authoritative until the target acknowledges commit.
- Async I/O may change presentation readiness. It may not decide a simulation
  result.
- Budget pressure degrades optional range and quality before gameplay safety.
- One stable name identifies each persistent cell, entity, portal, and transfer
  across every boundary.
