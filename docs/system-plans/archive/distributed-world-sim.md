# Distributed world simulation plan

One world whose cells are simulated by several hosts. It starts with cells that
work alone, and adds interaction across borders one kind at a time.

**Status: every slice is built, 1a in v0.27 and the rest in v0.28.** "What exists" and the parts named "What slice ... does" describe the code.
The rest is proposed unless it says otherwise.

## The idea

A distributed world is several ordinary engine worlds, called **shards**. Each
has its own `ecs::Store`, owns a set of cells and runs on one host. The driver
keeps one table that says which shard owns which cell.

```
                 driver: cell table, placement, buses, tick
                      |                           |
          host 1: shard Town             host 2: shard Town~1
          cells x < 0                    cells x >= 0
          + copies of the first          + copies of the first
            cells past the border          cells past the border
                      |                           |
               players standing            players standing
               in x < 0                    in x >= 0
```

A shard is a world, so placement, checkpoints, ticks, replication and body
transfer already work on it. There is no second world type.

One driver thread decides and steps every shard. A shard runs on another thread
of the same process, in another process or on another machine, and is stepped by
the same commands in each case.

Settled by the user: one origin for each world. Very far regions are separate
worlds joined by portals. Scripts see positions relative to the origin, with a
signal when it moves.

## What exists

| Part | Where | What it gives |
|---|---|---|
| Hosts on other machines | `orchestration/`, `mono.server/src/ServerHosts.cpp` | A shared-key proof, sealed link, version and game check, `--accept-hosts` and `--join` |
| Placement | `world/Placement.hpp`, `Driver`, `Supervisor` | A world on one host, and on another when that one dies. A running world is never moved |
| Checkpoints | `world/Checkpoint.hpp` | A whole world, 256 MB at most, in 256 KB pieces, one a tick. Held in the driver's memory |
| One tick over all hosts | `world/src/DriverExchange.cpp` | Begin, then Collect, Serve and Apply for each round, then End. A host that coordinates ticks runs none without the driver |
| Data swapped inside a tick | `world/TickExchange.hpp` | Named channels and a fixed-step barrier between simulation and physics, 256 messages and 1 MB each. Shards use them |
| Handing a body over | `script/PortalTransfer.hpp` | Between two worlds: Offer, Ready, Commit, Done. Fence, body identity, journal, exact-once input |
| Handing a set over | `world/ShardTransfer.hpp`, `scene/streaming/ShardCrossing.hpp` | Between two shards: a body and all that is joined to it, between two ticks, with its handles |
| Handing a client over | `game/PortalSession.hpp`, `mono.client/src/ClientPortal.cpp` | A second connection warmed early, one-use capability, prediction carried across |
| Following a player | `game/ShardFollow.hpp`, `mono.server/src/ServerCrossings.cpp`, `mono.client/src/ClientShards.cpp` | The same between shards, where the client keeps its world |
| Cells | `world/CellGrid.hpp`, `scene/streaming/` | Stable names, ownership by subtree, resting and stored cells |
| A cell as bytes | `ecs::Store::Shelve`, `world/CellSpill.hpp` | Keeps everything, velocities and handles too. Another shard of the same world reads it back too |
| Cells for each client | `mono.server/src/CellInterest.cpp` | Each player is sent the cells near it |
| Copies past the border | `scene/streaming/ShardGhosts.hpp` | What a neighbour has near the border, under the same handles: solid, seen, in queries, read-only |
| Moving a cell | `world/CellMover.hpp`, `scene/streaming/ShardCells.cpp` | One cell of a running world to another shard, by `shard_move_cell` |
| One world for scripts | `scene/streaming/ShardCommons.hpp`, `script/ShardRemotes.hpp` | What is outside cells and all players, in every shard. Remotes reach the shard with the handler |
| Piles | `game/src/ShardPiles.hpp`, `scene/streaming/ShardPiles.hpp` | Bodies that touch over a border are solved by one shard |
| Load balancing | `world/CellBalance.hpp` | A shard over its budget gives a cell to a neighbour, with `--shard-budget` |
| Origin | `world/WorldOrigin.hpp` | Whole steps. Cell names do not change when it moves |

Gaps found while reading:

- A restored world can hold a body that had already left for another world.
  `mono.server/AGENTS.md` says so. Slice 2a closed this between shards.
- A transfer carries one subtree: 128 nodes, 256 KB, 16 active for each world. Slice
  2a does not use it between shards.
- Driver and hosts polled with 1 ms sleeps at every phase, so a tick paid that
  several times before any work. Slice 1a closed this.
- A `RecordedBarrier` held bus envelopes and a clock sample, and not what tick
  exchange delivered. Recording version 4 closed this.

## Ownership

**The driver decides, alone.** It already owns placement and the buses, and its
hosts exit when it dies, so there is no vote to run.

| Fact | Owner |
|---|---|
| Unit to shard | The cell table: unit, shard, epoch. The driver writes it |
| Shard to host | Placement, as today |
| A body | One shard. `BodyKey` is its name across shards |
| Always-loaded content and services | The **home shard**, which keeps the world's own name |

