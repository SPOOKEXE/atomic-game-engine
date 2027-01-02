# mono.server - module invariants

The server program: a `server`-tier library and a thin main. It hosts worlds, publishes them to clients, serves their
content and answers an MCP control surface. `Server.hpp` explains each field. Anything reusable belongs in `mono.engine`.

## No renderer and no client code

- No `client`-tier module may be on the link line. `effects`, `gui` and `graph` are `shared` and are fine: a server must
  hold what it replicates. The test is whether a machine with no graphics stack could produce the value and mean it.
- `just check-server-is-headless` proves it. A `shaders/` folder in the staged `server/` directory is the visible symptom
  of a link-line mistake. `just test-architecture` checks the graph.
- If something is needed on both sides, make it a `shared` engine module. Do not use `ALLOW_TIER_ESCAPE`.
- Do not declare a component here that means what a `scene` component already means. Nothing checks this. Only
  `server.Chatter` and `server.Heard` belong to this program, and they exist to put traffic on a bus.

## The tick

- The delta is `1 / TickRate`, computed once. A measured delta makes a recorded run impossible to replay.
- An overrun is counted. The loop does not run extra ticks to catch up, and drops missed ones past four budgets.
- Pace against an absolute schedule (`nextTickAt += budget`). Sleeping for "budget minus spent" adds up its own overshoot
  and drifts slow.
- The world counts its own ticks. The loop reads them through `ticksSoFar`, which stays monotonic when a remote host
  restarts. Do not add a second count.
- `Components::Seal()` runs after `Initialise` and before `Run`. Registration order fixes component ids, ids fix
  iteration order, and iteration order fixes the order floats are summed.
- The signal handler stores one atomic and does nothing else.

## Outside the tick

- The control surface, Discord, the content service, the datastore flush and the observation files are pumped between
  ticks. Whether somebody is connected or fetching must not change a recorded run. `just determinism` and
  `just replay-check` catch a mistake.
- A replay serves no clients, suspends no worlds and sends no checkpoints: each depends on something that is not in the
  recording.
- The content relay is pumped after `Publish`, so downloads only get link budget the world left.

## Publishing to clients

The hooks (`SetPriority`, `SetPriorityRefinement`, `SetPreface`, `SetOwnership`, `SetInterestBatch`) are installed here
because `replication` may not link `scene`. The rules live in `scene`; this is plumbing.

- `Publishing` is the borrowed store, set for one publish and null otherwise. `PositionOf` returning false outside it is
  the contract. Never call `Universe::Enter` inside a hook: it runs per candidate per client.
- Hooks run on several threads above `ParallelClientThreshold`. They read only what the surveys prepared.
- `REPLICATED_FIRST` must stay above the `0..1` range of `DistancePriority`, and the refinement must pass it through.
- In one tick: receive, refresh viewpoints, apply what clients own, survey visibility and cells, publish, then apply
  inputs. Publishing before applying owned state sends a client its own echo one tick late.
- A tick that does not publish must still call `Flush`. Acknowledgements that never leave stall the far side.
- `resolve-attachments` runs in `PostSimulation` here and in `PreSimulation` on a client. The other way round, the server
  publishes last tick's transforms.

## Players and input

- Input is intent. The client sends direction, jump and its possession revision; a stale revision is refused. It never
  sends a position or a hit result, and shots are cast against the server's current state with no lag compensation.
- Two limits can turn a player away: `Options::MaximumClients` when it asks for a player and `Players.MaxPlayers` in the
  world. Keep the warning on the second, or somebody sits connected to a world they can never enter.
- `AdmitFresh` numbers a player by the key its client proved (`game::UserIdOf`). Games save under that number, so never
  give two live players the same one. Somebody back on a new connection waits in `Returning` until the old one is
  settled.
- The transport holds `MaximumClients + MaximumViewers`. A viewer is a client with no player, looking in through a
  wormhole in another world, and must never take a player's place.
- A client that says `Approach` first is sent what is near the wormholes to other worlds and no more: `ViewerRegion` in a
  world that does not stream, `CellInterest` in one that does. Once it has a player it is sent everything on the same
  connection.

## Transport

The server chooses with `--transport quic|datagram|both` and the client has no matching flag. One UDP port carries both.
The refusal and the fallback are `replication`'s. QUIC needs an identity, so without `--identity-key` the server draws an
ephemeral one and logs it.

