# Split worlds

One world simulated by several processes or machines at once. Each has some of the world's cells, and players walk from
one to the other without noticing. Off unless an operator asks for it.

[The plan](../system-plans/distributed-world-sim.md) says how it works inside.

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