A **unit** is what is owned and what moves: one cell of the grid, or a group, a
box or ball a game marked to keep together. A group is a cell of its own
(`world/CellSpace.hpp`). It never has two owners and is never moved in part. It
starts in the shard its centre is in, wherever else it reaches.

A host crash changes no cell's shard. The shard starts again on another host.

**Why two hosts never both own a cell:**

1. Only the driver writes the table. A change raises the unit's epoch and the
   table revision, and is in the driver's journal before anyone is told.
2. Each tick's Begin carries the table revision. A host on another one fails the
   tick and simulates nothing.
3. A host cannot start a tick without Begin, so one cut off from the driver
   stands still. Distribution is refused when ticks are not coordinated.
4. Each grant of a shard has a run number that is never reused. Begin carries it
   and a host that knows the shard under another one fails the tick. The driver
   takes a shard from a live host only by closing its link, and never reads a
   closed link, so nothing sent under an old grant is applied.
5. DataStore writes go through the driver. A host never writes them to its own
   disk.
6. A host with no Begin for 2 seconds stops serving clients, so nobody watches a
   frozen copy of a world that runs elsewhere.

**After a crash:**

| What dies | What survives | What is lost |
|---|---|---|
| A host | Other shards. The dead one comes back from its checkpoint | That shard's time since the checkpoint, and its running scripts |
| The driver | What the game put in a DataStore | Everything else. The game is down until it restarts, and the world starts fresh from its file |

**A distributed world keeps nothing of its own between runs.** A cell that is not
loaded may be spilled to the disk of its host. The spill saves memory and is
wiped when the world starts, restarts or closes. It is never read after a crash.
So a checkpoint has to carry the spilled cells too, or the shard that comes back
would lose them. What must survive a run is the game's to save. The journal and the checkpoints are in the driver's memory, and are there
to bring back one dead shard while the driver lives.

**Bodies and a rollback.** The driver keeps a transfer log: body, from, to, tick
and sealed bytes. An entry stays until both shards have a checkpoint newer than
it. A restored shard is put right from the log before its first tick. For each
body the last entry decides: a body that left is removed, and one that arrived
is admitted again. The log has a byte limit. At the limit crossings wait.

## Handles

Every shard of one world mints entity handles from its own index range, so a
handle means the same thing in all of them. Then references survive a cell move,
`Shelve` bytes can be read by another shard, and a client need not rebuild its
world at a border.

`Store::CreateAt` warns that today's ranges separate an authority from a replica
and not two authorities. This closes that for one world only. The directory is
paged, so a range costs page slots and not rows. All shards must load the world
file with the same handles. The first version loads all of it, then drops
cells it does not own.

This was the riskiest assumption here. "What slice 1a does" has what it costs.

## Moving one cell

What moves is one unit, with everything joined to it. Below, "cell" means that
unit. It may move when all of it rests or is empty, it holds no player and no
open transfer, and neither side is being restored. Busy cells come in phase 6.
One unit moves at a time.

**A spilled cell moves as bytes.** The source reads it from its spill and sends
it like any other. The destination holds the bytes, or spills them to its own
disk. No host opens the spill of another one. The source deletes its spilled copy
at step 7.

**A region marked to stay loaded** (a point with a radius, or a box) stays loaded
on whichever shard owns it. The mark is part of the world, so it goes to every
shard, and a move does not unload what it covers. A marked radius that crosses a
border is kept loaded by each owner for its own cells.

| Step | Who | What | If it fails here |
|---|---|---|---|
| 1 Offer | Driver | Names cell, both shards, next epoch | Nothing has changed |
| 2 Check | Destination | Room, limits and content are there | Refused with a reason. Source keeps it |
| 3 Seal | Source, at a barrier | Shelves the cell, sends bytes and a hash. The cell is closed to both sides | Source restores it from its own bytes. If the source dies, its checkpoint has the cell |
| 4 Stage | Destination | Checks everything, publishes nothing, answers with the hash | Driver aborts and source restores it. If the destination dies, the same |
| 5 Commit | Driver | Journals cell, shard, epoch and bytes | **The decision.** Before it the source owns the cell, after it the destination does |
| 6 Publish | Destination, next barrier | Cell is live. Scripts in it start from the top | Destination died: the driver sends the bytes again after the restore |
| 7 Forget | Source | Drops its copy | Source died: on restore the table tells it to drop the cell |
| 8 Settle | Driver | Asks both for a checkpoint, then drops the bytes | Bytes are kept until both have one |

Other cases:

- **The driver dies**: the game is down and the world starts fresh.
- **A message twice or late**: epoch and hash are compared. The recorded answer is
  given again and nothing is repeated.
- **The bytes do not match**: abort. A cell that failed three times stays and is
  reported.
- **Slow**: a deadline in ticks before step 5 aborts. After 5 there is no abort,
  only completion.
- **A body reaches the cell while it is closed**: it stops at the edge with its
  velocity kept, as it does now at a resting cell.

## What a client sees

A client talks to **one host**: the one whose shard owns its character. That
host sends everything, its copies of cells past the border included. Interest is
the same code as now. The client never names a shard or a cell owner.

