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
- A product-server walk through a square cross-world doorway and back
  (`mono.server/tests/WormholeWalk.cpp`).
- Cross-world image transport: exchange, capture trees (one level), import,
  readiness (`render/src/portal/PortalImage*`, `PortalExchange`).
- Fenced handoff. Stages Preparing, Prepared, Committing, Committed with a
  versioned fence (`PortalTransferFence`: topology revision, authority epoch,
  `PrepareRevision`, `BaselineId`, baseline hash, and `H` naming the clock
  domain and both ticks). The source owns the body through `H` and seals it
  there (`SealBaseline`); the destination owns it after. The baseline is the
  complete component copy of the body: identity, transforms, velocities,
  animation rows, the sleep flag, the consumed input tick and, for a throat
  rider, its mouth-local carry. A rider is parked out of physics, so it has no
  contacts to carry. Each arrival bumps the body's identity generation, so a
  stale record of an earlier incarnation cannot name it.
- Decision journal recovery. A restored decision freezes its body and replays
  the journalled baseline, never a new capture. A destination that already
  committed it answers Done and the frozen copy is retired; one that did not
  completes it or refuses it, and a refusal unfreezes the body. A replay from a
  retired or earlier incarnation is answered (Done or refused) and cannot
  retire the current incarnation.
- Exact-once input. Forwarded rows are ordered, bounded per message and
  acknowledged through the consumed sequence (`MoveAck`). New rows go out once,
  unacknowledged rows are resent every few ticks, and rows that arrive before
  Commit wait for it so the baseline decides which are skipped. The source is
  frozen for input from the capture of `H`. After native input starts, late
  forwarded rows from before its first tick still count for one second; that
  second is the reject-through fence. The forwarded queue holds four seconds
  and the native queue one second of 240 Hz input.
- Render readiness per client. A client proceeds once it has joined the
  destination; its presentation and successor eye never hold the source body
  sealed. The retained image stays selected until the destination's sealed
  readiness fence (`mono.client/src/PortalReadiness.hpp`).

## Acceptance

Cross-world wormhole riders pass the fences above at 30, 60, 144 and 240 FPS;
0, 50, 150 and 300 ms RTT; 0 and 30 ms jitter; 0, 1 and 5 percent loss, each
with and without duplicate and reorder, in threaded and process-separated
worlds. `mono.engine/script/tests/WormholeTransfer.cpp`:

| Case | Cells | Result |
|---|--:|---|
| Ball rider, inline and threaded worlds: one live copy per tick, sealed `w` continued, exit velocity kept | 384 | Pass |
| Walking player, inline and threaded: every input tick applied exactly once across both worlds | 384 | Pass |
| Ball rider into a far world in a separate process over an impaired host link | 192 | Pass |
| Source restart before and after commit, and with a newer incarnation first | 3 | Pass |

Also passing: the product-server walk through a doorway and back at all four
rates over datagram and QUIC (`mono.server/tests/WormholeWalk.cpp`), the
generic process transfer under the same link matrix
(`mono.engine/script/tests/PortalTransferProcess.cpp`) and the client
successor GPU cases (`mono.client/tests/PortalSession.cpp`).
