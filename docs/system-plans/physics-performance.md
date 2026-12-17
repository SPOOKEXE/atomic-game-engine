# Physics performance: StressPhysics

`StressPhysics.luau`: 100,000 one-stud blocks in a tray that keeps tilting, so
nothing sleeps and the contact set churns every tick. This file records where
a tick goes, what was changed, what was tried and rejected, and what is left.

## How it was measured

Release preset, 24-thread machine, other builds running at the same time
(load average about 12), so single figures move by about 10%.

- Server: `server --game .../StressPhysics.luau --ticks 400 --unpaced
  --profile-out run.folded --profile-window 1`. Each window snapshot is
  cumulative, so consecutive snapshots subtract into one tick. Ticks 0 to 19
  are dropped. Figures are inclusive main-thread milliseconds per tick.
- Studio Play: `studio --headless --frames 300 --demo StressPhysics.luau
  --run play --profile-snapshot snap.txt`. The snapshot covers the last five
  seconds. Headless Studio also ticks its small demo worlds (MeshGrid, Rings,
  Hallway) and the client replica.

## Third round: plan

### What was measured first

Release server, 400 ticks, ticks 0 to 19 dropped, load 18 to 24 on 24 threads,
three interleaved pairs through `just ab-bench`.

The demo was broken, not only slow. The work budget parks the bodies it cannot
afford this tick, and a parked body kept gaining gravity while it did not move.
When it was admitted again it carried that speed, and until then the solver read
it as a moving body of endless mass. A block reached 3.8e12 m/s by tick 100 and
71% of the blocks were under the tray by tick 400. Launched blocks swept the
whole grid, and could use up the budget, which stops physics for good. A parked
body now gains no speed and pushes nothing (`scene::ParkedMotion`,
`physics/AGENTS.md`, "Parked bodies"). More bodies now move each tick (about
24,000 before, 45,000 to 65,000 after) and the tick is still shorter:

| ms per tick | Before | Parked bodies at rest |
|---|---|---|
| tick mean | 117.6 | 82.7 |
| tick p99 | 572 | 272 |
| physics.contacts | 67.0 | 46.5 |
| physics.solve | 17.0 | 26.7 |
| physics.continuous | 62.4 | 20.0 |
| physics.continuous.gather | 37.7 | 5.2 |
| physics.publish-events | 12.0 | 3.6 |

The right column is the baseline of everything below.

### Where the time goes

Worker occupancy (`--flag engine.jobs.occupancy=true`) says 13.1 of 29.5 s are in
no pooled dispatch: 44% of a tick is one thread working while 23 wait. Time the
owning thread spends in a span itself, not in a child:

| ms per tick | Span | What it is |
|---|---|---|
| 5.8 | `index-dynamic` | serial bounded grid build |
| 4.8 | `continuous`, no span | second grid, over swept bounds, and reach loops |
| 3.5 | `solve-prepare` | edges, colours, block lists |
| 2.2 | `simulation`, no span | |
| 2.0 | `contact-surfaces` | |
| 1.9 | `solve-gather-index` | an `unordered_map` from body to index |
| 1.7 | `editable-mesh` | admission |
| 1.7 | `solve-rest` | |
| 1.7 | `narrowphase`, no span | |
| 1.6 | `publish-events` | |
| 1.2 | `solve-remember`, pair sort, `publish-velocity` each | |

Parallel stages that split badly: `SweepFastBodies#4` (event islands) is as long
as its longest island, 1.5 threads used; `PublishContactEvents#1` uses 4.9.

### Questions and the tool for each

- Is a stage slow, split badly, or waiting for a worker? Worker occupancy.
- Did this change pay? `just ab-bench`, paired, with instructions and cycles.
- Are the bytes the same? `just physics-stress-replay`, a hash per moment.
- Which lines? `perf record` on the replay of one moment.

### Candidates, largest first

1. Serial grid builds, about 10 ms. Expected 4 to 6.
2. Serial parts of the solver: prepare, index, rest, remember. About 9 ms,
   expected 5.
3. Serial loops in narrowphase, surfaces, pair sort, publish. About 8 ms,
   expected 4.
4. Event islands: one island is the whole stage. Expected 1 to 2.
5. The descent itself, 10 ms, already 16 threads wide.

## Studio Play, per frame (ms)

