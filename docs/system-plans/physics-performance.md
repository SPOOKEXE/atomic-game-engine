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

## Sixth round: a server of the demo, and still parts that a script moves

Measured on a machine that was never quiet (load 20 to 100, 24 threads), so with
both binaries in turns: `stress-replay` at its churn moment (12 to 16 rounds of 4
replays of 4 ticks), servers of 220 unpaced ticks (14 rounds), and user cycles.

The replay hash is equal before and after at all six moments with 0, 1 and 5
workers. The fingerprint a recording ends with is equal too: StressPhysics after 300
ticks with 0, 6 and 23 workers, and twelve other scenes after 400 with 0 and 9. Short
recordings are not enough here. One change (see the box with room ahead, below)
passed at 60 ticks and differed from tick 145.

On the server a tick of StressPhysics takes 4 to 8% less processor time: 377 to
360 ms summed over all threads (13 of 14), user cycles 1848 to 1705 million (12 of
14). The wall time of a whole tick could not be told apart: its median moved by more
from round to round than the changes save (6 of 14 better, best tick 37.7 to 34.8 ms).

The pool pins its workers to cores. When other pinned programs run beside it, a
worker can wait 50 ms for its core and `jobs.join` holds half of the tick. The
comparisons were run with a preloaded `pthread_setaffinity_np` that does nothing,
which made them usable.

### Changes kept

23. **A box walk of the grid looks up its cells together** (`spatial`,
    `GridInternals::WalkBox`). Cells beside each other lie far apart in the table, so
    each lookup waited for memory. Up to 32 are fetched ahead now. An entry carries
    whether its cell is the first of its proxy's range, so an entry reported from
    another cell is dropped without a read of the range. The work charged is the
    same. `physics.query` 4.58 to 3.58 ms (11 of 12), again -21% (11 of 16).
24. **Moved rows are told on workers and marked by the owner**
    (`Publish.cpp`). `physics.publish-structural` 1.24 to 0.45 ms (12 of 12).
25. **Workers join the islands of fast bodies themselves** (`Continuous.cpp`), in
    a union that keeps the lower root, in place of lists of pairs that one thread
    joined. Bodies that were stopped are a list and not a flag per body.
    `physics.continuous.islands` 2.68 to 2.17 ms (12 of 12).
26. **Bodies are linked to their contacts while the contacts are prepared**
    (`Solve.cpp`), as the first range of the same dispatch.
    `physics.solve-prepare` 4.99 to 4.11 ms (10 of 12).
27. **Whether still colliders still belong is asked on workers, and only the strays
    are edited** (`StaticColliders.cpp`). In a world with parts of a viewer's own,
    any write to the tree of instances asks every still collider whose it is, and one
    that had gone made all of them be gathered and the grid be built again. Nearly
    all of an answer was the lock of the class table, which `Classes::Describe` takes
    at each step up the tree, and on workers that lock was as slow as one thread. A
    part without a mark of its own is what its sibling of the same class is, so the
    lock is taken once a family. `physics.sync-statics` with 20,000 still parts, one
    of them a viewer's: 2.6 to 0.48 ms when something was relinked (5 of 5), 4.4 to
    0.48 ms when six parts were replaced (5 of 5).

### Tried and refused

- **A box with room ahead for a still part that a script keeps moving**
  (`ProxyTree`). It leaves its place in the tree less often, and
  `physics.sync-statics` of StressMirrors went from 0.64 to 0.40 ms. But
  StressPhysics ended in another state from tick 145 on. The likely way: a query is
  charged for each node it visits, so the shape of the tree reaches the work budget.
  Reverted.
- **Writing the solver's order of manifolds on workers** (`NarrowPhase.cpp`):
  `physics.contact-compact` -13% in one set of runs (11 of 12), and level in two
  others (8 of 16, 6 of 10). Reverted.
- **Copying the proxies and measuring the cell size on workers** as the grid is
  built. The serial part went from 1.8 to 1.3 ms, and the whole build took as long
  or longer: `physics.index-dynamic` p50 +21% (2 of 10 better). Reverted.
