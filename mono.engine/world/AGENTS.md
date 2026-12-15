# world - module invariants

L4. Universe and worlds, above storage and below everything that draws.

## The Universe hands out identifiers, never stores

`ecs/AGENTS.md` says this layer "hands out identifiers, never stores, and
`Store` is the type it is refusing to hand out". That is the rule this module
exists to enforce.

There is no `Universe::Get(WorldId) -> Store &`. Reaching a world's storage is
`Enter`, which runs a body against the store **on the driver thread, while
nothing is ticking**, and takes the reference away again when it returns. A
long-lived `Store &` is what makes thread-per-world and process-per-world
different things; a scoped one does not.

The day a world lives in another process, `Enter` on it is a request rather
than a call. Nothing above this line has to change for that, because nothing
above this line ever held the store.

## A world names another world only through the bus

Everything crossing goes through a bus - MessagingService, MemoryStore,
DataStore, Teleport, Channel - so routing is hub-and-spoke rather than a mesh,
ordering is decided in one place, and there is no type in this module that pairs
a world with an entity.

`v02v03.md` §2.7 has the reasoning. The short version: the cross-world entity
reference is the type that would have broken "nothing crossing a world boundary
is a pointer", and it does not exist. **A destination is a `core::Name`, and that
is the whole of what a world may know about another one** - Teleport and Channel
carry one, and neither can be turned into a handle by anybody holding it.

## A channel is `(world, channel)`, and both halves are enforced

`Postbox::SendTo` addresses a **named channel on a named world**, and the
receiving world opens the channel first. Three rules a reviewer should hold to:

- **The channel is what keeps two subsystems apart.** v0.15's cut was one
  unnamed pipe per pair of worlds, so a match controller and a chat relay talking
  between the same two worlds each heard the other's traffic and had to tell it
  apart by inspecting the payload. A channel nobody opened is `NoSuchChannel`
  rather than a delivery, which is the same distinction the bus can enforce.
- **Every failure is a `BusStatus` and none is a silent drop.** `SendTo` always
  asks for a reply, so there is always a carrier: `NoSuchWorld`, `NoSuchChannel`,
  `WorldNotReady`, `Overflow`, or no ticket at all when the world is over budget.
  `Bus.hpp` carries the table. Delivery is at-most-once and nothing retries -
  only the sender knows whether re-sending is correct.
- **The queue is bounded and the bound is observable.**
  `UniverseSettings::ChannelQueueLimit` caps how many channel deliveries one
  world may have queued for it in one barrier, and the senders past it are told
  `Overflow`. An unbounded queue between two worlds is a memory leak with extra
  steps; a silently bounded one is a game that works until the day it is busy.
- **The table is bounded too, and by an authority rather than by the world.**
  `UniverseSettings::ChannelsPerWorld` caps how many channels one world may
  *hold*, and an open past it is `TooManyChannels`. The queue bound is a rate and
  this one is a total: a world opening a distinct channel every tick leaves an
  entry behind each time, and every entry is live universe state a snapshot
  carries. It is the router's count and not the world's, which is why
  `Postbox::OpenChannel` hands back a ticket where `CloseChannel` and the two
  `Messaging` equivalents hand back a boolean - a world cannot answer a total it
  does not hold, so the barrier answers and the reply carries it. **Closing an
  idle channel on the world's behalf is a different feature and is deliberately
  not here:** a channel that goes away while somebody still holds its signal is
  a failure the opener never asked for, and this refusal is one it did.

## Barrier order is the sender's *name*, never its `Name::Id()`

The barrier applies traffic in `(From.Text(), Sequence)` order, and both halves
are recorded in the envelope. Neither depends on scheduler timing, on which
worker claimed a world, or on the order the registry happened to be walked in.

**`Name::Id()` is not a substitute and the router used it until v0.17.** An id is
handed out in interning order, so it depends on which world was named first *in
this process*: a universe restored from a snapshot interns in file order where
the run that wrote it interned in creation order, and the same two envelopes then
apply in the opposite order. `BusRouter::SortedKeys` had already been given this
exact argument for the snapshot codec - the barrier's sort simply had not been.

The cost is a string compare where there was an integer one, over a range that is
already nearly sorted because each world's outbox is ordered by construction.

## Worlds are the batch

Ticking the local worlds is one `Jobs::For` over them, not a thread per world.
So:

- **A world tick must not block.** It occupies a pool worker; blocking one
  stalls every other world in the host. Bus calls return a `Ticket` and the
  reply lands next tick. There is no synchronous path from inside a tick.
- **A world is bound to a different thread most ticks**, because whichever
  worker claims it runs it. That is why `Store::Owner` is atomic.
- **`EachParallel` inside a world tick runs inline**, because the pool is
  already claimed. That changes timing and not results - see
  `parallel/AGENTS.md`.

## Three rates per world, and only one of them is a tick

`WorldSettings` carries `TickRate`, `PhysicsTickRate` and `ReplicationTickRate`.
They are three separate numbers because they are paid for separately: the tick
is what scripts, signals and character input run at, the physics rate is what
the solver costs, and the replication rate is what the wire costs. Zero on
either of the last two means "follow the tick", which is what every world in
this repository is.

Only the first is this module's own machinery. `physics::PhysicsClock` owns the
second - `physics` sits at L8 and cannot be named from here, so whatever built
the world pushes the number down. Refuse a change that adds a `physics` edge to
this module to shorten that path.

The third is here, and two things about it are load-bearing:

- **It is charged in simulated seconds, never wall ones.** A world suspended for
  an hour owes no snapshots for it, and a world at its 2 Hz idle rate publishes
  at most twice a second however loudly it was asked for twenty. A wall clock
  would make what a client receives a function of how busy the host was.
- **`World::Tick` holds the change bits across the ticks between two published
  ones.** They are the delta source, so clearing them on a tick nobody published
  is how a property written on that tick reaches no client. A world with no
  replication rate clears every tick exactly as it always did, so the hold costs
  it one branch.

Asking is what consumes: `Universe::TakeReplicationTick` answers once per
published tick and then answers `false`. A host that asks twice in a frame
publishes once.

## `Reconfigure` changes every setting except the one that identifies a world

`Universe::SettingsOf` was read-only until v0.17 and `Universe::Reconfigure` is
the setter that arrived with the studio's world panel. Three rules hold it
together, and each of them is a bug that would compile:

- **The name is ignored.** The registry is keyed on it, `Find` is what
  everything crossing a boundary uses, and a world whose settings say one thing
  while the registry says another is reachable under a name nobody can read off
  it. Renaming is the registry's operation. Refuse a `Reconfigure` that writes
  `Settings_.Name`.
- **The timestep is not rebuilt.** `World::Owed` calls `SetRate` from the
  settings on every frame already, so a new rate is in force next frame with the
  accumulator intact. Re-seeding it throws away the simulated time the world has
  been charged for, which is a world that skips forward whenever an author
  touches a slider. `physics::SetPhysicsTickRate` keeps its accumulator for the
  same reason.
- **`PhysicsTickRate` is stored here and applied elsewhere.** The section above
  says why this module may not name `physics`; the consequence is that a caller
  changing the number must push it into the store itself. A change that reaches
  the panel and not the clock reads as the setting doing nothing.

It applies at once rather than queueing to the barrier, because it moves no
world in the list - the same ground `SetRenderingProfile` stands on. Refuse a
`Reconfigure` that grows into a structural change without moving to the queue
`Create` and `Destroy` use.

## A world is placed once, and placed again only when its host dies

`DecidePlacement` (`Placement.hpp`) picks the host and `Driver::PlaceWorlds`
applies the answer. Lifetime and placement are separate questions: a suspended
world keeps its host. Rules to hold to:

- **The decision is pure.** It sees `PlacementHost` rows and returns a name. A
  clock, a socket or a process in there cannot be tested and will differ between
  callers. Ties end on the host's name, so two drivers with the same facts agree.
- **Only a world without a host is placed.** Nothing moves a running world to
  even out load, because the move is a rollback to its checkpoint for everybody
  in it.
- **A host that dies is a fact about the link, not a guess.** The supervisor
  reports the loss, the driver marks the world's placement open, and the same
  call that placed it the first time places it again.
- **Losses are counted against the world.** `LossLimit` hosts lost in a row
  without `SETTLED_SECONDS` on any of them holds the world down, because the
  next host would go the same way. A world that has just lost a host prefers an
  empty one for the same reason. A host lost before it was told to run the world
  counts for nothing: the neighbour it was building may be what killed it.