| Span | Before mean | Before max | After mean | After max |
|---|---|---|---|---|
| frame | 252.5 | 335.0 | 112.0 | 174.5 |
| world tick (StressPhysics) | 200.6 | 251.1 | 69.7 | 91.9 |
| physics.contacts | 116.9 | 153.8 | 38.7 | 55.2 |
| physics.simulation | 76.6 | 95.6 | 27.8 | 42.6 |
| physics.editable-mesh | 5.8 | 7.6 | 1.9 | 2.6 |
| replication links | 39.3 | 47.0 | 20.1 | 27.3 |
| scene.SyncReplicate | 10.6 | 16.3 | 0.002 | 0.004 |
| Authority::PublishMany | 18.1 | 22.6 | 19.3 | 26.4 |
| presentation | 9.6 | 43.0 | 11.1 | 53.3 |

4.0 fps to 8.9 fps headless (p50 frame 259.5 to 108.2 ms).

## Server tick (ms)

| Span | Before avg | p99 | max | After avg | p99 | max |
|---|---|---|---|---|---|---|
| tick | 71.1 | 111.4 | 118.2 | 66.1 | 120.7 | 165.3 |
| physics.contacts | 35.9 | 61.7 | 67.6 | 34.9 | 83.1 | 116.2 |
| physics.solve | 19.7 | 40.4 | 42.0 | 19.3 | 54.9 | 75.4 |
| physics.simulation | 28.9 | 50.3 | 52.1 | 28.3 | 56.6 | 68.0 |
| physics.continuous | 17.4 | 34.1 | 36.5 | 17.1 | 32.9 | 56.3 |
| physics.continuous.events | 9.6 | 20.8 | 22.2 | 9.5 | 19.4 | 25.6 |
| physics.continuous.gather | 4.9 | 12.7 | 15.5 | 4.8 | 15.1 | 42.5 |
| physics.sync-broadphase | 8.8 | 15.8 | 24.0 | 8.5 | 18.6 | 45.4 |
| physics.index-dynamic | 7.1 | 13.2 | 17.2 | 6.8 | 16.5 | 42.8 |
| physics.publish | 7.1 | 11.8 | 15.6 | 6.9 | 12.9 | 19.2 |
| physics.publish-events | 3.8 | 7.0 | 9.0 | 3.8 | 6.7 | 9.8 |
| physics.publish-structural | 2.1 | 3.5 | 4.2 | 2.1 | 3.3 | 3.4 |
| physics.narrowphase | 5.6 | 12.6 | 14.7 | 5.5 | 23.8 | 33.1 |
| physics.broadphase | 3.2 | 7.7 | 9.7 | 3.1 | 7.8 | 8.3 |
| physics.editable-mesh | 5.1 | 7.3 | 9.3 | 1.9 | 2.7 | 4.2 |
| jobs.join (main waits on workers) | 4.4 | 14.7 | 19.2 | 5.2 | 20.2 | 54.9 |

The server already ran the world on the owning thread, so only the admission
change shows there. The after maxima are larger than before and come from
`jobs.join`: the main thread waiting for workers the OS had descheduled under
the load of other builds. Those runs are noise, not a regression in the code.

## What causes the max frames

- The landing. Ticks 140 to 210 (about 4.7 to 7 s) are when the lattice hits
  the floor: contacts jump, and `physics.solve`, `physics.continuous.events`
  and `physics.narrowphase` all peak together. This is real work.
- Worker stalls. A single `jobs.join` or a parallel stage (`contact-compact`,
  `fill-dynamic`) at five to ten times its mean, with its neighbours normal,
  is the main thread waiting for a worker that is not running. Seen only
  while other processes load the machine.
- Studio presentation. `Viewport 1` / `ViewRecording::Begin` spike to 27 to
  53 ms on a few frames (render side, not physics).

## Changes kept

1. **A dominant world ticks on the owning thread** (`world/src/Universe.cpp`,
   `LanesPay`). With two or more worlds, Universe gave each world a lane on
   `Jobs::ForWorkers`, and a nested `Jobs::For` inside a lane runs inline. So
   in Studio Play the 100,000 body world ran every physics loop on one core
   while 22 workers idled (1.1 cores busy over the run). A world of 4 ms or
   more that costs three times all other worlds together now ticks on the
   owning thread with the whole pool. Frame 252.5 to 134.5 ms on its own.
2. **Admission without a full sort** (`physics/src/WorkBudget.cpp`).
   `AdmitMovingWindow` sorted every moving body by (region, id) each tick.
   It now buckets bodies by region through a small table and sorts ids only
   inside a region over its quota. The collider walk charges its work once
   instead of once per collider. `physics.editable-mesh` 5.4 to 1.8 ms; the
   active window is the same set.
