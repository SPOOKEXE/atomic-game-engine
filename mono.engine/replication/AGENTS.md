# replication - module invariants

L12, `shared` tier. What the server tells a client, and what the client does with it. `net` carries the bytes.

## Boundaries

- The server is authoritative and a client holds a replica. What a client wants goes up as an input and comes back as
  state. A replica may not write to a bus: `world::Postbox` refuses, and nothing here may route around it.
- This module does not link `scene` and holds no `net::Link` in `Authority`. Where an entity is, who owns it, who may see
  it and what a link can carry are handed in by the host: `SetInterest`, `SetOwnership`, `SetPriority`, `SetAllowance`,
  `Rewind::Record`. `Defaults.cpp` names components as strings only.
- Nothing above the session names a wire. `Session` (datagram) and `QuicSession` both stand behind `SessionPort`, both
  are supported, and a change to one is a question about the other. `tests/QuicWire.cpp` runs the datagram cases on QUIC.
- Time is passed in, never read. The tick number is the unit of agreement between the two ends, never wall time.

## Connecting

- The server picks the wire. `ConnectorSettings` has no matching field on purpose: two flags that must agree will
  disagree, and the result is a silent hang. The client tries QUIC, then the datagram wire. A server
  that turns that away is there, so QUIC is asked again (`MAXIMUM_ATTEMPTS` bounds it).
- A fallback replaces the whole session (keys, cookie and port) and is logged with the wire and the reason.
  `Advertised` only moves the first attempt: it is an unauthenticated hint.
- `Listener` admits in this order: drop any non-handshake datagram from a stranger, answer a `Hello` with a cookie and
  store nothing, check the cookie, check `MaximumClients`, ask the game's policy, do the key agreement, take a slot. In
  front of the cookie, the costly agreement is free work for any stranger.
- An identity claim is signed over `SessionPort::Binding` and nothing else. Over anything another connection can
  reproduce, a relay can carry the signature across.
- The server's confirmation tag and its signature prove different things. A relay passes the tag, so a test of the
  signature must run two exchanges, as `tests/Admission.cpp` does. A client with a pinned key refuses, never downgrades.
- A claim that does not verify is dropped before `SetClientPolicy` is asked. A session without keys carries nothing.
- `Standby` is a second connection that is admitted and sent no world, for a client about to go to another host. A world
  that comes before the caller claims anything ends it. What it took over goes on through `Connector::ResumeInputs`.

## Messages

- Every inbound field is hostile in both directions. A malformed message is refused whole and never partly applied. A
  snapshot is unpacked whole (`SnapshotPacking.cpp`, size checked before allocation), then goes into a scratch store
  first, so a corrupt one cannot leave half a world.
- Components cross by name. An `ecs::Entity` crosses as its number, because the replica reproduces the directory. A
  predicted handle (`Store::CreatePredicted`) never crosses: it means nothing in the other process.
- `Store::Promote` does not rewrite a handle stored inside a component. Whatever stores one here must.
- A new `MessageKind` needs the upper bound changed in both `ReadMessage` and `PeekMessageKind`. The compiler does not
  check them, and a missed one drops every message of that kind as malformed.
- Any wire change bumps `PROTOCOL_VERSION`.
- Size messages against `net::Packet::MAXIMUM_MESSAGE_BYTES`. A larger one is refused for ever and looks like a busy
  link. `Delta` and `Structure` messages are split, and each part can be applied alone.
- Rows of one component have different widths. Keep an offset and a length per row, never a stride.
- A row no message can hold goes through `StageOversize` as an overlay blob, and its unconfirmed entry is dropped. Left
  in, the recovery walk offers it every tick for ever.

## Values on the wire

- A component's compact form (`TypeDescriptor::Wire`) exists only on the wire. A quantised value that reaches the
  authority's store makes the server simulate the client's approximation and breaks `just determinism`.
- The join snapshot, the delta and the audit must carry the same value, so each goes through the wire form. Choose
  between the forms through the existing helpers (`WriteValue`, `WriteHeldValue`) and not in a new place.
- A pose that stands still crosses with no loss (`WireFormat::WriteExact`) and one that moves crosses compact.
  `Authority::StandsExact` is the one answer for the snapshot, the delta and the audit of every client.
- A decode is exact on both ends. A hash with a tolerance is not a hash, and the audit hashes decoded values. Do not
  assume that encoding a decoded value gives the same bytes: the rotation codec sometimes does not.

## Which components cross

`Defaults.cpp` decides. A row crosses when the authority decided it, and stays local when the machine looking at the
world decided it (layout results, keyboard focus, cameras).

- `ecs.` and `script.` components are listed by name. `engine.replication.defaults` fails for an `ecs.` component that
  is in neither the list nor the exclusions.
- A component with strings or vectors cannot be signed, because the hash would cover the pointer. Declare it in
  `CannotBeSigned`.
- `src/RowHash.hpp` signs a row. Scramble each word before it joins the hash: a plain multiply step loses two floats that
  flip the same top bit in one tick, and the client never hears of the change.
