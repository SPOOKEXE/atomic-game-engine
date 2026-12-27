# Replication performance plan

Make replication scale with moving parts and clients.

## Built

- The static index patches moved anchored parts in place
  (`spatial::HashGrid::Refit`), and `BulkMoveTo` lists the few `ClientLocal`
  rows once per call.
- **Pose lane** (`replication/Poses.hpp`, protocol 17). The pose component
  (`AuthoritySettings::PoseComponent`, `scene.Transform` by default) crosses as
  per-client slot entries: a binding (slot, handle, code) until the receiver
  acknowledges it, then a difference from the newest acknowledged code. One
  byte an axis for small moves, two otherwise, the full code past 15 revisions
  or on a teleport, the rotation word only when it changed, and a two-byte
  entry when the code equals the baseline. A replica asks for the lane in
  `Applied::Lanes`; any other receiver, and any other component, stays on the
  generic path. The receiver turns entries back into the same wire codes, so
  the decoded row is the generic row by construction.
- **Authority dirty set and shared row work.** The survey builds the pose
  slot's changed rows once a tick as a dense ascending `(entity, code)` array,
  with suppressed rows left out, and authorities over the same store copy it.
  Every other component's changed rows are one ascending list built the same
  way, once a tick (`GatherRows`). Each client filters them by what it holds
  and adds them to its unconfirmed set in one merge
  (`OutstandingSet::EmplaceSorted`), so a publish costs the rows that moved or
  are unconfirmed, not the world.
- **The order is drawn, not sorted.** Each candidate has one integer rank.
  `Prioritise` takes the next best chunk of candidates until the byte budget
  is full and leaves the rest unsorted. The host's refinement (an occlusion
  raycast) runs only for a row that reached the front. Equal ranks fall back
  to entity, then component, so the order does not depend on lanes.
- **Any send of a value confirms it.** An unconfirmed row remembers which of
  the last 64 publications carried its present value, and an acknowledgement
  of any of them retires it. A row no longer resends for ever because each
  acknowledgement names an older send than the newest one.