Crossing uses the transfer that wormholes use, with a map that changes nothing.
The server opens the route early, by distance to the border as `PortalApproach`
does for a mouth. The body commits past a band and must come back through it to
return, so standing on the line does nothing.

- **The client keeps its world.** Handles are the same everywhere, so the new
  host's snapshot is applied onto what is there. LocalScripts never restart at a
  border. They see instances stream in and out, as they do walking about a
  streamed world on one host.
- When its host dies, a client redials it and then goes to the driver, as now.
  About 30 seconds when the machine vanished without closing the connection.
- Copies reach one margin past the border. The margin must be at least the
  world's `StreamingRange`, or players see an edge. Validation says so.

## Ticks and determinism

All shards step together. The slowest one sets the pace, and a failed tick is
failed for all. Their tick counts are not equal for ever: a cancelled tick can leave two
shards one apart, and a restored one is behind by its rollback. So an exchange
carries both clocks, and nothing compares the tick of one shard with another's.

| Guaranteed | Not guaranteed |
|---|---|
| One owner for each cell and body at each tick | The same result as on one host |
| The same shard, binary and recorded inputs give the same bytes | The same result after a different split |
| Border records applied in order of shard name, then handle | Agreement between different machines or builds |
| Nothing depends on arrival order or which host runs a shard | The whole world replayed across a host crash |

**Replay is for each shard.** A recording is its first snapshot plus, for each
tick: envelopes, exchange replies, border records, table changes and cells
received. That needs a new recording version. One shard then replays alone on one
machine of the kind that recorded it. Sending every shard's recording to one
place comes after that.

**Origin.** All shards have the same one. A world with `RebaseDistance` above
zero is refused until the driver can move all of them at one barrier. Its
players are usually too far apart for the origin to follow anyway.

## Scripts and services

`game.JobId` and the world's name are the same in every shard.

| Thing | Rule |
|---|---|
| Script inside a cell | Runs on the shard that owns the cell |
| Script outside cells | Runs once, on the home shard |
| `Players` | Every shard lists all players. Rows of players elsewhere are read-only copies. `PlayerAdded` fires once for a join, never for a crossing |
| Always-loaded instances | Written on the home shard, copied to the rest |
| `RemoteEvent` | The client's host passes it on to the shard with the handler. A tick or two later, in order for each player |
| MessagingService, MemoryStore, DataStore | Unchanged. The driver owns them |
| Raycasts and overlaps | See own cells and copies. Past the margin they find nothing |
| Writing to a copy | Raises, naming the owner, as a client write does now |
| Finding something in a far cell | `nil`, as for a stored cell |
| Moving a body far across the world by script | A transfer at the next barrier. The handle stays valid |

**What a script author does.** Any instance can leave and come back, so watch
for it instead of keeping it:

- Find things by tag: `CollectionService:GetInstanceAddedSignal` and
  `GetInstanceRemovedSignal`, or `ChildAdded` and `ChildRemoving` on a model.
- Use `WaitForChild` with a time limit for something that may be in a far cell.
- Set a thing up when it is added and clean up when it is removed. Expect both
  more than once.
- A script in a cell starts from the top when its cell moves or its shard comes
  back. Keep what must last in attributes, and what must outlive the server in a
  DataStore.

A game has to choose distribution. Studio's validation lists scripts outside
cells and joints that cross a border before anybody turns it on. Until phase 5
the rows that need forwarding raise an error that says so.

## Physics at a border

A **ghost** is a read-only copy of a neighbour's collider or body. Ghosts are
refreshed between simulation and physics, so none is a tick old. Static ones are
sent once. Moving ones send handle, pose and velocity.

1. **Phase 1: closed.** A body stops at the border.
2. **Phase 2: handed over.** A body crosses alone. Nothing collides through.
3. **Phase 3: ghosts are solid and immovable.** You can stand on and bump into
   what is next door. It does not feel you. Both sides may push, so momentum is
   not conserved there.
4. **Phase 5: touching bodies move together.** When a body touches a moving
   ghost, the smaller contact set goes to the other shard as a guest, so one
   solver has the pile. Ties go to the lower shard name. It goes home when it
   has let go for a while.

**Never split:** an assembly, anything joined by welds or joints, a ragdoll, a
vehicle and its seats, a contact set. `CellSimulation` already groups what joints
connect. A transfer has to carry such a group and not one subtree.

**Refused, counted and logged:**

- A joint between a body and a ghost. Both ends must be in one shard first.
- A set that is over the transfer limits or longer than the margin. It stays with
  its owner, and the other side keeps treating it as immovable.
- Cloth, soft bodies, device body fields and wormhole mouths that reach over a
  border. No transfer carries them.
- A region of cells thinner than one margin.

## Trust and limits

A host holds the key, so it is trusted to simulate. It is not trusted to be
right:

- The driver drops anything about a cell, body or shard the sender does not own
  under its current run, and a handle outside its range.
- A receiver checks the whole message before it touches the world: counts,
  lengths, finite numbers, component names, hashes. `just shard-fuzz` gives every one of
  them broken messages.