- **Finding the solver's bodies on workers** (`solve-gather-owners`): 0.23 to
  0.38 ms. The serial pass over consecutive names is already short. Reverted.
- **Writing the still parts of a long change list on workers.** StressScripts moves
  5,000 a tick and was level (-3% at best, more cycles): what is left is the tree,
  which one thread edits. Reverted.
- **Keeping the axes of a swept shape that does not turn.** No change in the cycles
  of the sweeps (1 of 3). Reverted.

## Fifth round: the descent's threads (Studio Play)

Target: `physics.contacts` in release Studio Play, 19.1 ms a frame in
StressPhysics and 9.1 in Cube. Measured with `just bench suite.engine.physics.bench.stress-replay`
(bench preset, 23 workers, load 8 to 34 from other builds) and `just bench --a`
in interleaved pairs. Wall time moved 2x between runs of one binary, so the
counts below are user cycles, cache misses and the p50 or minimum of a span
over 12 to 16 replayed ticks, with how many pairs agreed. Every hash of both
scenes is equal before and after, also with 3 and 1 workers, and
`just bench suite.engine.physics.bench.rigid-quality` is equal digit for digit.

Where the contacts go, from a release server run (worker time summed, ms a
tick): the descent 131, the narrow phase's measure 40, the broad phase's
queries 37, contact setup 27, remember 15, contact events 13. The descent of
the Cube heap is 31 ms on one thread; spread over 24 participants it was 80 to
97 ms of their time, about half of it SMT and half shared cache lines.

### Changes kept

21. **Wide islands share one plan, small islands fill the waits**
    (`RigidBlocks.cpp`, `SolveShared`). Wide islands were solved one after
    another, each with its own 130 waits, and the small islands as tasks after
    them, so the largest small island (up to 2,047 constraints, 2 to 4 ms)
    ran alone at the end. Step `n` of every wide island's plan is now one step,
    and a participant that waits for a step solves a whole small island
    instead of spinning, largest first. Churn moment, base against this:
    descent p50 -19%, minimum -23%, `physics.contacts` -7.5%, user cycles -5%
    (6 of 6 pairs). Landing and the Cube heap: no change (one wide island).
22. **A participant claims its own share of each step first** (same file).
    Blocks were claimed from one counter, so a body went to another core every
    sweep. Each participant now starts at the same share of every step and
    takes others' leftovers after. Cube heap: descent p50 -7.6%, minimum
    -7.9%, cycles -3.9%, cache misses -15.7% (8 of 8 pairs). Churn: no change.

Studio Play, one windowed 20 s run after both (release, others' changes
included, load 8 to 12): Cube `physics.contacts` 7.5 ms and descent 3.1,
against 9.1 and 4.2 in the earlier sweep, while the spans not changed moved
about 10% too. StressPhysics 20.7 against 19.1: no change visible in a single
run.

### Tried and refused

- **Updating a contact right after its later body in the sweep**, instead of in
  a pass after it, for islands without joints. Same bits, 15 fewer waits per
  solve. Cube heap: descent minimum +5% (6 of 8), cycles -0.9%. Not kept: the
  waits are not what the descent pays for.
- **One count of finished blocks per participant and step** instead of one
  per block: cycles -0.7%, descent within noise. Reverted.
- **Finding each contact's run of the impulse cache in one walk in pair order**
  before setup, instead of a binary search per contact in island order. The
  search is a quarter of the setup loop's cycles, but the extra pass cost more:
  `solve-prepare` +14% on churn (6 of 8). Reverted.
- **Skipping the second axis test of a box pair that does not touch.** The
  speculative test exits at the first axis with a gap over 2 mm, so it is
  already cheap: `SeparatedBetween` is 0.7% of cycles. Not built.
