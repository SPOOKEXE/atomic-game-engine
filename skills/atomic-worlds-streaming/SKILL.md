---
name: atomic-worlds-streaming
description: Worlds, wormholes and streaming in the Atomic engine - cross-world messages, doorways between places or servers, streaming cells and regions, origin shifting, split worlds. Use when a game has many places, portals or a very large map.
---

# Worlds, wormholes and streaming

A world is a simulation of its own. Worlds share nothing but messages sent by name,
and each can run on its own thread or server.

## Capabilities

### Worlds

| You want | Use | Facts |
|---|---|---|
| Several worlds | `client --worlds N`, `server --world NAME`, a saved game, Studio | Client names are `client.world`, `client.world.1`. No script creates a world. A script reads its own name in `game.JobId`. |
| Settings of one world | `Workspace` | `Gravity` (m/s²), `FallenPartsDestroyHeight`, `RainExposureExtent`, `SurfaceBounces` (mirror depth, 0 automatic), `MaxSurfaces` (panes drawn, 0 none), `Terrain`, `CurrentCamera`. |
| A message to one world | `CrossWorldService:OpenChannel(name)`, `SendAsync(world, name, message)`, `CloseChannel` | Handler gets `(message, fromWorld)`. Status: `Ok`, `NoSuchWorld`, `NoSuchChannel`, `WorldNotReady`, `Overflow`. |
| A message to all who listen | `MessagingService:PublishAsync`, `SubscribeAsync` | No addressee. |
| Shared data | `MemoryStoreService`, `DataStoreService` | See `atomic-multiplayer`, also for `TeleportService`, which moves players. |

A channel opens at the next barrier, so wait a tick before the first send. Delivery is at
most once and nothing retries. By default a world sends 64 bus calls a tick, holds 256
channels and queues 256 messages a barrier; over the send budget the call raises.

### Wormholes

A `Wormhole` is one mouth. `Destination` names the other; the mouth that names it gives the
throat its shape. A pair is also the engine's portal: there is no flat `Portal` class.

| `Shape` (`Enum.WormholeShape`) | `Size` (Z is the way through) | Look |
|---|---|---|
| `Sphere` | X radius | A lens ball, enter from any side. Cheapest to draw. |
| `Disc` | X radius, Z rim rounding | Round doorway. |
| `Box` | half extents | Square doorway; thick ones are solids you walk into. |
| `Prism` | X half side of a triangle, Z half depth | Triangle doorway. |
| `Torus` | X ring radius, Y tube radius | A ring; the hole stays ordinary space. |
| `Cylinder` | X radius, Z half height | Round solid. |

| Property | What it does |
|---|---|
| `Depth` | Half length of the throat, 1 mm to 10. Long is a tunnel, 0.001 reads as a flat door. |
| `Squash` | Throat cross-section at the middle, 0.25 to 3: below 1 pinches, above bulges. |
| `Softness` | How soft the rim bends light. Capped by `Depth`. |
| `LensRadius` | Sphere that bends light; 0 is 1.5 times the shape's bounds. |
| `Enabled` | Removes the pair. All of these can be animated. |

- A thin mouth with tiny `Depth` and `Softness`, `Squash` 1 and both ends in one world is
  drawn as a plain hole (flat doorway). Anything else bends light: a bent mouth.
- Physics bodies and characters go through any shape, keeping speed. Riders do not touch each
  other inside a throat. The frame round a doorway is your own parts.
- A room bigger inside than out: put the far mouth in a large room elsewhere.
- Lights and shadows do not cross. A mouth gives the near side an ambient glow of the far side.
- At most 16 pairs per world snapshot; the renderer draws the 4 nearest live.
- Queries: `workspace:GetWormholeArm(origin, direction)` follows a line through a mouth
  (`EntryDistance`, `Exits`, `ExitPosition`, `ExitDirection`, `ExitWorld`). Also
  `workspace:RaycastThroughPortals`.

**To another world or server.** Set `DestinationWorld` to the other world's name, and make
`Destination` a second local `Wormhole` standing where the far mouth is. Each world builds
its own half this way. Use one coordinate frame (`--view-spacing 0` in one client). The
body or player changes owner at the middle of the throat; turning back before it cancels.
A pair whose two mouths both name a world is refused. A flat doorway shows the world behind
it; a bent mouth between servers is black unless they run with `--presentation-program` and
the client's path.

### Streaming

Set `WorldStreamingService.Enabled`. The server keeps everything and sends each player the
cells near them.