3. **SyncReplicate skips unchanged stores** (`scene/src/Services.cpp`). It
   walked the whole tree twice a frame. It now keeps, per store, the mutation
   versions of `Hierarchy`, `InstanceClass`, `ClientLocal`,
   `WithholdDescendants`, `Replicate` and `ServiceComponent` plus
   `Classes::Revision()`, and returns when none moved. `LayoutRevision` was
   tried first and rejected: sleep and contact tags move bodies between
   tables every tick, so it never repeats. 10.6 ms to 0.002 ms.

Determinism (`512` entities, 200 ticks) and replay (`256`, 120) stay
byte-identical; `test_physics`, `test_world`, `test_scene`,
`test_replication` pass.

4. **Retained changes for a joining client in parallel**
   (`replication/src/Authority.cpp`, `RetainStreamingChanges`). A client
   joining StressPhysics is sent a 46 MB snapshot at the chunk rate, about
   900 ticks. Every one of those ticks it walked each slot's changed rows
   into that slot's `Unconfirmed` map, 7.3 ms on one thread. Slots now run
   as one parallel batch, each filling its own map in serial order:
   `Authority::Streaming` 7.3 to 0.1 ms.
5. **Change gathering without a search per row** (same file).
   `GatherChanged` walks an escaped column's runs with a forward cursor
   over the sorted changed ids, and carrier ids that come back in order are
   not sorted again. `GatherChanged` 3.7 to 3.3 ms, `FinishMany` 7.4 to
   6.9 ms.
6. **Contact events merged in parallel chunks** (`physics/src/Publish.cpp`).
   A chunk starts its cursor into last tick's touching set where the serial
   merge would stand at its first pair, retires up to the next chunk's first
   pair and never splits equal pairs, so the joined output is the serial
   one. `physics.publish-events` 2.95 to 2.19 ms.
7. **Continuous events per island** (`physics/src/Continuous.cpp`). An event
   only reads and writes the fractions of bodies it can reach, so bodies are
   joined when their swept envelopes overlap and one moves, or when an
   initial event names a still one. Measured on StressPhysics: 8,000 to
   10,000 islands a tick, the largest about 3,000 of 22,000 moving bodies.
   Each island pops its own heap on a worker. The event order gained a full
   tie-break, so an island pops in the order one heap over all events would:
   200 recorded ticks are byte-identical with islands and with every event
   forced into one island. Unspent budget leases go back to the pool, so the
   charge is what was used (the first version charged whole leases and
   exhausted the budget on tick 62). `physics.continuous.events` 8.8 to
   4.4 ms, plus 0.65 ms to build the islands.
8. **Nameplates stay out of portal transfers** (`script/src/Nameplates.cpp`,
   `scene/src/portals/PortalTransfer.cpp`). Not performance: the
   `test_studio` portal handoff failure. The BillboardGui nameplate added in
   f3b694c28 put `gui.Layer` under every character, a portal body cannot
   copy it, and every player transfer was refused. The nameplate is now
   `NotArchivable` and a transfer leaves non-archivable children behind, as
   a clone does; the destination makes its own.

9. **Sleep flags by merge** (`physics/src/Solve.cpp`, `solve-wake`). Bodies
   and the resting list are both sorted by owner, so one merge replaces a
   binary search per body. `physics.solve-wake` 2.0 to 1.3 ms.
10. **`Store::MarkChangedWhere`** (`ecs`, used by `physics/src/Publish.cpp`).
    Marks `T` on every kept row of the matching tables with one table lookup
    per table; the marks, counters and changed-entity order equal
    `MarkChanged` per row (`test_ecs` checks it). `publish-structural` 2.1 to
    1.4 ms.
11. **Carriers follow membership** (`replication/src/Authority.cpp`). For an
    observed component the carrier list is rebuilt when its membership epoch
    moves, not on every value write, so a Transform column written every tick
    is not walked again. `Authority::FinishMany` 6.9 to 6.0 ms.

12. **Progressive join** (`replication` `Authority::SetJoinNearness`,
    `scene::DistanceFromPlayer`, Studio `PlayLink`, server). When a joining
    client can see more than 4,096 entities, the 4,096 nearest its character
    (ties by id) go into the preface, which the replica applies as an
    overlay before the world blob. A StressPhysics client in Studio Play held
    4,097 parts about 2 s after joining; the full 46 MB world still lands
    about 100 s later. A world no bigger than the count gets no preface, so
    small joins are one message as before. `test_replication` checks the
    nearest rows arrive first and the join still completes.