- **Each wave's bodies in Morton order of their place** instead of entity
  order, so a share's neighbours stay on one core. Every hash of both scenes
  stayed equal (23 workers), as expected: bodies of a wave share no contact.
  Cube heap, same binary with and without: cycles +1.1%, cache misses +5.8%,
  descent within noise, `solve-order` +43% (8 of 8). Churn: no change, order
  +41%. Entity order already keeps a heap's neighbours close. Reverted.
- **Fewer participants in the descent** (12 or 16 of 24). Cube heap: cycles
  -7.9% and -9.0% (8 of 8, 10 of 10), cache misses -3%, descent p50 -12 to
  -19% but minimum +4.8%. Churn: descent minimum +17.5% (10 of 10 worse). It
  trades the quiet machine's best case for the loaded one's, so no count was
  fixed. Reverted.

### Sleep inside a moving island (built, measured, removed)

A switch, `SetSleepInMovingIslands`, was built and measured in commit
`1c9dcf412` and then removed, because it lost on every measure below. On, a body that has
rested `SLEEP_SETTLE_SECONDS` sleeps while others of its island move, joined in
one set with the still bodies it touches. A rested body touching a mover stays
awake as the part's edge (without that rule each part was woken the step after
it lay down, and Cube played 10.8% slower). The edge wakes the part by moving
faster than `WAKE_SPEED`, through `RigidSolverState::PartWatches`: the two may
rest a speculative gap apart, which the broad phase does not pair a moving body
with a still one across, so no manifold would show it. The benches turn it on
with `MONO_STRESS_REPLAY_PARTIAL_SLEEP=1` and `MONO_RIGID_QUALITY_PARTIAL_SLEEP=1`.
A moment saved without it holds no sleep, so the replay was warmed 60 ticks.

| | off | on |
|---|---|---|
| Cube play, 440 ticks: asleep at the end | 0 | about 1,250 of 10,000 |
| Cube play: instructions, cycles, cache misses | | -6.6%, -1.2% (4 of 5), +14% (5 of 5) |
| Cube play: wall | 7.40 s | 8.89 s (5 of 5 slower) |
| `cube-late` warmed: tick minimum | 14.6 to 15.6 ms | 16.8 to 19.7 ms (3 of 3) |
| `cube-late` warmed: contacts minimum | 10.6 to 11.6 ms | 12.3 to 14.6 ms (3 of 3) |
| `cube-late` warmed: descent minimum | 4.7 to 5.4 ms | 4.2 to 5.0 ms (2 of 3 lower) |
| `cube-late` warmed: `solve-wake`, `solve-rest` p50 | 0.12, 0.09 ms | 1.3, 0.5 ms |
| StressPhysics play: asleep at the end, cycles | 310 | 398, +0.1% and +1.9% |

The descent gains what the sleepers no longer cost, and the parts lying down
and being woken again cost more on the owner thread than that. Quality, rigid
quality bench: xyz, stacks, mass ratio and the joint rows unchanged; impact
penetration maximum 5.6 to 10.3 mm and one sleeper left more than 1 cm in
another body (none off). Removed. Kept lesson for any later attempt: a part
asleep beside an awake body needs its own wake watch, because the broad phase
does not pair a moving body with a still one across a speculative gap; without
it a shoved plank left a sleeping column floating.

### What is left

The descent is still the largest cost: 15 iterations and two settling sweeps
over every contact, three responses per contact per iteration, SSE only.
Neither place order nor fewer threads paid. What would change Cube is still
what keeps its heap moving (below).

## Fourth round: why `Cube` costs what it does

The demo sweep (release, 1280x720, 8 s) gave `Cube.luau` 9.8 ms of
`physics.contacts` and 4.2 ms of `physics.simulation` a frame for 10,000 blocks,
against 12.1 and 10.7 for the 100,000 of StressPhysics. The ratio is real work,
not a scaling fault: the cube's heap never goes to sleep, and the work budget
parks most of StressPhysics, so the cube solves every block every tick.