- Declare a component observed only if every write marks its dirty bit. `Store::EachBatch` gives raw columns and marks
  nothing.
- A component or tag that an entity stops carrying crosses as a removal in the delta.
- World resources reach every client, because interest filters entities. Never replicate the script `SourceCache`: it
  would send server scripts to everybody. `script.Program` is the per-instance row that interest can hide.
- Of `effects.`, only the five authored rows in `EFFECT_COMPONENTS` cross in a delta. The join snapshot carries every
  component, so a replica must register the module: one unknown component in a snapshot fails the join.
- `gui.Label` on an entity with `gui.Entry` is left out of the delta and the audit, because a `TextBox` holds what a
  person is typing. The cost: a script's later write to `TextBox.Text` does not reach a joined client.
- `scene.Transform`, `scene.Bounds` and `scene.EditableMesh` on a `ClothLattice`, `ClothStrand`, `SoftBody`,
  `MeshSoftBody`, `MeshCloth` or `SoftTissue` are left out of the delta and the audit. Only a presenting deform system
  writes them, and every client draws its own. A server never presents, but Studio's Play server does while a panel
  shows it, and its meshes crossed as overlays every tick. A suppressed row still crosses once when its entity appears.
- `SuppressWhenTagged` adds a tag per call and any one suppresses the row. Seven tags on `scene.Transform` cost no more
  than one: the check is made once per table (`SuppressorCheck`).
- Attributes cross per instance as changes against the revision that client holds, never as the whole table per tick.

## Deltas and acknowledgement

- Deltas come from the dirty bits or signatures. Do not add a second record of what changed, or diff two snapshots.
- `Applied` means the last tick the client holds in full: every part of it, with no row for an entity it lacks. An
  incomplete tick is passed over and never waited for, because the next one offers the same values again.
- `Delta::Final` means "that is all of this tick", not "nothing else changed". Values held back by the budget keep their
  unconfirmed entry. Part numbers are positions, because parts arrive twice and out of order.
- Creations, destructions and forgets go on the reliable channel, and values do not. A tick acknowledgement cannot
  repair a lost structural change. A `Structure` message is not gated on its tick and does not count as an applied tick.
- `Settled` is the newest publication whose changes a client holds all of, left-out rows and `Structure` messages
  counted, and the rows of `StreamedComponents` it already had left out. Say it in the final part alone. Too low only
  makes a message late. Too high lets one be heard before the world it names.
- Each datagram of a tick is applied on its own, so rows that are only right together must go in one. A pose and the rows
  that say how to read it are `AuthoritySettings::PoseCompanions`. Such a pair must fit in `ChunkBytes`. Add a component
  there when a place without it is a place in another world's frame.
- What a host sends beside the world goes out with `Listener::SendAfterWorld`, or it overtakes the world on a bad network.
  The client holds it until `Settled` reaches `User::After`. Both ends bound what is held: the server keeps the rest, and
  a client made to hold more closes the connection.
- Everything that ends a wait is listed at `Replica::Await`. A new way for a client to change host or world needs its
  line there and a case in `engine.replication.afterworld`.
- Hand every refused message to `Authority::Unsent`. A delta rebuilds itself, but a snapshot chunk or a `Structure`
  message is built once, so a lost refusal is a client that never finishes joining. QUIC refuses a datagram only at
  `Flush`, so `Listener` reads `SessionPort::DroppedAtFlush` after it.
- A tick is acknowledged whole or not at all, so its size decides whether a lossy link ever answers. `FitTick` cuts it
  while answers are overdue and adds a message for each answer. A re-snapshot is for when that has failed too.
- Over QUIC an `Applied` goes at once as a datagram, and the stream repeats the newest. On the stream alone one lost
  acknowledgement holds back all that follow it.
- An entity that comes into view did not change, so the dirty bits miss it. It is seeded into the unconfirmed set, which
  is also how the audit repairs. Keep that one path.
- A quiet world sends nothing, and that is not a client falling behind. `ResnapshotAfterTicks` counts only ticks whose
  values went out.
- The QUIC handshake names `PROTOCOL_VERSION`, so a client of another version is refused and told so in one round trip.
  Past the handshake each end would drop all the other one says and neither would hear why. The refusal carries what the
  server speaks, and `Connector::Advice` is the line for the player. The datagram wire only drops its hello, so a
  connector refused for its version does not try it.
- An input goes out as an `Input`, which is reliable, and again in the `InputsAgain` of the next ticks, which does not
  wait for a lost one. `Input::Sequence` makes it count once and in order. A tick cannot: two inputs may have the same
  one. `InputRepeats` is the sending half, so a new sender of inputs uses it.
- A joined QUIC client sends once a tick, in `Connector::Advance`, so a host calls that after it submits. One flush
  puts inputs before answers. An answer sent earlier in the tick took the last room of a full window from them, and BBR
  makes the window four packets small every five seconds.
- When the game takes input without applying it, call `HoldConsumedInput` before `ClearInputs`. Otherwise the client
  drops the input from its prediction and is pulled back.