## Second round, same machine, A/B (ms per tick, ticks 20 to 300)

Old binary is the tree after change 2; new is after change 7. Two
interleaved runs each, load average 6 to 8.

| Span | old avg | new avg | old p99 | new p99 |
|---|---|---|---|---|
| tick | 61.3 / 61.6 | 61.6 / 58.6 | 103.7 / 94.0 | 136.5 / 93.4 |
| physics.simulation | 25.2 / 25.2 | 23.3 / 22.3 | 45.1 / 46.0 | 51.8 / 40.9 |
| physics.continuous.events | 8.8 / 9.0 | 4.8 / 4.7 | 19.4 / 20.1 | 15.2 / 14.1 |
| physics.publish-events | 3.4 / 3.4 | 2.9 / 2.7 | 5.7 / 6.8 | 7.8 / 6.1 |

The 136 ms p99 of the first new run is one `jobs.join` stall (tick 56,
`physics.contacts` 155 ms), the worker-descheduling spike described above.

Studio Play, headless, after all changes: 89.1 ms mean, 135.9 ms max with
the default demo worlds (Rings, MeshGrid, Hallway, which a saved
preferences file without `defaultWorlds` also opens), and a single Play
world (preferences with `"defaultWorlds": []`) measured 86.7 ms mean,
128.9 ms max after change 4, 11.5 fps. Single-world figures vary 87 to
112 ms between runs with the machine load.

## Tried and rejected

- **Wide (SIMD) contact sweep.** Rows of a run packed into four-lane
  batches with no shared movable body, each body's rows kept in order, and
  the one-row arithmetic done lane by lane (SSE, no FMA in this build). 200
  recorded StressPhysics ticks were byte-identical to the one-row sweep. But
  under paired runs `solve-sweeps` fell only 6.2 to 5.0 and 8.7 to 6.9 ms
  while packing and unpacking added 3.1 and 4.3 ms, so `physics.solve` rose
  19.4 to 21.7 and 25.2 to 27.7 ms. The sweep is bound by loading and
  storing bodies, not by arithmetic; it only pays if contact setup writes
  the lane layout directly. Reverted.
- **Incremental dynamic grid.** Measured first: of about 90,000 to 100,000
  dynamic proxies, 5,000 to 36,000 (5 to 40 percent) change cells every
  tick, and 300 to 1,700 bodies sleep or wake, which renumbers every proxy
  after them. The grid is one flat bucket array; moving that many proxies
  one at a time costs about what rebuilding all of them does (4.8 ms), and
  the renumbering means stable slots first. Not built.
- **Parallel bounded grid rebuild.** With a work budget active (always, in a
  prepared physics world) `HashGrid::RebuildGeneratedParallel` falls back to
  the serial bounded build. A route that charged the exact serial cost up
  front and then ran `BuildIndexParallel` did produce identical bytes and
  charges, and the parallel build ran (495 of 898 rebuilds), but an A/B over
  two runs each showed `physics.index-dynamic` 8.2/6.8 ms serial against
  8.2/8.0 ms parallel. The parallel radix build of 100,000 proxies took
  4 ms p50, no better than the serial one. Reverted. Retested on a quieter
  machine (load 3): 4.63/4.41 ms serial against 4.76/5.25 ms parallel.

## Remaining work, largest first

- **`physics.solve`, about 18 ms.** The sweeps already run by island, by
  colour or by spatial group with a serial border, eight dispatches a tick.
  A lane layout only pays if contact setup writes it directly (see the wide
  sweep above). Serial parts left: `solve-partition`
  1.4 ms, `solve-gather-index` 1.2 ms (an `unordered_map` rebuilt per tick),
  the wake pass 1.3 ms.
- **`physics.index-dynamic`, about 7 ms.** See the incremental grid above:
  stable proxy slots and a bucket layout that takes single inserts come
  before moving only the crossers.
- **`physics.continuous.gather`, 3.5 to 5 ms**, already parallel; the cost
  is the sweeps the 1 cm pair reach asks for, a behaviour change.
- **Join bandwidth.** The nearest 4,096 parts arrive in about 2 s, but the
  rest of a 100,000 part world still takes about 100 s at the chunk rate.
- **`PhysicsTickRate`.** Solving below the tick rate lowers the mean, not
  the cost of a solving tick.