Measured with `just bench suite.engine.physics.bench.stress-replay`, bench preset,
23 workers, load 10 to 20. Milliseconds per 30 Hz tick, p50 of 8 to 12 replayed
ticks.

| moment | tick | contacts | solve | descent | continuous | bodies in one island |
|---|---|---|---|---|---|---|
| `cube-landing`, tick 60 | 13.9 | 7.9 | 4.9 | 2.7 | 5.1 | 807 |
| `cube-heap`, tick 240 (8 s in) | 27 to 30 | 18.7 | 12.4 | 9.4 | 9.1 to 10.6 | 9,975 |
| `cube-late`, tick 450 | 20.3 | 14.1 | 8.9 | 6.8 | 5.1 | 9,997 |

- **The heap is one island that never sleeps.** An island sleeps whole, after
  every body in it is under 0.05 m/s and 0.15 rad/s for half a second. Played on
  to tick 1800 (60 s), no more than 10 of the 10,000 slept after tick 220, and
  the fastest block was down to 0.055 m/s at tick 1680 without the heap
  sleeping. In the
  settled heap 3 to 30 blocks a tick are over the speeds, among them upright
  columns on the floor sliding 5 to 8 cm/s under the load. So 18,000 to 21,000
  manifolds and about 49,000 rows are solved every tick for as long as the demo
  runs. The server run of the demo agrees: at tick 300 one island of 9,982,
  nothing asleep, 96 ms of solver worker time a tick.
- **Where a heap tick goes** (user cycles, `perf record -e cycles:u`, `cube-heap`):
  the descent's `Accumulate` 12.5%, `Respond` 10.5%, `SolveBody` 6.5%,
  `UpdateContact` 4.2%; grid queries `OverlapBox` 14.4%, `ShapeCast` 7.4% and
  `TraversalBudget::Consume` 2.2%. The grid is queried three times a body a
  step: the broad phase, the continuous gather, and the continuous islands walk.
- **The continuous events run on one thread.** With every block moving a little,
  the continuous islands join the whole heap, so `physics.continuous.events`
  (3.4 ms at `cube-heap`) is one task on the calling thread while the workers
  wait.

### Tried and refused this round

- **Friction warm start kept in world space.** `ContactTangentBasis` changes its
  seed axis where a normal crosses 0.577 on X or Y, so a cached friction impulse
  can come back along other directions. Stored as a world vector and projected on
  the new basis, the heap settled no differently over 900 ticks (0 to 5 asleep
  either way, the fastest block within the spread of one run). Reverted.
- **`TraversalBudget::Consume` taken inline in the grid walks.** Same hash,
  instructions -2.8% (6 of 6 pairs) but cycles -0.1% (3 of 6): the walk waits on
  memory, not on the call. Not kept.
- **A box walk reading a proxy's first cell from its bounds** instead of
  `HashGrid::Ranges`, to save a cache miss. Cycles +7.4%, instructions +15% (6 of
  6): duplicate entries now load the proxy and floor three coordinates. Reverted.
- **Skipping the continuous gather or islands walk for slow bodies.** Exact only
  if every pair that could pass the reach test is still examined and the budget is
  charged as before. The lower moving body reports a pair from its own cast, and
  the casts are not symmetric, so a fast body cannot report for a slow one
  without a second test, and the charges feed the work budget, which decides what
  is parked. Not built.

### What would change `Cube`

Making a settled heap sleep is the only change worth more than a few percent, and
it changes behaviour, so it was not made here. The candidates: let a body that has
rested half a second sleep inside an island whose other bodies still move, waking
through `SleepGroups::Disturb` as now; or stop what keeps the heap moving (below).
Either needs `just bench suite.engine.physics.bench.rigid-quality` and `mono.complexsims/suites/physics/tests/SolverQuality.cpp` to stay
green.

### Why the heap keeps moving

Played from the start in the stress replay bench (30 Hz, 4 workers) to tick 1200
with throwaway switches, counting each tick the bodies over 0.05 m/s:

| run | asleep at 1200 | moving a tick, last 300 ticks |
|---|---|---|
| as shipped | 4 | 144 |
| 40 iterations from tick 450, after the heap formed | 3 | 114 |
| 6 settling sweeps instead of 2 | 0 | 174 |
| friction halved / doubled / off | 11 / 72 / 0 | 113 / 515 / 4,774 |
| no position recovery | all, by tick 700 | 0 |
| 40 iterations from the start | all, by tick 200 | 0 |

- It is not slow convergence of a heap that has formed: 40 iterations once the
  heap is down barely change it. 40 iterations from the start keep the lattice
  standing as columns, which sleep; that is another scene, not a fix.
- Friction is not too weak: halving and doubling it leave the heap moving.
- Position recovery is what keeps it going. Without it the heap sleeps, but the
  landing's overlaps stay (p99 26 cm, worst 68 cm), so it cannot go. With it, the
  overlaps unwind very slowly: p99 9 cm at tick 100, 1.6 cm at tick 800, and about
  2,000 bodies still more than 5 mm into a neighbour at tick 1000. Six settling
  sweeps unwind them faster (p90 0.9 mm by tick 1200) and still do not stop the
  heap.
- The movers are not the deeply overlapped bodies (their share of movers matches
  their share of the heap), and they come in bursts of 45 to 290 a tick, spread
  over every height. Blocks slide at 0.1 to 0.6 m/s, some near the walls fall
  at 2 m/s at 30 s. It looks like small avalanches set off by recovery reshaping
  the pile, but that is a guess, not shown.

No change was made. The next test is whether recovery that never moves a body
across its contacts' normals (or only out of overlap gained this step) lets the
heap settle with the landing overlaps still unwound.

### The static set in small demos

`physics.sync-statics` in StressScripts, ServerDefault and Rings is not a
resync of an unchanged set. Counted on the bench server: every anchored part
those scripts move is a real move (StressScripts 5,000 rewrites a tick,
ServerDefault and Rings 512, none of them the same entry as before), and the
sync is already driven by the store's change list. A flat profile of
StressScripts over 300 ticks puts the whole static sync near 3.5% of user
cycles (`WriteEntry` 1.5%, `ById` sorting 0.7%, the sync 0.6%), against 11% in
the Luau interpreter alone. About 0.23 µs a moved part. Nothing was changed.

## Third round

Five release server runs each side, 400 ticks, ticks 0 to 19 dropped, the CPU
frame graph averaged. Mean, then the lowest and highest run. Load was 9 to 21
before and 11 to 20 after, on 24 threads.

| ms per tick | Before | After |
|---|---|---|
| tick mean | 105.5 [94.6, 136.3] | 41.6 [37.5, 46.8] |
| tick p50 | 67.3 [58.2, 88.8] | 40.8 [36.8, 45.3] |
| tick p99 | 579 [544, 614] | 77.0 [59.5, 104] |
| `physics.contacts` | 33.6 [27.3, 50.4] | 24.1 [21.5, 27.4] |
| `physics.solve` | 14.9 [11.6, 23.9] | 13.5 [11.9, 15.5] |
| `physics.solve-descent` | 4.1 [3.5, 5.5] | 6.8 [6.0, 7.9] |
| `physics.narrowphase` | 6.1 [4.5, 10.1] | 3.8 [3.5, 4.3] |
| `physics.broadphase` | 2.1 [1.8, 2.8] | 3.1 [2.7, 3.6] |
| `physics.index-dynamic` | 7.1 [6.0, 10.3] | 3.1 [2.8, 3.5] |
| `physics.publish` | 10.5 [9.3, 13.5] | 3.7 [3.4, 4.0] |
| `physics.simulation` | 69.8 [64.8, 83.4] | 15.4 [14.0, 17.4] |
| `physics.continuous` | 61.3 [57.6, 71.2] | 11.8 [10.8, 13.2] |
| `jobs.join`, self | 33.9 [32.1, 38.3] | 6.5 [4.8, 8.6] |

