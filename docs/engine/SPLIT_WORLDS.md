# Split worlds

One world simulated by several processes or machines at once. Each has some of the world's cells, and players walk from
one to the other without noticing. Off unless an operator asks for it.

[How it works inside](#how-it-works-inside) is at the end. What is missing is in
[the worlds plan](../system-plans/worlds.md).

## Try it

Save a game with a streamed world from Studio, then:

```sh
scripts/demos/run-split-town.sh Town.agame Town x:0
```

It cuts the world `Town` before cell 0 on the X axis, runs each half in a server of its own and opens two clients. Walk
over the cut: `transfers` in `shard_status` goes up by one, and nothing changes in the client.

## Run it

The driver has the home shard, which keeps the world's name. The others are `Town~1`, `Town~2` and so on, from low
cells to high ones.

```sh
# The driver, on 10.0.0.1
server --game Town.agame --split-world Town=x:0 --remote-world Town~1 \
       --accept-hosts 9200 --host-key "$KEY" --listen 9099
# A host for the other half
server --game Town.agame --split-world Town=x:0 --worlds-per-host 1 \
       --join 10.0.0.1:9200 --host east --host-key "$KEY" --listen 9099 --host-address 10.0.0.2
```

- `KEY` is 64 random hex characters. Everybody who has it is trusted.
- Every machine needs the same game file, the same build and the same `--split-world`.
- Cut where little is pushed about. `Town=z:-4,12` makes three shards. A region between two cuts has to be wider than
  the world's `LeaveRange`.
- Without `--listen` the driver runs every shard that is not a `--remote-world` itself, each on a thread.
- Keep them on one local network. The tick waits for the slowest.

Refused at start, with the reason: a world that does not stream, one whose origin moves, and a joint or weld over a cut
where a part can move.

## What a game has to know

A world that streams on one server already meets most of this.

- **Instances come and go.** Use `CollectionService:GetInstanceAddedSignal` and set things up each time. Something in a
  far cell is `nil`.
- **A script in a cell** runs where the cell is. It starts from the top when its cell goes to another shard or its shard
  comes back after a crash. Keep what must last in attributes or a DataStore.
- **A script outside cells** runs once, in the home shard. It sees all players, their characters wherever they are, and
  the cells the home shard has.
- **Set up a character before the first wait.** `CharacterAdded` is heard in the home shard, which makes every character.
  After a wait the character may be in the shard it spawned in, and a write raises.

  ```lua
  player.CharacterAdded:Connect(function(character)
      character.Humanoid.MaxHealth = 150      -- still here
      sword:Clone().Parent = player.Backpack
      character.Humanoid.Died:Connect(onDied) -- fires once, wherever the character dies
  end)
  ```

  What goes on for as long as the character lives belongs in a `Script` in `StarterCharacterScripts`. It goes where the
  character goes, and so do its writes.
- **Damage belongs near what does it.** Writing `Health` of a character in another shard raises, so a trap or a weapon has its
  script in its cell or in the character.
- **`LoadCharacter` may give `nil`.** The character comes some ticks later with `CharacterAdded`.
- **What another shard owns is read-only.** That is what is near the border, players elsewhere and, away from home,
  everything outside cells. A write raises and names the owner. Send the owner a message with `MessagingService`.
- **Do not put things in a `Player` from a script outside cells.** It raises when that player is in another shard. Keep a
  folder of your own with one entry for each player.
- **`PlayerAdded` fires once** for a join, in each shard, and not for a walk over a border.
- **Remotes** reach the handler wherever it runs, one or two ticks later, and in order, over a border too.
- **Text chat** is one chat for the whole world, in one order. The home shard checks it.
- **A `BindableEvent`** stays in its shard.
- **Collision groups, surfaces, contact rules, gravity** and the other settings of the world are set by a script outside
  cells, and are the same everywhere some ticks later. In a cell of another shard a write raises. Any script may use a
  new tag.
- **`HttpService` and `WebSocketService`** ask the process the script is in. A script outside cells is on the driver, so
  give the driver `--websocket-listen` and its like. A script in a cell loses its sockets when its cell moves.
- **LocalScripts** never start again at a border.

## When something dies

| What | What happens |
|---|---|
| A host | Its shard returns from its last checkpoint, on another host or on one the driver starts. The other shards go on. Its players dial again |
| The driver | The game is down. The next run starts from the game file |

Nothing is stored between runs. What must survive is the game's to put in a DataStore.

## Move a cell

On the driver's control port (`--mcp-port`):

- `shard_status` lists the shards, their hosts, the moves on their way and the last ones with how each ended.
- `shard_move_cell` with `{"cell": [3, 0, 0], "shard": 1}` gives a cell away once all in it rests. With `"busy": true` it
  does not wait, and hands its players over first.

`--shard-budget 12` lets the driver do that by itself: a shard whose ticks cost more than 12 ms on average for ten
seconds gives a cell at its border to a neighbour with room. A cell that was moved stays for five minutes.

## Record a shard

`--record FILE` on a host records the shard it runs. `server --replay FILE` plays it back alone, on a machine with the
same build, and stops at the first tick that differs.

## How it works inside

Each shard is an ordinary world with a store of its own. So placement, checkpoints, ticks and replication work on it as
on any other. The driver has one table that says which shard owns which cell. Shards run on threads of the driver, in
other processes or on other machines, and are stepped by the same commands.

```
                 driver: cell table, transfer log, buses, tick
                      |                           |
          host 1: shard Town             host 2: shard Town~1
          cells x < 0                    cells x >= 0
          + copies of what stands        + copies of what stands
            near the border                near the border
```

| Part | Where |
|---|---|
| Cell table, transfer log, cell moves, balance | `world/CellTable.hpp`, `ShardTransfer.hpp`, `CellMover.hpp`, `CellBalance.hpp` |
| One tick over all hosts | `world/src/DriverExchange.cpp`, `TickExchange.hpp`, `TickExchangeHost.hpp` |
| Opening a shard | `game/src/WorldShard.cpp`, `mono.server/src/ServerShards.cpp` |
| Bodies over the border | `scene/streaming/ShardCrossing.hpp`, `ShardCells.cpp` |
| Copies, and what is outside cells | `scene/streaming/ShardGhosts.hpp`, `ShardCommons.hpp` |
| Characters | `scene/streaming/ShardBirths.hpp` |
| Piles over a border | `game/src/ShardPiles.hpp` |
| Remotes and chat | `script/ShardRemotes.hpp` |
| A client that follows its player | `game/ShardFollow.hpp`, `mono.server/src/ServerCrossings.cpp`, `mono.client/src/ClientShards.cpp` |

### Who owns what

**The driver decides, alone.** It owns placement and the buses already, and its hosts stop when it dies. So nobody
votes.

What is owned and what moves is a **unit**: one cell, or a group region. A group is in the shard its middle is in, and
is never cut. A host that dies changes no owner. Its shard starts again elsewhere.

Two hosts never both own a cell, because:

1. Only the driver writes the table, and each change raises its revision.
2. Each tick's Begin carries the revision. A host with another one fails the tick and simulates nothing.
3. No host starts a tick without Begin. One cut off from the driver stands still, and after two seconds lets its clients
   go.
4. Each run of a shard has a number never used again. What is sent under an old one counts for nothing.

### Handles

A handle means the same thing in every shard. Each run of a shard makes new ones from a block no run had before. So
references outlive a move, and a client keeps its world at a border. There are 127 blocks for a world, and then a new
run is refused. Every shard loads the whole file, tells the driver a digest of its handles, and drops what it does not
own. A shard whose digest differs is closed.

### A body goes over

It goes with everything that is joined to it, once its foremost part is 1 m past the border.

1. At the end of its tick the source seals the set and offers it.
2. The driver checks it, orders all offers by shard name and first handle, and writes them to its transfer log. **That
   entry is the decision.**
3. Ahead of the next Begin both shards are told. One forgets the set and one takes it in. No tick runs with it in both
   or in none.
4. An offer nobody took is put back. It stops at the border and is offered again after 64 ticks.

This is not the transfer that wormholes use. That one sends messages over several ticks, gives new handles and keeps its
journal on the host's disk, which is gone when that host is.

**After a crash** a shard is given every entry newer than its checkpoint before its first tick. So what left does not
come back, and what came is not lost. An entry goes when both shards have a checkpoint that covers it. If the log does
not reach back far enough, what had come to the dead shard is lost.

What stops at the border, counted and logged: a player whose client is not ready, something joined to what stays, more
than 4,096 instances or 512 KB, and what no save carries. Something anchored that a script moves stays with its shard.

### A cell goes over

`shard_move_cell` and `--shard-budget` use the same log. The cell is sealed, sent through the driver in pieces of 256
KB, one a tick, checked there, and decided by one entry. Until then the source can take it back, and does when a host
dies, when bytes do not match or after 1,800 ticks. It is tried three times. On its way the cell is in no shard: who
looks at it misses it, and a body that comes to it stops at its edge. 1 MB took about 5 ticks.

What a cell costs is its part of the running instances of its shard times what the shard's ticks took. That is an
estimate. Costs are wall time, so the same run need not move the same cells. A recording holds the moves that were made.

### Copies past the border

Between simulation and physics each shard asks its neighbours what stands within `LeaveRange` of its cells. It holds the
answers as **ghosts**, under the handles they have next door: solid, seen, in queries, never simulated here.

- New ones come whole, later only what changed. Poses come each tick. 896 KB cross in a tick, nearest to the border
  first.
- A body that changes shard leaves a ghost in its place in the same tick, so it is never missing.
- Until a shard was told once all that its neighbour has near the border, nothing crosses. There would be no ground.
- Neighbours keep each other's edge awake.

A body that touches the moving ghost of another is in two solvers, and each takes the other for a wall. So the two
shards tell each other how many bodies each has in the pile, and the smaller part goes over as a **guest**. Ties go to
the shard whose name comes first. A guest goes home once it has touched nothing of its host's for 60 ticks.

### A player goes over

1. Within 64 m of a border the host tells the client which shards are near. The client connects to each, proves its key,
   and waits. It is sent no world.
2. Only then does the border let the player through.
3. When the set has moved, the old host sends no more of the world and says where the player went. The client claims its
   player there with a secret that only the two hosts and it know.
4. The first snapshot is put onto the world the client has. The handles are the same, so no script starts again.

Each input counts once: the last one used travels on the player, and the client sends the later ones again. A player
nobody claims in 10 seconds is removed.

### One world for scripts

The home shard is the middle. What is outside cells goes from it to each other shard, and each tells it about its
players. So shards need not all speak to each other.

- It makes every character, because the scripts that dress one run there. Player and character then go to the shard of
  the spawn.
- It has a copy of every character. One far from its border is told of 4 times a second.
- `Died` is told by itself, ahead of the rest, so it fires once everywhere.
- A tag and a collision group are bits of one shard's table. What leaves a shard carries their names and is numbered
  again where it arrives.
- Remotes and chat pass it, one tick a step. At most 4,096 calls wait for a shard, 256 of them from one player. More are
  dropped and counted. A call is kept until the next shard says it has it.

### Time

All shards step together and the slowest sets the pace. Their tick numbers may differ by one after a cancelled tick, and
by more after a restore, so nothing compares them.

| Certain | Not certain |
|---|---|
| One owner for each cell and body at each tick | The same result as on one host |
| The same shard, binary and recorded inputs give the same bytes | The same result after another split |
| Border records are applied by shard name, then handle | Agreement between machines or builds |

A tick that was cancelled is finished alone by a world that had said nothing in the exchange, or only on channels that
can say it all again. So each channel between shards has to be able to.

### What was measured

`bench` preset, December 2026, all hosts on one machine.

| What | Result |
|---|---|
| Empty tick over 2, 4 and 8 hosts | 0.31, 0.45 and 0.83 ms. 0.11, 0.12 and 0.24 on a quieter machine |
| 1,000 moving bodies at a border | 0.42 ms and 61 KB a tick |
| 1,000 bodies shown past a border again, in one tick | 35 ms |
| 24 crossings at 0, 50 and 150 ms | 167 ms in the middle, 750 at the longest, from one server to the next |
| A cell on its way | 0.8 MB: 5 ticks. 4.9 MB: 20. 8 MB: 32 |
| A lookup by handle in a split store | 9 to 17 % slower, about 1 ns |

A busy town of crates that are thrown up again and again, each host held to four cores (`just bench
suite.server.bench.shardtown`):

| Crates | One host | Two hosts |
|---|---|---|
| 9,600 | 5.15 ms | 3.59 ms |
| 14,400 | 7.90 ms | 5.11 ms |

So two hosts carry 1.5 times the bodies in the same time. The gain is gone when other work fills the machine, because a
tick waits for the slower host.

### Limits

- Two machines on a network were never measured. Each part of a tick adds a round trip there.
- A cell is the smallest thing that moves, so one crowded cell is not made faster.
- Cloth, soft bodies, bodies on the card and mouths of wormholes do not go over a border.
- `PhysicsService:SetPartsCollidable` and attributes on `game` are known only in the shard that set them.
- A shard knows the spawns the world was loaded with. What a script changes of one is known only where it stands.
- A `RemoteEvent` from a script of another shard can come 1 to 3 ticks before the copy of a part made in the same tick.
- A player with more than 4,096 instances or 512 KB in them cannot change shard.
- A collision group that is removed in the tick in which another takes its bit looks like a rename to the other shards.
- A handle that left keeps a slot in the shard that made it until that shard starts again.
- `--split-world` needs a saved game. `--replay` of the whole split, `--data-factory` and `--worlds` are refused with
  it.

`just shard-fuzz` gives every message between shards broken bytes. Tests are `Shard*.cpp` in `mono.engine/game/tests`
and `mono.engine/world/tests`, with `ShardWalk.cpp` in `mono.server/tests/e2e` for real clients.