- Set for each shard, with hard ceilings: transfers and log bytes in flight, cell
  bytes (64 MB), ghosts for each tick, and shards in a world (64).
- Over a ghost limit, the far ones are dropped first and counted. Over any other
  limit, the work waits.
- A client gets no new message. Its capability is still made by the host and
  used once.

## What slice 1a does

`--split-world Town=x:0` on a server runs the world `Town` of a saved game as two
worlds, cut before cell 0 on the X axis. More cuts make more shards, as in
`Town=z:-4,12`. A shard named by `--remote-world` runs on a host, and the others on
threads of the driver. A host that joins needs the same flag, or it is refused as
another game.

- **Closed borders.** A body that gets into a cell of another shard stops there with
  its velocity kept, and so does its script. Slice 2a opened them.
- **Groups.** The driver reads the groups of the world when it starts, gives each to
  the shard its centre is in, and sends that with the table. One over a cut is whole on
  one side. Moving its region later does not change its owner. A group a script makes
  later belongs to the shard its centre is in at the time.
- **Home shard.** Scripts outside cells run there only. What is always loaded stands
  still in the copies the others hold.
- **Refused at start, with the reason:** `--listen`, recording and replay of the whole
  split, a world that does not stream, one whose origin may move, and a joint or weld between two shards
  where either part can move.
- **Opening.** Every shard loads the whole world, answers with a digest of its handles
  and drops what it does not own. Scripts start after that, in its first tick.

Measured in the `bench` preset on one machine that was busy with other work:

| Cost | Before | Now | Limit |
|---|---|---|---|
| Empty coordinated tick, 2 hosts | 5.9 ms | 0.11 ms | 2 ms |
| 4 hosts | 6.4 ms | 0.12 ms | 2 ms |
| 8 hosts | 6.1 ms | 0.24 ms | 2 ms |

Before is 1 ms sleeps between looks at the link. Now both ends wait on the link.
`just bench suite.server.bench.shardtick` runs it. Two machines on a network were not measured: each
phase adds a round trip.

| Handles, 100,000 entities | Before | Now, one range | Now, split |
|---|---|---|---|
| 1,000,000 lookups | 12.03 ms | 8.14 ms | 9.56 ms |
| 100,000 spawns and destroys | 3.75 ms | 3.34 ms | 3.33 ms |
| Save | 1.95 ms | 1.94 ms | 1.49 ms |
| Join | 7.04 ms | 6.73 ms | 6.62 ms |

A split store is faster than the engine was on every row, and its snapshot is as large.
Against an ordinary store of the same build a bare lookup is 9 to 17 percent slower,
about 1 ns, which is over the 2 percent limit. The other rows are within it.
`just bench suite.engine.ecs.bench.handleranges` runs it.

Left open here, and settled in 1b and 2a below: the 2 seconds without a driver, handles
minted by a dead run, the name a script reads as its place, and the numbers of regions
made at run time.

## What slice 1b does

- **A server that listens serves one shard**, so with `--listen` every shard but the
  home shard has to be a `--remote-world`. It is refused at start otherwise.
- **Players go to their spawn.** A client dials the driver as before and joins the home
  shard. This slice sent the player on by the handoff `TeleportService` uses. Since 5a the
  home shard makes the character and both cross, as any body does (see "Births" there), and
  the handoff is gone. Until that shard has a host the character stands still.
- **When the host dies** the client returns to the driver and is sent on once the shard
  runs again.
- **Two seconds without Begin** and a host lets its clients go. It serves new ones after
  the next Begin.
- **One name.** `game.JobId`, `game.PlaceId` and the world a client is told are `Town` in
  every shard.

## What slice 2a does

A body crosses with everything joined to it, once its foremost part is 1 m past the
border.

1. At the end of its tick the source seals the set with `Store::Shelve` and offers it in
   the answer to End. The seal is part of the shard, so a checkpoint made now has it.
2. The driver reads the set into an empty store, checks who owns its handles, orders all
   offers by shard name and first handle, and appends them to its transfer log. **That
   entry is the decision.**
3. `Settle`, ahead of the next Begin, tells both shards. The source forgets the set and
   the destination takes it in. No tick runs with the set in both or in neither.
4. An offer nobody took is put back at the next Begin. It stops at the border and is
   offered again after 64 ticks.

**This is not `PortalTransfer`**, which the plan first named. That sends five one-way
messages over several ticks with the body standing still, carries one subtree of 128
nodes, gives new handles, and keeps its decision in a journal on the host's disk, which
is gone when that host is. Between shards all of it passes the driver inside one tick
anyway, so the driver can decide, as "Ownership" asks.

- **After a crash.** Each shard keeps the place in the log of the last entry it took in,
  and its checkpoint has it. A new run is given every later entry before its first tick.
  An entry goes when both shards have a checkpoint that covers it. If the log does not
  reach back far enough, because the checkpoint was not trusted and the shard started
  from the file, what is another shard's by now is removed from it. What had come to it
  is lost.