The two sides do not do the same work. Before, most blocks were lost under the
tray and made no contacts; after, they stay in play, so the descent and the
broadphase have more to do and still the tick is shorter. With the parked fix
alone (change 13) the tick was 87.5 [76.6, 98.3].

### Changes kept

Change 13 alters trajectories. Every later one leaves the same bytes: the hash
of `just bench suite.engine.physics.bench.stress-replay` is equal before and after at three moments, and
equal with 3, 11 and 23 workers.

13. **Parked bodies are at rest** (`scene::ParkedMotion`, `physics/AGENTS.md`,
    "Parked bodies"). The work budget parks the bodies it cannot afford this
    tick. A parked body kept gaining gravity while it did not move, and the
    solver read it as a moving body of endless mass: a block reached 3.8e12 m/s
    by tick 100, 71% were under the tray by tick 400, and launched blocks swept
    the whole grid and could use up the budget, which stops physics for good. It
    now gains no speed and pushes nothing. Tick 105.5 to 87.5 ms.
14. **A dispatch takes back names nobody answered** (`parallel/src/Jobs.cpp`,
    `parallel/AGENTS.md`). Each dispatch waited until every worker the previous
    one had named woke and left, 0.4 to 0.8 ms each on a loaded machine. The
    caller now takes back a name its worker has not answered. 128 empty ranges 31 to 54 us, now 6 to 8; tick 69.0 to 46.8 ms.
    Every module that uses `Jobs` gains.
15. **The grid is built on every worker** in a scheduled step
    (`spatial::HashGrid`), with the charge of the serial build.
16. **Bodies are found through `OwnerIndex`**, a flat table filled on workers,
    in place of an `unordered_map` rebuilt each tick: 1.3 to 0.1 ms.
17. **Serial row loops run on workers** (`OnWorkers.hpp`): ordering, charging
    and matching pairs, the solver's passes over bodies and manifolds, choosing
    the moving window, loads and drag, joining contact events. 15, 16 and
    most of 17 took the tick from 87.5 to 69.0 ms.
18. **Shapes whose shadows stay apart are not swept** (`StayApart`,
    `ConvexQuery.cpp`). One direction, of the line between centres or a box's
    face, that shows a gap the motion cannot close settles the pair without a
    distance search. `physics.continuous` 24.7 to 18.8 ms on the heaviest moment.
19. **A flat touch adds no second stiffness** (`RigidBlocks.cpp`,
    `Accumulate`). It was a full sum of zeros. The contact part of the descent
    went from 20.2% to 18.0% of all cycles, the same in three of three pairs.

18 and 19 took the tick from 47.7 [41.6, 53.0] to 41.6 [37.5, 46.8].

20. **A replica indexes a received tick for queries alone**
    (`SyncQueryIndex`, used by `RecordReplicatedTick`). Few rows change in some
    received ticks, so the index took the world for a settled one and built the
    dynamic tree with the pairs of the whole heap, 100 to 250 ms, to drop it a
    tick later. Nobody asks a replica for pairs, so it now always fills the grid.

| Studio Play, ms per frame, five runs | Before 20 | After 20 |
|---|---|---|
| frame | 176.8 [112.7, 294.0] | 102.1 [94.6, 112.2] |
| `replica.record-tick` | 45.3 [10.2, 79.8] | 7.2 [6.6, 7.9] |
| `physics.index-dynamic`, both worlds | 39.8 [5.9, 71.5] | 2.8 [2.5, 3.1] |

Load was 18 to 32. A frame after it is about 34 ms of world tick, 34 of
presentation, 15 of `Authority::PublishMany` and 7 of the replica's record.

### What changed in smaller scenes