- A child whose parent has not arrived waits in `Waiting_`, because its row will not come again.
- A created entity goes into the tree once it holds `Structure::Owed` rows, because a script acts on an instance as
  soon as it sees one. A whole tick is not enough: the budget may leave rows for later ticks. Until then
  `world::IsArriving` says so and script reads of it are nil.

## Joining

- A join is a preface blob (`SetPreface`), then the world. The preface applies as `Overlay` and the world as
  `Authoritative`. The other way round, a preface sweeps away the world the client holds.
- One tick's chunks come from one blob, and a refusal rewinds the cursor of the stage it came from.
- A join takes the room the link has: up to `JoinBytesPerTick`, and `QuicSession` refuses a chunk while the stream
  already holds twice the window.
- `SetJoinReady` holds the first blob until the host has made the client's own player, so its first scripts find it.

## Interest, ownership and priority

- With no interest predicate everything is visible. With no ownership predicate nothing a client writes is accepted,
  so a host that forgets is safe. `SpatialInterest` only narrows the host's answer.
- Leaving range is a forget, never a destroy: the entity is alive and its handle does not change.
- Priority orders rows within a tick and never filters. Any value that waited `StarvationTicks` goes before every score,
  which makes the wait a bound rather than a hope.
- A refinement may only lower a score. An unrefined score is then an upper bound, and rows outside the window stay
  correctly ranked.
- The order must be total and must not depend on a clock, a pointer or an unordered container. Two runs of one server
  produce the same bytes. A new ordering rule goes in `RankKey`.
- The recovery walk is bounded by `RecoveryRowsPerTick` and resumes where it stopped. Without the cursor it repeats the
  front and never reaches the rest.

## Publishing

- Work whose answer is the same for every client belongs in `Survey`, on the thread that owns the store. The per-client
  pass reads no component registry and walks no store.
- Above `ParallelClientThreshold` clients are published on several threads. A lane writes only its own client and
  scratch, and the bytes must not depend on the lane (`engine.replication.publishlanes`). Host hooks must be safe to
  call concurrently and must not write.
- `Listener::Publish` seals the packets of each QUIC session in jobs (`SessionPort::Write`). The socket and the authority
  are used by the owner alone, before and after, in the order of `Peers`.
- Worker code has no `ENGINE_PROFILE` scope, because `FrameGraph` drops it. Add to the lane's counters instead.
- A changed row that is no pose is written once for all clients in `EncodeRows`, from `ParallelClientThreshold`
  clients on. `engine.replication.sharedwork` holds the bytes against each client writing its
  own.
- A blob has two halves. `CopyImage` reads the world, so it stays on the owning thread under `JoinsPerTick`.
  `PackImage` writes and compresses the copy on a worker. Clients owed the same rows in one publish share one image.
- `ResolveCrossings` keeps its answers until a registry or a declaration changes. Whatever it reads must move one of the
  three revisions it compares.
- A big type gets a `ContentRevision`. Without one, a type whose mutable pointer escaped is encoded whole every tick to
  see whether it changed, and an audit writes it out for every client.

## The audit

`Audit.hpp` finds a client that holds a stale value on a world at rest. It sends digests and never state.

- It hashes only what the client has acknowledged. Unconfirmed rows, rows the client owns and suppressed rows are left
  out, because the two ends are expected to differ there.
- A client may dispute only this audit's own groups, ascending and once. Anything looser is request amplification.
- It is off by default, because it speaks on a quiet world. `mono.server` turns it on.

## Presentation on the client

- Prediction is the local player and nothing else. Nothing replays an input for a row the client does not own.
- `SnapshotBuffer` draws the rest late, and refuses the predicted entity and the predicted index range. One entity must
  never get both: the delay would put back the lag prediction removes.
- After `SnapshotBuffer::KeepStanding` a host records only the bodies that changed. It then has to name each body that
  went to `Forget`, and record all of them again when it lost track or `KeepsStanding` says no.
- A body may be dead-reckoned when the buffer runs dry only if it has a `scene::Motion` and no `scene::NetworkOwner`. The
  first is a function the authority sent; the second says another machine simulates it. The guess is bounded in time and
  in distance. No system runs on a replica for it.
- An interpolated or guessed pose never reaches a component. The audit would report it, and the simulation would depend
  on the viewer's frame rate.
- Nothing may assume that client and server compute the same floats.

## Rewind

`Rewind` records past placements and restores nothing. It takes a fractional tick, refuses what it did not record
instead of using a neighbour, and compensates half the round trip: the input already names its tick.

## Link history

- `LinkHistory` holds running totals, so any window is one subtraction. Never store a rate in it.
- One thread records and reads it: the owner of the session. A link that is replaced calls `Clear`, because the totals
  of the next one start at zero.

## Checking a change

Suites are `engine.replication.*`. After a change to publishing or the wire form, also run `just determinism` and
`just replay-check`. `engine.replication.reproduction` runs a client and a server twice on every simulated network and
compares the datagrams and rows; a difference is a clock, a thread or an unordered walk that reached the wire. Cost per client: `just bench suite.engine.replication.bench.publish`.