- **Dead handles.** Every run of a shard mints from a block of handles no run had. There
  are 127 for one world, and then a new run is refused with an error.
- **Regions made at run time** are numbered from a span each shard has for itself, and a
  number the table names is skipped.
- **Stops at the border**, counted and logged: a set with a player whose client is not ready (2b), one
  joined to something that stays, one over 4,096 instances or 512 KB, and one that holds
  something no save carries.
- **Not handed over:** something anchored that a script moves over the border. It stays
  with the shard it was in.
- A handle that left keeps a slot in the shard that minted it, until that shard starts
  again.

**A fault of 1a, closed here.** A host lost in the middle of an exchange round made the
driver cancel the tick, and every world on every other host then faulted for good. A
world that had said nothing in the exchange, or only on channels that ask for all of it
again, now finishes that tick alone and is one ahead, which "Ticks and determinism"
allows. Every channel between shards asks again.

## What slice 2b does

A player crosses as any body does, in the set 2a hands over, with its `Player` and all
that is in it. What is new is that the client goes along.

1. Within 64 m of a border the host tells the client which shards are near and where
   they answer. The hosts ask each other for that address over the presentation bus.
2. The client opens a second connection to each, proves its key there and waits. It is
   sent no world. It tells its own host that it is ready.
3. Only then does the border let the player through. Until then it stops there, as a
   body nobody takes does. A set with two players waits for both.
4. When the driver has moved the set, the old host sends nothing more of the world and
   says where the player went. The client claims its player on the other connection
   with a secret only the two hosts and it know, and with its key.
5. The first snapshot there is applied over the replica the client has. Handles are the
   same, so what both shards sent is the same instance, and no script starts again.

- **Each input counts once.** The last input used travels on the player. The client
  sends the later ones again on the new connection, and one the shard before had used is
  dropped.
- **Nobody claims it:** a player whose client does not come in 10 seconds is removed. A
  client whose claim fails dials the driver again and joins as a new player.
- **The host dies meanwhile:** a client that was ready asks the shards it was ready for,
  and joins again when none has its player.
- **The floor.** A body changes shard 1 m past the border, and in this slice it stands only
  on what its own shard holds. Slice 3 gave it the floor next door.
- **RemoteEvents** sent to a shard the player has left are not passed on until 5a.

Two faults found on the way. The server kept a list for each client as long as the
highest handle it was sent, which in a shard is 200 MB, and ticks took a second. It is
one list for each block of handles now. And a handle whose body is in
another shard still counts as alive in the shard that minted it, so code that asks
whether a player is here asks `scene::IsHere`.

## What slice 3 does

Between simulation and physics each shard asks its neighbours for what stands within
`LeaveRange` of its cells, on the exchange channel `scene.ghosts`. It holds the answers
under the handles they have in the other shard.

- **A ghost is still.** It is solid, queries find it and clients are sent it. It is never
  simulated here and never feels a push. A script that writes one is told who owns it.
- **New ones are sent whole, later only what changed.** Poses go every tick. At most 896 KB
  cross in a tick, shared by all pairs of neighbours, nearest to the border first. The
  rest follows in the next ticks.
- **Neighbours keep each other's edge awake.** A shard names its players near the border,
  so a cell they look at from next door runs and is loaded.
- **`IsHere` is false for a ghost**, so nothing counts or saves a player twice.
- **After a restart or a cancelled tick** a neighbour sends all of it again. What it does
  not name by the end is dropped.
- **The margin covers `StreamingRange`**, because `LeaveRange` is never below it. A region
  of cells thinner than one margin is refused at start.

- **A body that changes shard is never missing.** The shard that gives it away leaves a ghost
  in its place in the same tick, which the new owner then keeps up to date.
- **No ground, no crossing.** Until a shard was told once all that its neighbour has near the
  border, as when that one is still starting, a body stops at the border itself.

A body still changes shard 1 m past the border, and stands on the ghost of the floor
until then. So a floor may be cut exactly at the border, which 2b could not do.
`ShardWalk.cpp` holds players at 0, 50 and 150 ms and a crate to that, both ways.

## What slice 4 does

`shard_move_cell` on the control port gives one cell or group to another shard, and
`shard_status` says who owns what, what is on its way and what became of the last moves.
`world/CellMover.hpp` is the driver's half.

- **The steps are the eight above**, sent in Settle, ahead of each Begin. A cell passes the
  driver in pieces of 256 KB, one a tick, and may have 64 MB and 65,536 instances.
- **The decision is an entry of the transfer log** 2a made, written with the change of the
  cell table. So a shard that comes back gets a cell as it gets a body, and there is one
  journal and not two.
- **Until then the source can take it back**, and does when a host dies, bytes do not match
  or 1,800 ticks have passed. It is tried three times, and then the order ends with a
  reason.
- **While it is on its way** the cell is in no shard's world. Clients that look at it miss
  it, and a body that comes to it stops at its edge.
- **The driver dies**: the game is down, so nobody owns two of anything. The world starts
  from its file with the split it was started with.

## What slice 5a does

- **The home shard is the middle.** What is outside cells, and the list of players, goes
  from it to every other shard on the exchange 3 opened. A shard tells it about its own
  players. So each shard speaks to one other about these and not to all.
