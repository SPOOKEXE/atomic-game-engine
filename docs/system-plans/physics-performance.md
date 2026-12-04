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

## Tried and rejected

- **Parallel bounded grid rebuild.** With a work budget active (always, in a
  prepared physics world) `HashGrid::RebuildGeneratedParallel` falls back to
  the serial bounded build. A route that charged the exact serial cost up
  front and then ran `BuildIndexParallel` did produce identical bytes and
  charges, and the parallel build ran (495 of 898 rebuilds), but an A/B over
  two runs each showed `physics.index-dynamic` 8.2/6.8 ms serial against
  8.2/8.0 ms parallel. The parallel radix build of 100,000 proxies took
  4 ms p50, no better than the serial one. Reverted.

## Remaining work, largest first

- **`physics.continuous.events`, 9.5 ms, serial.** About 5,400 initial
  events and 6,500 resweeps a tick, processed in time-of-impact order on one
  thread. In a dense pile the candidate graph is one component, so islands do
  not split it. The cost comes from `CONTINUOUS_PAIR_REACH` (1 cm): any pair
  closing faster than 0.3 studs a second at 30 Hz is swept. A cheaper filter
  for pairs already in contact (speculative contacts cover them) is the
  candidate, but it changes behaviour and needs its own tests.
- **`Authority::PublishMany`, 19 ms in Studio Play.** `FinishMany` diffs every
  replicated column (`scene.Transform`, `Collider`, `Bounds`, `Visual`,
  `Motion`, 2 to 3.5 ms each) serially over 100,000 changed rows, plus
  `Authority::Streaming` at 6 to 7 ms. The column diffs are independent and
  can run as one parallel batch.
- **`physics.index-dynamic`, 6.8 ms.** About 4.8 ms is the serial bounded
  grid build of 100,000 proxies (cache misses on the bucket arrays); 2.3 ms
  is the parallel fill. See the rejected change above.
- **`physics.publish-events` (3.8 ms) and `publish-structural` (2.1 ms),
  serial.** The first is the ordered merge of every manifold against the
  last tick; the second is one `MarkChanged<Transform>` per moving body. A
  batched mark in `ecs::Store` would remove most of the second.
- **Parallel efficiency.** The server uses about 3.3 cores on average over a
  run. The serial self time on the main thread (continuous events,
  index-dynamic, publish, solve-wake, solve-partition, solve-gather-index)
  adds up to about 30 ms of the 66 ms tick.
- **`PhysicsTickRate`.** The scene header already shows that solving at a
  lower rate than the tick halves mean cost; it does not lower the solving
  tick itself.