## Content

- `Initialise` builds worlds, then listens, announces, opens the store and starts the relay. `BeginServingContent` takes
  collision shapes and root motion from the store before it gives the store and manifest away, and pushes them into
  worlds already built.
- `demoassets/` names come from the server's own files on every simulated world, with or without a store
  ([guide](../docs/engine/DEMO_ASSETS.md)). It never sends them to a client.
- `server.content-mode` is `relay` by default, which hands out no endpoint. `redirect` gives clients origins and a grant.
- `ContentRelay` limits each client on the server's side, because a limit in the client is one a hostile client does not
  run. Its counters stay apart: refused, rate-limited and full are different incidents.

## Reports and control

- Read metrics with `Metrics::Snapshot()` and never `Drain()`. Draining would make the interval report and the shutdown
  report take each other's numbers.
- `just stress` reads the `tick ms` log line. Keep its form.
- Control tools are registered as hooks in `ControlHooks.cpp`. `engine_info` here is this program's own row, so do not
  also add the shared one. `host_link` and `host_players` fail with a message when the server is not listening.
- `--graph` and the control tool `frame_statistics` share `FrameProfiler`. Only the driver reads its keys: a child host
  has the same terminal. Reports cover this process alone.
- `followUpdates` in `Server::Run` is the only place that switches `core::DeltaProfile`. A new reader of it adds its
  wish there: one that switched it off for itself would take it from the others.

## Hosts in other processes

- A listening process serves one world, whatever `--worlds-per-host` says, so one authority owns one port. Children get
  port 0 and report the real one in the `host-ready` line. `--host` with `--remote-world` is refused.
- `--accept-hosts` and `--join` need a `--host-key`. No byte from a host is read before its proof; see
  [`orchestration`](../mono.engine/orchestration/AGENTS.md).
- Version and `ContentIdentity` must match. Content stores are not compared, so an asset missing on one machine is
  missing in its world.
- The driver sets tick rates, the wall clock and the checkpoint interval. Names starting `host.` are the driver's.
- A host exits when its driver goes, and a service manager restarts it.
- A coordinated tick costs several round trips, so keep a fleet on one local network.

When a host dies, its worlds return elsewhere from the last checkpoint
([`world`](../mono.engine/world/AGENTS.md) has placement). The game has to know that:

- Scripts run again from their first line on a restored world and must look for what is already there.
- Everything since the checkpoint is gone. A body that left through a portal in that time exists in both worlds. One that
  went from shard to shard of a split world does not: the driver's transfer log puts the shard right.
- The portal journal is under that host's own `--datastore-root`, so a transfer open on the dead host is ended and not
  resumed.

## Split worlds

`--split-world` runs one world as several shards ([guide](../docs/engine/SPLIT_WORLDS.md)).

- A server that listens serves one shard, so with `--listen` every shard but the home shard is a `--remote-world`.
- The home shard makes every character (`scene/streaming/ShardBirths.hpp`). While a player is there for one, the shard that
  serves their client keeps it and sends it nothing: ask `scene::IsBeingBorn` before you let a client go.
- A host that got no Begin for two seconds drops its clients: the world may be running elsewhere.
- `ServerCrossings.cpp` lets a player's client follow them to another shard, as `game/ShardFollow.hpp` draws it. The border
  holds a player until their client is ready there. Ask `scene::IsHere`, never `Alive`, whether a player is in this shard.
- `shard_status` and `shard_move_cell` are in `ControlShards.cpp`. `ServerShards.cpp` has the checks at start.
- `--shard-budget` lets the driver move cells by itself. Without it no shard measures its cells.
- `--record` goes to one host and holds its shard. `--replay` runs that alone and without `--split-world`.
- Scripts and clients read the world's name, never a shard's. `Server::ServerInstanceOf` is the place that says so.

## Shutdown order

Recording written, host link, discovery, `Replication`, `Socket`, control hooks, script runtimes, `Driver_`,
`Jobs::Stop()`. Each step uses something the next one destroys.

## Checking a change

Suites are `server.*`. Run `just determinism` and `just replay-check` after any change to the loop, and
`just check-server-is-headless` after any change to a link line.