- **`Players` lists everybody.** A player in another shard is a copy a script may read.
  `PlayerAdded` and `PlayerRemoving` fire once for a join and a leave, in every shard, and
  never for a crossing. The shard a player leaves keeps a copy of the row in the same tick,
  so nobody's list misses them.
- **Births.** The home shard makes every character, because the scripts that dress one run
  there. A player of another shard who is to have a body goes home alone, in the set 2a
  hands over. `CharacterAdded` runs there in the tick the character is made, and then both go
  to the shard of the spawn, which is often the one they came from. The character rests until
  it stands there, and its own scripts start there. The shard that serves the client keeps
  it all the while and sends it on only when the spawn is in a third shard. A few ticks pass
  between the old body and the new one.
- **Copies of characters.** The home shard has a copy of the body of every player, wherever
  it is, so a game script reads `player.Character` as in a whole world. One past the margin
  is told of 4 times a second, and its health and attributes once a second. It counts
  against the limits of 3. Nobody's client is sent it, because it is out of range.
- **`Died` is told by itself**, ahead of what else changed. So it fires once in every shard
  that has the character or a copy, also when it dies in the tick it crosses or its body is
  gone in the next one. Other states fire for a copy when it is told, and short ones are
  missed. `CharacterRemoving` fires with the copy, and not for a crossing.
- **Services** are the same instance everywhere. Their properties belong to the home shard,
  and so do those of `Workspace`.
- **Tags go by name.** A mask is bits of one shard's `TagTable`, and each shard gives a new
  tag its next bit. So what leaves a store carries the names of its bits, and the bits are
  numbered again where it arrives: crossings, copies, rows outside cells and stored cells.
  The last one was a fault in a whole world too: a full table gave the bit of a tag that
  only a stored cell had to another name.
- **Other tables belong to the home shard.** Collision groups, surfaces and contact rules,
  gravity, fall height, mirror limits, destruction limits and character fidelity. A shard
  says which ones it has and is told when they are not the same, so one that went back in
  time is put right. What crosses names its collision group too, because it may be there
  before the table. A group whose bit has another name there waits on the last free bit. A
  group that is removed in the same tick as another is made on its bit looks like a rename
  to the other shards.
- **Checked and right as they are:** `effects.EmitterSlot` is written empty, change marks
  stay behind, region and body numbers come from a range of each shard, weather layer keys
  are hashes of a name, `ParameterMask`, `GpuParticleField.Layers`, `RagdollBody.Index` and
  `WormholeFramePiece.Index` count within the asset or the instance, and decals, surfaces,
  materials, clips and collision shapes are held by name.
- **RemoteEvents and RemoteFunctions** go to every shard, and one without a handler drops
  the call. What a server script sends goes to the shard that has the player. Both pass
  the home shard, a tick for each step. At most 4,096 calls wait for one shard, 256 of them
  from one player and 8 that tell a player no. More are dropped and counted.
- **Remotes are in order for each player**, over a border too: what they say in the next
  shard is later than what was on its way. More than 1,024 calls or 128 KB in one tick wait
  for the next, and only then can the two change places.
- **What server scripts send a player is in order too.** What waits for them in the shard they
  left goes after them, and that shard then says that this was all. The next one sends them
  nothing before it has heard that. It takes 2 ticks in 2 shards and at most one more than
  there are shards, or 60 if the old shard has stopped.
- **A shard speaks for the players it has, or had last.** The home shard drops the rest.
- **Text chat** goes the same way, but the home shard decides. It checks the text, the
  channel and the rate once, gives the message its number and tells each shard who hears
  it. All players read one order, and every shard has the same log. What a player was not
  sent before they crossed follows them.
- **A call is kept until the next shard says it has it**, so a cancelled tick loses none.
  A shard that dies loses the calls it had not passed on.

What a script author meets:

- A script cannot put an instance in a player who is in another shard. It raises. Keep what
  a game stores for each player in a folder of its own, outside cells.
- A player who dies and spawns in another shard stays the same `Player`, with all they
  have. The client gets ready during `RespawnTime`.
- `CharacterAdded` is heard by scripts outside cells for every character, and by scripts in
  cells for those that stand in their shard. **Set up a character before the first wait.**
  After it the character may be in another shard, and a script that writes it is told so.
  What goes on for as long as the character lives belongs in a `Script` in
  `StarterCharacterScripts`, which goes where it goes.
- A script outside cells reads any character and hears `Died`, but writes only those near
  it: writing `Health` of a copy raises. Damage belongs in a script that goes with the character
  or stands in the cell.
- `LoadCharacter` gives nil when another shard has the player or makes the character. It
  comes some ticks later, with `CharacterAdded`.
- What a script ties to a new character goes to its shard with it, an anchored part too. A
  character tied to a part in no cell cannot go. It stands at its spawn in the home shard
  and a line in the log says why.
- A player with more than 4,096 instances or 512 KB in them cannot change shard. The shard
  that has them makes their characters, and the home shard's `CharacterAdded` misses those.