- **A checkpoint gets one try.** It counts once a host was told to restore it. A
  world that then loses its host before it settles is built from the game, not
  from the copy that may be what is wrong.
- **The driver never waits for a host inside a tick.** Traffic for a world that
  is between hosts is dropped and counted in `DeliveriesDropped`. The bus is
  at-most-once and the checkpoint never held those messages, so keeping them
  would replay a sender's past into a world that has gone back in time.

## A shard is an ordinary world, and only a driver's Begin makes it tick

`Driver::Distribute` runs one world as several: `Town`, `Town~1` and so on. The
driver keeps the only `CellTable` that counts. Each Begin names every shard a
host runs, with a grant number that is never used twice and the table revision.
`TickExchangeHost` refuses the whole Begin when either is not the one it holds,
when it has no table for it, or when a shard it runs is missing.

- A shard is opened by its first Begin and not by its grant, because only then is
  it known what it owns.
- A host loses a shard only by losing its link. What was still queued on a closed
  link is dropped unread.
- Every shard answers with a digest of what it loaded. One that differs is closed,
  because the same handle would name two things.
- While one shard has no host, the others go on ticking.
- A group's coordinate is a number and says nothing about where it is, so a split
  never reads it. `CellTable::PlaceGroups` gives each group the shard its centre is
  in before the table is handed out. Ask with the world's `CellSpace`, which also
  answers for a group made since.

## A checkpoint is opaque, whole and bounded

`Universe::SaveWorld` writes one world and `Universe::LoadWorld` reads it. The
link carries it in pieces of `CHECKPOINT_PIECE_BYTES`, one a tick, so the tick
traffic behind it is not held up. `CheckpointAssembly` hands over a complete copy
or nothing: the copy a driver holds is replaced only when the next one is whole.

A restored world starts with empty mailboxes. What it had posted when it was
copied has been applied since, and the buses live on the driver and did not go
back in time.

What is not in it: script state (scripts start again from their first line),
physics caches, and anything on the host's own disk. A resource that must not
come back on another host is ended when the world is restored, as
`script::AbandonPortalTransfers` does for transfers the old host had open.

## A spill belongs to one run of one world

`CellSpill` holds cells that left the world while it runs, in a directory this
process made and holds a lock in. It is not a save: no other run reads it, it is
deleted when the world closes, and a start deletes one a crash left.

**`Put` never loses bytes.** They stay in memory until the file is complete, and
a full or failing disk hands them back through `Failed` or a null answer, so the
caller puts the cell back in the world.

**Only a leftover it can prove is deleted.** The name, the lock file, a lock
nobody holds, and nothing inside but what a spill writes. A path from a game, a
world file or a script never reaches this class.

A checkpoint does hold what was spilled: the bytes are read back when the world
is written, because another host cannot open this one's disk.

## A group region is a cell off the grid

`GroupCell(number)` has a coordinate no grid position has, so every list, name
and file that goes by a coordinate takes it as it is. Only its place is special:
`CellSpace::OwnerOf` and `CellSpace::BoundsOf` know it and `CellGrid` does not.
A world that divides its cells between hosts asks `OwnerOf` for the cell and
divides a group by where its middle is, never by its coordinate.

## Two kinds of failure, and they are not the same

| | Caught | Blast radius |
|---|---|---|
| **Soft** - a system throws, a script errors, a budget overruns | at the world-tick boundary | one world, marked `Faulted` |
| **Hard** - `abort()`, segfault, OOM | not caught | the whole host |

Do not blur them. Catching `SIGSEGV` and continuing means continuing with a heap
that may be corrupt, which makes the *neighbours* suspect too. A world that
cannot tolerate a neighbour's hard fault declares `Isolation::Dedicated` and
gets a host of its own.

## The barrier is where everything happens

Only the world ticks run in parallel. Creating a world, destroying one,
suspending one, applying bus traffic, firing deferred signals - all of it
happens on the driver thread with nothing else running. That is one place to
reason about, and it is why the control queue exists rather than
`CreateWorld` mutating the world list from wherever it was called.

## Determinism is same-binary

Two runs of the same executable on the same machine reach the same state.
Cross-machine agreement is **not** promised and must not be claimed: floating
point differs between compilers and chips.

What that buys: exact crash recovery, a working parallel-equals-serial test, and
reproducible bugs. What it costs: no simulation system may read wall-clock time,
a thread id, a pointer address, or iterate an unordered container.