`Cube.luau` costs more than it did: 1.1 to 3.2 ms at the median tick before, 18
now. Its blocks used to land as upright columns and sleep. That was the parking
fault of the first 11 ticks, while the region quota grows: with parking off
altogether they tumble into one heap of 10,000, as they do now. With the same
heap on both sides (change 13 alone against all of them) the tick went from 22.3
to 18.0 ms (medians of five). `JointChainStress.luau` is level, 6.1 and 6.0 ms. Rigid quality
figures (`just bench suite.engine.physics.bench.rigid-quality`) are equal digit for digit. In the solver
bench, best of three runs each, the 20 cases take 0.62 to 1.02 of the time they
took.

### Tools

- `just bench suite.engine.physics.bench.stress-replay`: captures moments of the demo and steps each one
  again, with a hash of the state and the spans.
- `just bench --a COMMAND --b COMMAND`: two binaries in interleaved pairs.
- `--flag engine.jobs.occupancy=true`: how many threads each dispatch used and
  how long no dispatch was open.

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

## Second round, A/B (ms per tick, ticks 20 to 300)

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
  19.4 to 21.7 and 25.2 to 27.7 ms. Reverted. This was the row solver. The
  block descent that replaced it keeps the points of one contact in four lanes
  and needs no packing.
- **Incremental dynamic grid.** Measured first: of about 90,000 to 100,000
  dynamic proxies, 5,000 to 36,000 (5 to 40 percent) change cells every
  tick, and 300 to 1,700 bodies sleep or wake, which renumbers every proxy
  after them. The grid is one flat bucket array; moving that many proxies
  one at a time costs about what rebuilding all of them does (4.8 ms), and
  the renumbering means stable slots first. Not built.
- **Building the body order on workers** (`OrderBlocks`): `solve-order` 0.75 ms
  serial, 0.83 ms on workers. The links (`LinkBlocks`) went from 0.43 to
  0.29 ms, too little for the code it took.
- **Prefetching a body's contacts in the descent**: 10.2 to 11.3 ms at best. The
  descent is bound by arithmetic, not by waiting for memory.
- **Working the contact sums into the body sweep** (forced inlining): 20.2% of
  cycles without, 20.0% with.
- **A dense array of blow speeds** for the passes before the first sweep: those
  passes are under 0.8% of cycles together, so it was not built.
- **Turning axes inline and a ball test before a resweep** in the continuous
  pass: 17.9 to 17.1 ms at the heaviest moment and 5.6 to 5.7 at another, less
  than two runs of one binary differ.
- **Velocities written back on workers**: `publish-velocity` is 0.9 ms. The marks
  must stay serial and need a lookup per row, so at most 0.5 ms is there by
  estimate, and the order of changed rows would differ. Not built.

## Remaining work, largest first

The tick is 25 ms of work spread over every thread, 6.5 ms of waiting for the
last one, and about 10 ms on one thread in some 40 spans, none of them over
1 ms. No single span is worth a special case any more.

- **`physics.solve-descent`, 6.8 ms.** 15 iterations and two settling sweeps,
  four lanes wide, on every worker. Faster means wider lanes (the build is SSE2
  only) or fewer iterations, which is quality.
- **`physics.continuous.gather` 4.0 ms and `.events` 4.0 ms.** The gather is a
  grid query and the sweeps the 1 cm pair reach asks for. The largest island of
  events is one task, so 1.4 ms of the events is waiting for it.
- **Contact setup, `solve-prepare`, 3.0 ms**, already on workers. Writing lanes
  straight from the narrow phase would save the copy, at most about 1 ms.
- **`physics.index-dynamic`, 3.1 ms.** Stable proxy slots with single inserts
  would help only where few bodies cross cells; here 5 to 40% do.
- **Blocks leak through the floor of the demo**: 39% are below the tray at tick
  380, and 20% with nothing parked. The script sets the pose of an anchored 2 m
  floor whose rim moves at up to 4.4 m/s, and overlap is corrected at 3 m/s at
  most.
- **Join bandwidth.** The nearest 4,096 parts arrive in about 2 s, but the
  rest of a 100,000 part world still takes about 100 s at the chunk rate.
- **`PhysicsTickRate`.** Solving below the tick rate lowers the mean, not
  the cost of a solving tick.