- A shard knows the enabled spawns the world was loaded with, of all shards. What a script
  changes of one, or makes, is known only where that spawn is.
- A `BindableEvent` stays in its shard.
- A `RemoteEvent` from a script of another shard can come to a client 1 to 3 ticks before the
  copy of a part made in the same tick. The part is nil in it then
  ([SCRIPT_REMOTE_EVENTS](../../engine/SCRIPT_REMOTE_EVENTS.md)).
- Collision groups, surfaces, contact rules and the settings of `Workspace` are set by a
  script outside cells. In a cell of another shard it raises. Any script may use a new tag.
- `PhysicsService:SetPartsCollidable` and attributes on `game` are known only in the shard
  that set them, and the first is forgotten when a part changes shard.

## What slice 5b does

A body that touches the moving ghost of one next door is in two solvers. So the two shards
tell each other, on the channel `game.piles`, how many bodies each has in the pile. The
smaller part goes to the other shard, and with as many on both sides it goes to the shard
whose name comes first. Both read the same numbers in the same tick, so exactly one of
them hands over.

- **It goes as a guest**, by the transfer log of 2a, whole or not at all. A guest stands in
  a cell of one shard and is simulated by the other.
- **It goes home** once it has touched nothing of its host's for 60 ticks. Then it is what
  any body in another shard's cell is, and crosses.
- **A player in a pile** goes along only when the client is ready for that shard.
- **A cell is stored without its guests.** They belong to the shard that simulates them.
- **A pile that sleeps stays as it is.** It asks nothing. The shard in which something moves
  asks, and wakes what has to go.
- **A copy says whether its owner may move the real one**, because a script and the solver
  here read every copy as anchored.

Until a pile is in one solver, which takes a tick or two after the first touch, each side
takes the other for a wall, as in slice 3.

## What slice 6 does

`--shard-budget MS` on the driver, with `--split-world`, moves cells by itself. Without it
nothing is measured and nothing moves. `world/CellBalance.hpp` holds the rules.

- **What a cell costs** is its part of the running instances of its shard, times what the
  shard's ticks took. Shards report it every 60 ticks, for cells at their border only,
  because no other cell can go. The average of ticks is measured, the part of one cell is
  an estimate.
- **When one goes:** its shard was over budget for 600 ticks, and the neighbour stays under
  three quarters of the budget with the cell. A resting cell goes first, then the dearest.
- **It stays there** for 18,000 ticks, which is 5 minutes, so a crowd that walks to and fro
  over a border moves nothing back.
- **A cell in use** is moved with its players: they are handed over ahead of it as guests,
  the cell then stands still, and is sealed as in slice 4. `shard_move_cell` does the same
  with `busy`. A cell in which all bodies sleep goes the same way.
- `shard_status` says what each shard and cell cost.

The budget is wall time, so the same run need not move the same cells. A recording holds
the moves that were made.

## What the recording of a shard holds

A host that runs a shard records it with `--record`, and one shard replays alone, on one
machine, without the others and without `--split-world`. The driver's own halves are
threads and are not recorded.

Recording version 4 adds to each tick what the exchange delivered and what the driver
ordered between two ticks: tables, sets, cells and forgets, each with how it ended.
Versions 1 to 3 are read as before. A replay compares what the shard answers with what it
answered then, and says at which tick it first differs.

## Phases

Each ends in something that can ship. Everything is off unless an operator asks.

| Slice | What it adds | The test that proves it |
|---|---|---|
| **1a First slice** | Cell table, epochs, handle ranges, two shards in a fixed split, closed borders, no players | `server` e2e: two threads, and then two host processes, run halves of one town for 600 ticks. Every authored handle is live once. A host is paused, replaced and resumed, and its late messages change nothing |
| **1b** | Players are sent to the shard that owns their spawn | `mono.server`: kill a host with players on it, they return to a whole world |
| **2a** | Bodies cross. Transfer log | 1,000 crossings with loss and duplicates, hosts killed at each stage: every `BodyKey` is live once |
| **2b** | Players cross and the client keeps its world | A client walks over the border and back at 0 to 150 ms. Every input counts once. A LocalScript counter survives 20 crossings, and it sees instances leave and arrive |
| **3** | Copies past the border: seen, solid, in queries | A crate rests on a ghost floor. No cell inside the margin is missing while crossing |
| **4** | Moving a resting cell, by an operator command | Kill source, destination and driver at each of the eight steps: one owner, nothing lost or doubled |
| **5a** | Scripts outside cells, `Players`, remotes across shards | One game script passes the same checks on one host and on two |
| **5b** | Touching sets move together | A pile built across a border comes to rest, with total mass and body count unchanged |
| **6** | Load balancing | Below |

### Load balancing, last

A pure function in the style of `DecidePlacement`: cell costs in, at most one
move out. It moves a cell only from a shard that stays over budget to a neighbour
with room, along the border, and not again for some minutes. It prefers resting
cells. Only here may a busy cell move: its players are handed over first and it
stands still between Seal and Publish. Test: a recorded crowd walking across town
gives the same moves each run and never moves a cell back and forth.

