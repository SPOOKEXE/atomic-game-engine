# world - module invariants

L4, `shared` tier. Universe, worlds, the buses between them, hosts and streaming
cells. Below everything that draws, and below `physics`.

## Reaching a world

- The `Universe` hands out ids and never a store. `Enter` runs a body against the
  store on the driver thread while nothing ticks, and takes the reference back.
  A `Store &` that is kept ends thread-per-world and process-per-world.
- `Install` is how a world that a worker built comes in: the worker owns a whole
  `World`, fills it, and gives it up. Nothing else may put a store in a universe.
- One world names another only through a bus, with a `core::Name`. Worlds share
  nothing else. No type here pairs a world with an entity.
- Creating, destroying and suspending worlds, bus traffic and deferred signals
  all happen at the barrier, on the driver thread. Only ticks run in parallel.
  `Reconfigure` applies at once because it moves no world in the list.

## Ticking

- Worlds are one parallel batch. A tick must not block: it would stall every
  other world. A bus call returns a `Ticket` and its reply comes next tick.
- A world runs on a different thread most ticks, and `EachParallel` inside a tick
  runs inline.
- `TickRate`, `PhysicsTickRate` and `ReplicationTickRate` are separate. Zero on
  the last two follows the tick. This module cannot name `physics`, so whoever
  changes the physics rate also pushes it into the store, or nothing changes.
- The replication rate is charged in simulated seconds, and `World::Tick` holds
  the change bits until a tick is published. Cleared early, a write never reaches
  a client.
- `TakeReplicationTick` answers once for each published tick. Asking uses it up.
- `Reconfigure` never renames (`Rename` does that, for the registry too) and does
  not reset the timestep, which would skip time.

## Buses

- The barrier applies traffic by sender name text, then sequence. Never order by
  `Name::Id()`: it depends on which name this process saw first, so a restored
  universe would apply the same traffic in another order.
- Delivery is at most once and nothing retries. Every failure is a `BusStatus`
  and none is silent.
- A world opens a channel before it receives on it. `ChannelQueueLimit` bounds
  what one barrier may queue for a world and `ChannelsPerWorld` how many it may
  hold. The router counts, so `OpenChannel` returns a ticket. Never close an idle
  channel for a world; its holder did not ask for that.

## Failure

- A system that throws faults one world, which stops as `Faulted`. A crash takes
  the whole host. Do not catch `SIGSEGV`: the heap may be corrupt for the
  neighbours too. A world that cannot bear that asks for `Isolation::Dedicated`.

## Placement and hosts

- `DecidePlacement` is pure: rows in, a name out, ties by host name. No clock,
  socket or process.
- A world is placed once, and again only when the link to its host is lost. No
  move evens out load, because a move rolls everybody back to a checkpoint.
- `LossLimit` hosts lost in a row, none lasting `SETTLED_SECONDS`, holds the world
  down. A loss before the host was told to run it does not count.
- A checkpoint gets one try. If the host is lost again before it settles, the
  world is built from the game.
- The driver never waits for a host inside a tick. Traffic for a world between
  hosts is dropped and counted in `DeliveriesDropped`: kept, it would replay into
  a world that went back in time.

## Shards and cells

- `Driver::Distribute` runs one world as shards `Town`, `Town~1` and so on. The
  driver's `CellTable` is the only one that counts. `TickExchangeHost` refuses a
  whole Begin whose grant or table revision is not the one it holds, or that
  leaves out a shard it runs.
- `ShardTransferLog` says who owns what went from shard to shard, and an entry in it
  is the decision. Both ends hear of it in `Settle`, ahead of the next Begin, so no
  tick runs with a set in two shards or in none. A new run hears of everything past
  its checkpoint before it ticks, and skips by sequence what it has.
- Each run of a shard mints handles from a block no run had before, so a dead run's
  handle never names something else. A world has 127 such runs, and then an error.
- A world whose tick was cancelled finishes it alone when it had said nothing in a
  tick exchange, or only on channels that say `Repeats`. Otherwise it faults, and a
  shard that faults on a live host is stopped for good. So every channel a shard
  opens has to repeat.
- A shard opens at its first Begin, when it is known what it owns. One whose load
  digest differs is closed, because one handle would name two things. The others
  go on without a missing shard.
- A `GroupCell` is off the grid, and its coordinate says nothing about where it
  is. Ask `CellSpace` for the owner and bounds, never `CellGrid`.
  `CellTable::PlaceGroups` places groups by their centre before the table goes
  out.
- `CellMover` gives a cell of a running world to another shard. Its decision is an entry of the transfer log, so a cell
  comes back after a crash as a body does. Never add a second journal.
- `CellBalance` picks a move and `CellMover` makes it. The policy is pure: costs in, one move out. Costs are wall time, so
  only the moves made are repeatable, from a recording.

## Checkpoints and spills

- `CheckpointAssembly` gives a whole copy or nothing. The link carries one
  `CHECKPOINT_PIECE_BYTES` piece a tick, so tick traffic is not held up.
- A restored world has empty mailboxes: what it had posted has been applied.
  Scripts start again, physics caches are gone, and so is anything on the old
  host's disk. End what must not come back, as `script::AbandonPortalTransfers`
  does.
- A `CellSpill` belongs to one run and is not a save. `Put` never loses bytes; on
  a disk fault the caller puts the cell back. A start deletes only a leftover it
  can prove: name, lock file, free lock and known contents. Never give it a path
  that came from a game or a script.
- A checkpoint includes spilled cells, because another host cannot read this
  disk.

## Determinism

Two runs of one binary on one machine agree. Never claim it across machines. No
system reads the wall clock, a thread id or an address, or walks an unordered
container into a result. Check with `just determinism` and `just replay-check`.

A shard replays alone. Its recording holds each tick's exchange deliveries and driver commands beside the envelopes, so
anything new the driver tells a host goes through `Recorder::NoteCommand` too.
The parsers of outside bytes have `just presentation-fuzz` and `just cell-fuzz`. A new message between shards gets a
seed in `mono.engine/game/fuzz/ShardMessages.cpp`, which `just shard-fuzz` runs.
