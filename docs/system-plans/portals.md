# Cross-world transfer plan

Planar portals are gone: seams, seam physics, seam light, beam shadows, camera
portal routing and the `Portal` component were replaced by wormholes
([`wormholes.md`](wormholes.md)). What is left of the portal work is the
protocol that hands a body from one world's server to another's, which
cross-world wormholes use at the throat centre (`w = 0`), and the image runtime
that carries a far world's pictures (wormhole far cubes).

A saved scene with a `Portal` loads without it: the item and its children are
skipped and the log names it (`game/src/Game.cpp`, tested in
`game/tests/Roundtrip.cpp`). Author a `Wormhole` doorway instead.

## Built

- Transfer protocol Offer, Ready, Commit, Done, Cancel with incarnation fencing
  and `BodyKey` identity (`script/src/PortalTransfer.cpp`,
  `scene/portals/BodyIdentity.hpp`), carrying mouth-local wormhole rider
  state. `PortalTransform` (`scene/portals/PortalTransform.hpp`) is the one
  `destination * source^-1` map the protocol carries.
- Decision journal on the server (`mono.server/src/PortalJournal.cpp`).
- Interest: a server approaches a destination for a player within a sphere
  around a cross-world mouth (`GatherWormholeRoutes`).
- Client prewarm and prediction continuity across a handoff
  (`mono.client/src/ClientPortal.cpp`).
- Cross-world image transport: exchange, capture trees (one level), import,
  readiness (`render/src/portal/PortalImage*`, `PortalExchange`).

## Open work

1. **Fenced handoff.** Add a `Prepared` phase and versioned `PrepareRevision`
   and `SealBaseline` before Commit. `H` names clock domain, step and both
   ticks; source owns `t <= H`, destination `t > H`. The baseline carries
   identity, epoch, transforms, velocities, animation, sleep and contact keys,
   consumed input sequence and a complete component baseline. Deltas name epoch
   and baseline ID; stale tombstones cannot remove a newer incarnation.
2. **Decision journal recovery.** Recovery freezes the body until the outcome
   is known and the destination activates exactly once.
3. **Exact-once input.** Bounded ordered per-tick input segments with a
   consumed-through acknowledgement and reject-through fence.
4. **Render readiness per client**, never delaying server transfer.
5. **A product-server cross-world walk test.** The planar one was deleted with
   the seam physics; a port to a doorway stopped the character short of the
   mouth (likely the doorway frame below the opening), so it needs the frame
   fix before it can land.

## Acceptance

Cross-world wormhole riders pass the fences above at 30, 60, 144 and 240 FPS;
0, 50, 150 and 300 ms RTT; 0 and 30 ms jitter; 0, 1 and 5 percent loss plus
duplicate and reorder, in threaded and process-separated worlds.