## What to measure

Stop and rethink when a limit is passed. The limits are proposals.

| Cost | Why | Limit |
|---|---|---|
| Empty coordinated tick, 2, 4 and 8 hosts on one network | Every tick pays it, and each phase is a round trip | 2 ms |
| Ghost bytes and time for 1,000 moving bodies at a border | All goes through the driver. At about 60 bytes a body, 1 MB is about 17,000 | 1 ms |
| Sparse handle ranges in lookups, snapshots and join size | Every entity operation uses the directory | 2 percent |
| Loading the whole world on every shard | Memory and start time | Report only |
| Crossing: server time, and client time to first full view | Runs on each step over a border | No lost frame |
| Cell move: closed time against size | What players feel | Under 1 s for 1 MB |
| Two shards against one host on the same busy town | If this does not win, the rest is not worth building | 1.5 times the bodies |

### What was measured

| Cost | Result | How |
|---|---|---|
| Handle ranges | In "What slice 1a does", within the limit but for a bare lookup | `bench`, busy machine |
| Empty coordinated tick | 0.31 ms over 2 hosts, 0.45 ms over 4 and 0.83 ms over 8, of 2 ms | `bench`, load 22 |
| 1,000 moving bodies at a border, answered and written | 0.42 ms, of 1 ms. 0.30 ms when they stand still | `bench`, load 22 |
| 1,000 bodies shown past a border again, all in one tick | 35 ms | `bench`, load 22 |
| Two shards against one host on the same busy town | 14,400 crates on two hosts take 5.1 ms a tick, and 9,600 on one take 5.2: 1.5 times the bodies in the same time. See below | `bench`, load 9 to 14 |
| Crossing | 24 crossings over two hosts at 0, 50 and 150 ms, three runs: middle 167 ms and longest 400, 400 and 750 ms from one server to the next. Ticks took 3.5 to 4.5 ms in the middle | `bench`, load 9 to 11 |
| The same in a debug build | Middle 321 ms and longest 617 ms. Ticks took 40.9 ms in the middle | `dev`, load 66 |
| Cell move, ticks nobody has the cell | 55 KB: 2. 0.8 MB: 5. 2 MB: 9. 3.2 MB: 14. 4.9 MB: 20. 8 MB: 32. At 60 ticks a second 1 MB is about 0.1 s | `dev`, counts of ticks |
| Ghost bytes | 61 KB a tick for 1,000 moving bodies | Counted |
| Showing 1,000 bodies past a border for the first time, spread over a few ticks | 62 ms in all, and 94 ms in a world of 100,000 instances. It was 1.8 s there before all handles of an answer were made in one go | Debug build with the ECS and the shard code at `-O2`, load 45 |
| Sealing a cell, all in one tick | 2,000 instances about 75 ms, 8,000 about 300 ms and once 1.4 s | `dev`, load 64 |

`dev` times on a machine busy with other builds say little about a release server. Two machines
on a network were not at hand for any row.

The busy town is a row of yards, each with 200 crates that a script throws up again and again
(`just bench suite.server.bench.shardtown`). Both hosts ran on one machine. For this table each was held to four
cores of its own with four workers, which stands for a machine each without the network between.
Milliseconds a tick, the middle of 13 rounds taken in turns:

| Crates | One host | Two hosts |
|---|---|---|
| 9,600 | 5.15 | 3.59 |
| 14,400 | 7.90 | 5.11 |
| 19,200 | not run | 6.09 |

28,800 crates on two such hosts took 8.7 and 8.3 ms, in two runs of their own and not in turns with the rows above.

Without fixed cores the recipe gave 4.9 to 5.2 ms for 9,600 on one host and 5.3 to 6.0 for
14,400 on two. The gain is gone when other work fills the machine: at a load of 17 to 25 the
same two took about 7.0 and 9.3 ms, because a tick waits for the slower host.

A cell so large that it cannot be sealed within the time limit of an exchange, 1 second,
costs every shard that tick. The seal is kept and used in the next one. The largest cell that
was moved had 20,000 instances and 8 MB. The limits allow 65,536 and 64 MB.

## Non-goals

- Hosts across the internet. Use one local network.
- A spare driver or a vote between drivers.
- The same result whatever the split, or between machines.
- A solver or joint that runs across hosts.
- Hosts that do not trust each other, or run different builds.
- More than one origin in a world. That is a portal to another world.
- Transactions over several shards. DataStore compare-and-set stays the tool.
- Making one crowded cell faster. A cell is the smallest thing that moves.

## Settled decisions

1. One driver decides, and the game is down while it is.
2. A distributed world has no persistence of its own. Cells that are not loaded
   are spilled to disk only while it runs. Games use DataStore.
3. Scripts outside cells run once, on the home shard.
4. A crash rolls back only the dead shard. Other shards may remember things it
   forgot.
5. LocalScripts never restart at a border. Games watch for instances that come
   and go.
6. Until 5b, things across a border are immovable to each other. Put borders
   where little is pushed around.
7. All shards wait for the slowest.
8. A cell or a marked group of cells is owned and moved whole.
