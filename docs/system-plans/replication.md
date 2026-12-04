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
  Each client filters it by what it holds and adds it to its unconfirmed set
  in one merge (`OutstandingSet::EmplaceSorted`).
- **Priority and budget.** Pose rows are ordinary candidates, so the host
  score (`mono.server`'s eye-distance falloff), waiting time and the
  starvation deadline order them and `Pack` stops at the byte budget. The
  reachable-row bound counts a pose row without a handle.
- **Per-subtree interest invalidation.** `scene::ClientVisibilityCache`
  reselects a row whose own `Replicate` changed and the subtree of a row with
  children whose parent, name, class or `Replicate` changed. Only a clear that
  dropped a write redoes the whole list.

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

Deliver and `replica.delta` grow because five times as many rows are applied a
tick. Churn bytes and deferred rows are identical before and after, which is
the selection agreeing with the full one.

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

## Open

- **Step 7, kinematic index.** Still demanded by measurement: the replica's
  static index rebuilds every tick in every bench scene
  (`physics.index-static` 2.2 to 2.4 ms, 9.6 ms over four replicas), even with
  200 of 20,000 parts moving, and `StressChurn` rebuilds on every added or
  removed pillar. Needs the pair encoding and `BroadPhase`, `NarrowPhase`,
  `Continuous`, `Characters` and `Query` to accept a third index.
- `replica.record-tick` walks every live transform each received tick (see
  experiment 4).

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