| You want | Use | Facts |
|---|---|---|
| Cell size and ranges | `CellSize` (256), `NearRange` (96), `StreamingRange` (512), `LeaveRange` (640), `AudioRange` (128) | Metres; defaults in brackets. Changing `CellSize` needs a new bake. |
| Loading pace and memory | `ActivationsPerTick` (4), `MaxActiveCells` (4096), `MemoryBudget` and `StagingBudget` (MiB), `GraceSeconds` (5), `LookaheadSeconds` (1.5) | `BudgetPressureChanged` fires when over. |
| A subtree's place | `StreamingMode` on a `Model` or `Folder`: `Automatic`, `AlwaysLoaded`, `Children` | `Automatic` belongs to the cell of its pivot. |
| Settings of one cell | `StreamingCell`: `Policy` (`Streamed`, `AlwaysLoaded`, `PresentationOnly`), `Simulation`, `PriorityBias`, `Placeholder`, `FarPlaceholder`, `Bundle` | A `PresentationOnly` baked cell can be built by clients. |
| What happens with nobody near | `Simulation`, `SimulationRange` (128) | `Automatic`, `AlwaysSimulate`, `SuspendWhenEmpty`, `UnloadWhenEmpty`, `OfflineAdvance` (`CellResumed` gives the seconds slept). |
| Your own volume | `StreamingRegion`: `Shape` `Box` or `Ball`, `Load`, `Group`, `Simulate`, `EntryMargin`, `Enabled` | `Group` makes it a cell of its own; a player cannot walk in before it is all there. |
| When a region loads | `Load`: `Always`, `Range`, `Inside`, `Manual` with `LoadRegion`/`UnloadRegion(region, player?)`, `Loaded` | 16 manual grants per player. |
| Keep something running | `KeepLoaded(centre, radius or size)` | Returns a region; destroy it to end. Server only. 256 regions per world. |
| Preload before a teleport | `RequestRegion(centre, size, seconds, {Player, Priority, Purpose})`, `ReleaseRegion(lease)` | `Priority`: `gameplay`, `travel`, `speculative`. |
| Ask | `GetCellName`, `GetCellsInRegion`, `GetCellInfo`, `GetRegions`, `GetRegionAt` (groups only), `IsRegionReady`, `GetStreamingStatistics` | |
| Events | `CellActivated`, `CellDeactivated`, `CellSuspended`, `CellResumed`, `CellFailed`, `RegionReady`, `RegionLeaving`, `PlayerEnteredRegion`, `PlayerLeftRegion` | |

**Far distances.** `OriginDistance` moves the world's origin to its players
(`OriginMoved(shift)`). A world with a `TerrainPlanet` does it from 2,048 m on by itself. Save and send `ToAbsolute(v)` tables, and turn them back with
`FromAbsolute`; a stored `Vector3` goes stale.

### One world over several processes

`server --split-world Town=x:0` cuts a streamed saved game on a cell boundary into shards
`Town`, `Town~1`. More hosts join with `--accept-hosts`, `--join`, `--host`, `--host-key`
(64 hex characters) and `--remote-world`; `--worlds-per-host` sets how many a host takes,
`--shard-budget` moves busy cells by itself. A world whose origin moves, or with a movable
joint over a cut, is refused. See [SPLIT_WORLDS.md](../../docs/engine/SPLIT_WORLDS.md).

The `world` module (`mono.engine/world`) is the universe: buses, placement, checkpoints and
shards. The `orchestration` module is only the sealed TCP join of a host to a driver. A dead
host's worlds come back from a checkpoint: scripts start again and must find what exists.

## Rules that catch mistakes

- In a far cell an instance is `nil` on a client. Use `CollectionService` added signals.
- `StreamingCell` instances are made when a saved world is opened or in Studio. A server
  run from a script file had none, so `GetCellInfo` answered nil.
- A region gets its number from the server; `KeepLoaded` does it at once.
- Scene scripts in the client show the world they simulate, so nothing streams there.
- In a split world, what another shard owns is read-only: send it a `MessagingService` message.

## Examples

- [WorldMessages.luau](examples/WorldMessages.luau): channels and every send status.
- [Doorway.server.luau](examples/Doorway.server.luau): a flat doorway carries a ball.
- [StreamedCells.server.luau](examples/StreamedCells.server.luau): regions, leases, absolute places.

## Read next

- Demos, one world: `WormholeDoors`, `WormholeBalls` (every shape), `WormholeBreath` (animated
  throat), `WormholeFlythrough` (long throat), `WormholeLab` (lens), `WormholeLight` (traced
  light through doorways), `Portals-1-world`, `NonEuclidean`, `Tunnels`, `Oasis` (a doorway and a
  ball with plants and sea behind them), `Particles` (snow and sparks seen through doorways).
- Demos, between worlds: `WormholeWorlds`, `WormholeLoop`, `WormholeHub` (4 worlds),
  `WormholeLightWorlds`, `CrossWorldSeam`, `ImmersivePortals`. Streaming: `StreamedTown`.
- Source: `scene/portals/Wormhole.hpp`, the `wormhole` module (march and lens maths),
  `scene/streaming`, `mono.server/AGENTS.md`.
- [WORLD_STREAMING.md](../../docs/engine/WORLD_STREAMING.md): cells, bundles, regions and what rests when nobody is near.
- [WORMHOLES.md](../../docs/engine/WORMHOLES.md): mouths, light, bodies that cross, and doors to other worlds.