- **Priority and budget.** Pose rows are ordinary candidates, so the host
  score (`mono.server`'s eye-distance falloff), waiting time and the
  starvation deadline order them and `Pack` stops at the byte budget. The
  reachable-row bound counts a pose row without a handle.
- **Kinematic grid (step 7).** An anchored part that moves out of the cells
  the static grid holds it in moves to a small grid of its own
  (`PhysicsWorld::KinematicIndex`) instead of rebuilding every static
  collider. It keeps its static slot, record and shape, so pair encoding,
  `NarrowPhase` and the solver are unchanged; `QueryStatic` drops its stale
  static entry and walks the kinematic grid too, in `BroadPhase`,
  `Continuous`, `Characters` and `Query`. Movers return by one static rebuild
  once a quarter of them have been still for 60 syncs. Adding or removing a
  static collider still rebuilds.
- **Per-subtree interest invalidation.** `scene::ClientVisibilityCache`
  reselects a row whose own `Replicate` changed and the subtree of a row with
  children whose parent, name, class or `Replicate` changed. Only a clear that
  dropped a write redoes the whole list.
- **Attribute deltas** (protocol 18). `ecs.AttributeTable` crosses as one
  entry per instance holding the slots changed since the revision that client
  acknowledged, found through the table's change journal, instead of the whole
  table as an overlay blob each tick. A join or resync still carries the table
  whole. See the replication `AGENTS.md`.
- **Overlay slices carry the known ancestors.** A slice staged for an oversize
  row also names every ancestor the client knows, so the receiver can order its
  hierarchy while the ancestors' own delta rows are held back behind the slice.
  Before this, a client could retry such a slice for ever.

## Results

Measured with `bench_studio --suite studio.bench.replicationstress` (bench
preset, 5 samples, 600 warm ticks so creations have drained). Studio's link
budget is 48 KB and 48 messages a tick, so an all-moving scene is
budget-bound: its bytes stay flat and the gain is in rows delivered.

| Scene | Measure | Before (`ba803346f`) | After |
|---|---|---|---|
| 20,000 moving, 1 client | rows sent a tick | 2,208 | 10,970 |
| | bytes a tick | 43,632 | 44,705 |
| | `Authority::Publish` | 10.2 to 11.5 ms | 5.0 to 5.8 ms |
| | `play links.deliver` | 6.5 to 6.9 ms | 7.2 to 7.6 ms |
| | `replica.delta` | 0.12 ms | 0.78 ms |
| 200 of 20,000 moving | bytes a tick | 4,005 | 1,412 |
| | `Authority::Publish` | 2.3 ms | 2.3 ms |
| 20,000 moving, 4 clients | `Authority::PublishMany` | 35.8 to 38.7 ms | 12.3 to 15.7 ms |
| | `play links.deliver` | 24.2 to 24.6 ms | 30.7 to 34.5 ms |
| 60 instances replaced a tick (churn) | `Authority::Interest` | 3.70 ms | 0.53 ms |
| | `Authority::Publish` | 7.87 ms | 4.4 to 4.8 ms |

Step 7 against the same build without it (bench preset, `play links.deliver`
holds the replica's index upkeep):

| Scene | Measure | Before (`d82f55a04`) | After (`029f042a0`) |
|---|---|---|---|
| 20,000 moving, 1 client | `physics.sync-broadphase` | 3.4 ms | 1.5 to 1.7 ms |
| | `play links.deliver` | 7.5 to 7.6 ms | 5.3 to 5.6 ms |
| 200 of 20,000 moving | `physics.sync-broadphase` | 2.8 to 3.1 ms | 0.1 ms |
| | `play links.deliver` | 5.1 to 6.2 ms | 2.2 to 2.5 ms |
| 20,000 moving, 4 clients | `physics.sync-broadphase` | 14.6 to 16.1 ms | 6.2 to 6.3 ms |
| | `play links.deliver` | 30.8 to 34.5 ms | 21.7 ms |
| churn | `physics.sync-broadphase` | 2.9 ms | 2.9 ms (adds and removes still rebuild) |

Real Studio Play, `studio --headless --frames 400 --demo
ReplicationStress.luau --run play --play-clients N` (dev build, so every
figure is unoptimised; means over the last five seconds), the same build with
and without step 7:

| Clients | Measure | Before | After |
|---|---|---|---|
| 1 | frame | 193.6 ms | 175.4 ms |
| | `play links.deliver` | 41.7 ms | 32.4 ms |
| | `physics.sync-broadphase` | 25.5 ms | 16.3 ms |
| | `replica.record-tick` | 33.2 ms | 24.0 ms |
| | `collect-replicated` | 8.9 ms | 6.8 ms |
| | `Authority::PublishMany` | 32.9 ms | 32.2 ms |
| 4 | frame | 584.5 ms | 557.9 ms |
| | `play links.deliver` | 161.0 ms | 127.0 ms |
| | `physics.sync-broadphase` | 25.9 ms | 17.1 ms |
| | `collect-replicated` | 14.0 ms | 15.2 ms |
| | `Authority::PublishMany` | 91.1 ms | 93.8 ms |

In Play every part moves every tick, so after step 7 the cost left in
`physics.sync-broadphase` is `physics.patch-static` (11.7 ms debug), the
per-row rewrite of each moved record and shape, plus a 4.4 ms kinematic grid
rebuild. `collect-replicated` is render-side and the same within noise.

Deliver and `replica.delta` grow because five times as many rows are applied a
tick. Churn bytes and deferred rows are identical before and after, which is
the selection agreeing with the full one.

Attribute deltas: a local release server running `StressScripts` (5,000
instances, each rewriting attributes every tick) with three headless
`--connect` clients, means per tick over the whole run:

| Measure | Before | After |
|---|---|---|
| clients that finished joining | 1 of 3 | 3 of 3 |
| server tick | 18.3 ms | 15.4 ms |
| `Authority::Streaming` | 2.41 ms | 0.46 ms (joins only, 0 once joined) |
| `Authority::RetainStreaming` | 1.96 ms | 0.24 ms |
| bytes a tick, per client | 5.6 KB | 27.4 KB |

Before, the table went as a blob that the clients never finished, so they
received almost no deltas. After, the 27 KB is the link budget spent on poses
and attribute entries. Client attribute hashes match the server's within 40
ticks of the writes stopping and stay equal on every later compared tick.

Changed-row ordering, `just bench suite.engine.replication.bench.changed-rows` (bench preset, 10,000
entities, 3 clients, acknowledgements a few ticks late), `Authority::Publish`:

| Rows changed a tick | Before | After | Bytes before | Bytes after |
|---|---|---|---|---|
| 0 | 36 us | 23 us | 0 | 0 |
| 10 | 391 us | 37 us | 51,683 | 5,124 |
| 100 | 525 us | 137 us | 65,874 | 49,482 |
| 1,000 | 1,114 us | 431 us | 78,203 | 78,212 |
| 5,000 | 6,287 us | 1,902 us | 87,582 | 87,582 |
| 10,000 | 9,530 us | 2,794 us | 88,557 | 88,557 |

With every row changed, heap allocation a publish fell from 2,333 KB to 433 KB.

A local release server running `StressScripts` at 30 ticks a second with three
`loadtest` clients, p50 and p95 summed over the clients:

| Phase | Before | After |
|---|---|---|
| `Authority::Steady`, mean a tick | 6.4 ms | 3.5 to 3.9 ms |
| score | 1.35 / 2.25 ms | 0.38 to 0.56 / 0.61 to 0.65 ms |
| detect | 0.87 / 1.55 ms | 0.39 to 0.53 / 0.67 to 0.75 ms |
| sort | 0.69 / 1.05 ms | 0.30 to 0.37 / 0.50 to 0.56 ms |
| record | 0.66 / 0.96 ms | 0.06 / 0.20 ms |
| attributes | 0.66 / 0.97 ms | 0.27 / 0.38 ms |
| refine | 0.44 / 4.56 ms | 0.11 to 0.28 / 6.0 to 6.3 ms |
| pack | 0.24 / 0.43 ms | 0.10 / 0.19 ms |

## Experiments

Each records profile, hypothesis, candidate, measurement, parity and decision.

1. **Pose entries through the existing per-row offer.** Profile: the generic
   row path. Hypothesis: smaller rows fit five times as many a tick at no CPU
   cost. Candidate: encode each pose row per client inside `offer`.
   Measured: rows sent 2,208 to 10,966, but `Authority::Publish` 10.7 to
   43 ms, all in `DetectRows`: every acknowledged row left the sorted
   unconfirmed set and was inserted again one at a time. Parity: exact.
   Rejected.
2. **Dense dirty set with one merge.** Candidate: survey-built pose rows,
   encoded once, merged into the unconfirmed set. Measured as in the table:
   `Publish` 5.0 ms, `PublishMany` (4 clients) 12.3 ms, `GatherPoses` 0.7 ms
   shared by every authority. Parity: `replication/tests/PoseLane.cpp`
   compares a lane replica and a generic replica of one authority bit for bit
   every tick (small steps, jumps, turns), through slot reuse, and after 30%
   loss and 20% reordering once the world is still. Kept.
3. **Per-subtree interest invalidation.** Profile: churn `Authority::Interest`
   3.70 ms of 7.87 ms `Publish`. Hypothesis: each tick's `Replicate`
   membership change redoes every row. Candidate: as built. Measured 0.53 ms.
   Parity: `scene/tests/Services.cpp` checks the cache against a full
   selection after each change, including subtree withholding. Kept.
4. **Step 5, client apply by slot.** Profile: `replica.delta` (decoding and
   writing poses) is 0.03 to 0.78 ms of a 6 to 7.6 ms deliver; the rest is
   `replica.record-tick` at 6 ms in every scene, half of it
   `physics.sync-broadphase`, and it walks every live transform whatever
   arrived. Hypothesis: writing poses by slot into the snapshot buffer saves
   at most the decode. Candidate considered: record only written rows. It
   needs a written-row list that survives a tick split over several frames
   (world ticks clear change bits in between) and changes the interpolation
   span of a body that starts moving after a hold, so it is not a pure speed
   change. Not built; the cost is per live row, not per pose.
   `collect-replicated` is render-side and does not run in the bench.
   Rejected for now.
5. **Step 6, predicted motion.** Hypothesis: resend only past an
   extrapolation error. In `ReplicationStress` every part reverses each tick,
   so a linear extrapolation is a metre wrong every tick and nothing would be
   suppressed. It also fails the parity rule by construction: the client
   shows an extrapolation, not the received transform. Rejected.

6. **Step 7, kinematic grid.** Profile: `physics.index-static` 2.2 to 2.4 ms
   a tick on every replica in every bench scene, including 200 of 20,000
   moving, because a part that leaves its cells rebuilds the whole static
   grid. Hypothesis: indexing only the movers makes upkeep scale with movers.
   Candidate: as built. Measured as in the tables above. Parity:
   `mono.complexsims/suites/physics/tests/Broadphase.cpp` runs one world with the kinematic grid and
   one forced to rebuild its static grid every tick and requires the same
   pairs every tick for 150 ticks of movers leaving and returning; a ray finds
   a moved wall where it is and not where the static grid last put it, before
   and after it returns. All physics tests pass, `[slow]` included, as do
   scene, game, wormhole, server, script, client, studio and examples. Kept.
7. **Step 7 alternative, refitted tree for movers.** Hypothesis: a dynamic
   BVH (`spatial::DynamicBvh`, octree-equivalent) that refits only the
   affected leaves beats rebuilding the small mover grid. Candidate: the same
   design with the kinematic grid replaced by the tree, synced in place when
   the mover set is unchanged. Measured (bench preset, matched build):
   `engine.physics.bench.anchored-movers` (sync, broadphase and 500 rays over
   20,000 anchored parts) 0.32 to 0.46 ms for 200 moving but 45.7 to 49.2 ms
   for all moving, because a quarter-metre swing escapes the tree's fat
   margin every tick and every leaf is reinserted; replica
   `physics.sync-broadphase` 2.6 ms all moving and 9.9 ms over four clients
   against 1.5 and 6.1 ms for the grid. Parity: the same pair test passes.
   Rejected; the grid is kept. The grid and plain-rebuild rows of the physics
   bench could not be rebuilt while this was written: another change in the
   shared tree (`physics/src/Joints.cpp`) did not compile.
8. **Shared changed rows, drawn order, lazy refinement.** Profile: 10,000
   changed rows and 3 clients spent 2,095 us in sort, 1,926 in record, 1,882
   in detect, 1,279 in attributes, 703 in refine, 505 in score and 417 in
   pack. Hypothesis: the budget carries a few hundred rows, so sorting,
   refining and recording every candidate is wasted. Candidate: as built.
   Measured: sort 666 us, record 82, detect 660, attributes 148, refine 52,
   score 501, pack 71. Parity: five scripted worlds (joins, loss, churn, tight
   budgets) give the same bytes every tick as the previous build, with 0 and 3
   workers, when rows inside a message are compared in one order;
   `replication/tests/ChangedRows.cpp` pins the cost to the changed rows. Kept.
9. **Confirmation by any send.** Profile: 10 changed rows with late
   acknowledgements sent 51,683 bytes, because only an acknowledgement of the
   newest send retired a row and every tick made a newer one. Candidate: the
   64-publication mask. Measured: 5,124 bytes; over 500 lossy ticks 6.9 MB
   became 2.1 MB. Parity: every replica converges to the same values in both
   builds. Kept.
10. **Reused encode buffers.** Profile: 5,231 heap blocks a publish with every
    row changed. Candidate: spare entry arrays, one reserved message, and the
    `Final` byte patched in place (`MarkFinal`) instead of a second encode.
    Measured: 844 blocks, and 666 to 431 us at 1,000 changed rows. Parity: the
    same bytes. Kept.
11. **Server score without the ancestor walk.** Profile: with the phases above
    reduced, score was the largest steady phase, 1.65 to 1.91 ms p50. The hook
    walked every candidate's ancestors, per client, looking for
    `ReplicatedFirst`. Candidate: read once per publish whether that service
    holds anything, and walk only then. Measured, alternating runs: 0.38 to
    0.56 ms p50. Parity: the same rank for the same tree. Kept.

12. **Content revision as the signature.** Profile: ClothBench in Studio Play
    (release, headless), `Authority::Resign::gather` 6.7 ms a tick, all of it
    `scene.EditableMesh` (shown by the new `Authority::Resign::encode` row per
    component). The cloth meshes change every tick, so the revision cache never
    hit and every mesh was encoded whole to be hashed. Hypothesis: a type's
    `ContentRevision` moves whenever its bytes would, so comparing revisions
    finds the same changed rows. Candidate: the revision is the stored hash and
    no row is encoded to sign it; a new store reports every row once. Measured:
    6.7 ms to 0.1 ms. Parity: a row whose revision moved with identical bytes is
    now sent once more; `SetEditableVertexStream` bumps no revision for an
    identical write. All replication, client and studio tests pass. Kept.
13. **Replica creates a structure message's entities in one adoption.**
    Profile: churn bench, `replica.structure` 7.4 ms, nearly all in
    `Store::CreateAt`: a reused index inside the issued range rebuilt the
    directory's free list over every index ever issued (about 24,000), once per
    creation. Candidate: `Store::CreateAt(span)` retires live older generations,
    then adopts the batch with one rebuild; `SparseSet::AdoptAll` takes leading
    births on the one-slot path. Measured: 7.4 ms to 0.3 ms, `play links.deliver`
    14.7 ms to 3.9 to 5.6 ms. Parity: bytes, deferred rows and both pose counts a
    tick are identical; `engine.ecs.replication` compares batch and one-at-a-time
    directories, including what each hands out next. A fast path for a single
    reused index (erase it from a sorted free list) was tried first and did not
    fire: each destroy pushes its index out of order. Refused.
14. **Pose codes encoded on the workers.** Profile: StressPhysics Play (100,000
    moving bodies), `Authority::GatherRows` 4.8 to 5.2 ms, of which about 24 ns
    a row is `EncodePose`. Candidate: `Jobs::For` in 4,096-row ranges; each row
    writes only its own code. Measured (release, headless, machine loaded, two
    interleaved pairs): 4.8 and 5.2 ms to 3.4 and 3.4 ms. The bench runs one
    worker and shows no change. Parity: the bench's bytes, deferred rows and
    poses a tick are identical, `just determinism` passes. Kept.
15. **Drawn rows suppressed by their deform class.** Profile: ClothBench Play
    with the server panel open (release, headless), play links 12.1 to 12.7 ms,
    `Authority::PublishMany` 7.5 to 8.0 ms, `Authority::Streaming` 5.6 to
    6.0 ms: the presenting authority's cloth `EditableMesh`, `Transform` and
    `Bounds` crossed as oversize overlays, 627 KB a tick. A real server draws
    none of them. Candidate: a component may name several suppressing tags;
    `EditableMesh` and `Bounds` are suppressed on the six deform classes,
    `Transform` on those and `CharacterLimb`. `SuppressorCheck` caches the
    answer per table. Measured with `just bench suite.studio.bench.clothplay` (three
    interleaved runs): 627,280 to 4,847 bytes a tick, play links 11.9 to 12.4
    ms to 0.53 to 0.57 ms. Seven tags against one on the replication stress
    bench: identical bytes, `GatherRows` 0.70 to 0.71 ms against 0.64 to 0.67
    ms. Parity: `[studio][playlink]` compares the client's positions bit for
    bit with a non-presenting server's. Kept (`10c5141fe`).
16. **In-place mesh keyed by its last edit.** Profile: after 15, ClothBench
    still sent 4 chunks a tick, the skirt's in-place `EditableMesh` (18.5 KB),
    and the client recaptured the skirt's rest shape from the server's picture
    (mean 0.014, max 0.049 local units from a non-presenting run). Candidate:
    a presenting soft body records the revision its picture wrote and the key
    the mesh held before; `EditableMeshContentKey` returns that key while the
    revision is unchanged, so the drawn picture signs as unchanged. Measured:
    4,847 to 1,337 bytes a tick, equal to the non-presenting server's 1,337,
    play links 0.37 to 0.41 ms. Release Studio, server panel open, three
    interleaved pairs: ClothBench frame 33.4 to 34.5 ms to 19.6 to 21.1 ms,
    play links 12.1 to 12.7 ms to 0.62 to 0.66 ms, client world 6.0 to 6.1 ms
    to 5.9 to 6.0 ms; Cloth frame 3.1 to 3.6 ms to 1.6 to 1.8 ms, play links
    0.87 to 1.04 ms to 0.14 to 0.17 ms. Limit: an author's partial edit made
    while the server presents crosses with the server's picture under it, as
    before. Kept (`4f06f7685`).

## Open

- Refinement's p95 in `StressScripts` is the server's occlusion raycasts,
  6.0 to 6.3 ms over three clients. Their number is bounded by the byte
  budget, so what is left is the cost of one `physics::Raycast`.
- Adding or removing an anchored collider still rebuilds the static grid, so
  `StressChurn` pillars keep `physics.index-static` at about 2.3 ms.
- All-moving scenes pay `physics.patch-static`, the per-row record rewrite.
- `replica.record-tick` walks every live transform each received tick (see
  experiment 4). In StressPhysics Play it is 5.8 ms: about 3 ms of
  `SnapshotBuffer::Record` (an `unordered_map` lookup and a separate ring per
  entity, 100,000 times) and 2.8 ms of `physics.index-dynamic`.
- StressPhysics Play: `Authority::GatherChanged` 3.5 ms (the escaped
  `scene.Transform` runs matched against the signed changed list, serially) and
  `Authority::DetectRows` 4 to 5 ms (100,000 rows merged and offered a tick
  when the budget carries about 10,000).

## Rules

- Each lane step is a protocol change: bump the protocol version and keep the
  generic path for peers that cannot take it.
- Parity is the received transforms, bit for bit, against the generic path.
- Every experiment records profile, hypothesis, candidate, matched-build
  before and after, exact parity and a keep-or-reject decision. A faster
  result is not assumed. Benchmarks run through existing `just` jobs and write
  only under the build directory.
- Measure bytes a tick, `PublishMany` and `collect-replicated` in
  `ReplicationStress`, a few-movers scene and multi-client Play
  (`--play-clients N`).
