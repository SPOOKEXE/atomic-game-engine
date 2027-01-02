# Worlds plan: streaming, split worlds and replication

**Status: streamed cells, split worlds and the replication lanes are built. Open: the parts below. Nothing here is
promised for a version. Checked against 8ef3b6cb4 on 2027-01-02.**

How they work now: [world streaming](../engine/WORLD_STREAMING.md), [split worlds](../engine/SPLIT_WORLDS.md),
[replication](../engine/REPLICATION.md). Doors between worlds are in [wormholes](wormholes.md).

## Settled, and binding for what is left

- The engine keeps nothing of a running world past that run. Only a game's own DataStore writes outlive it. [U]
- One origin for each world. Very far regions are separate worlds joined by doors. [U]
- One driver decides, and a split world is down while it is. No spare driver and no vote.
- A distributed world is off unless an operator asks. Hosts are on one local network, trust each other and run one
  build.
- Loading may be late, but never decides a result of the simulation.
- One load path, one interest question, one protocol, one owner for each cache. Nothing below adds a second.
- A lane on the wire raises `PROTOCOL_VERSION` and keeps the ordinary way. Received transforms stay the same to the bit.

## Streaming

| id | what is missing | why, and where |
|---|---|---|
| ST1 | Parts of a cell fade in | The worst step in the picture is 19.9 of 255 with only the proxy fading, and 8.2 if every part did. Way worked out below |
| ST2 | A cell counts as ready when what it draws is there | A cell the server sends counts as loaded with its first parts, so on a slow line its proxy goes before the last mesh has come ([HLOD](../engine/HLOD.md)). Planned: dependencies of a cell are needed for play, needed for the first picture, or wanted for quality, and only the first two hold it back |
| ST3 | Budgets of their own for physics, sound and the card | Planned apart, so pressure in one does not look like another. Built are `MaxActiveCells`, `MemoryBudget`, `StagingBudget` and the bytes of the link. What a cell holds on the card is not even measured |
| ST4 | A cell leaves without a walk over the whole world | `Keep` in `mono.engine/scene/src/streaming/CellSimulation.cpp:1144` asks every streamed root for its cell in each look that sends one out: 7.8 ms at a million instances against 0.45. A list of roots for each cell, kept by `Membership.cpp`, would answer it |
| ST5 | A join on a very slow line | A line held under about 64 KB/s could not join at all: one snapshot chunk did not fit a tick of it. Measured with the old datagram session, not with QUIC, and not checked again. Measure again first |
| ST6 | A lost graphics device | Planned: build it anew from the live cells, which keep no handle of the device. Today the client closes with the reason (`mono.client/src/Client.cpp:6257`) and Studio writes a copy of unsaved work and closes. A lost device is rare, so this is last |

Also not measured: how late cells are over QUIC, and whether more than two lanes pay when 64 bundles are prepared at
once. Probes that come and go with a cell are asked for under R01 in [missing
features](../future-work/MISSING_ENGINE_FTRES.md).

### ST1: fading in the parts of a cell

Tried on 2026-12-24 with `LocalReveal` for each part and left out. Step: the largest change from one frame to the next
in any square of 16 by 16 pixels, of 255, at 1280 by 720, in the wood of `StreamedLandRender.cpp` while the ring grows
by two cells.

| What fades | Step |
|---|---|
| Nothing, the proxy goes at once | 23.1 |
| The proxy, as today | 19.9 |
| The proxy and at most 512 parts, all cells together | 19.9 |
| The same, and the other parts appear when the fade ends | 120.9 |
| The proxy and every part | 8.2 |
| No proxies at all | 123.0 |

Every part costs too much that way: each write of `LocalReveal` makes the renderer pack and send the row again. Extra
time of the processor in each frame: 0.11 ms at 256 parts, 0.67 at 1,024, 3.5 at 4,096, 14.5 at 16,384, 64 at 65,536. A
world with 60 ticks a second and as many cells in each reaches about 5,700 parts. Draw calls stay the same.

The way to do it is to write a part once when its fade starts and once when it ends:

1. `GpuInstance::LabelReserved` is a spare word (`mono.engine/render/src/presentation/InstancePacking.hpp:149`, still
   0). It holds the time the fade starts, its length and its direction. 0 is no fade.
2. The view's block gets the clock the start was taken from. Check first whether a vertex shader that draws parts reads
   a clock by now: none did then.
3. `InstanceAppearance` in `instance.glsl` works the share out and puts it into the top five bits of the word it
   answers. Every pass that draws a part takes the word from there, so `RevealHides` and the surface shaders stay as
   they are.
4. The impostors leave out a part whose `Reveal` is not whole (`PartImpostors.cpp`), so they have to ask about the fade
   too.
5. Two views of one frame, such as a mirror and the eye, have to read the same clock, or the shares of proxy and part
   stop making one whole.

The steps are read off the code and not tried.

## Split worlds

| id | what is missing | why, and where |
|---|---|---|
| SW1 | Numbers from two machines on a network | Every tick pays a round trip for each of its parts. The limit was 2 ms for an empty tick over 2, 4 and 8 hosts. All numbers so far are from one machine, so whether a split pays in real use is not known |
| SW2 | The recordings of all shards in one place | Each host records its own shard with `--record`. The driver's own shards are threads and cannot be recorded (`CheckSplitOption` in `mono.server/src/ServerShards.cpp:44` refuses it). Planned after the replay of one shard, which is built |
| SW3 | An origin that moves | `OpenWorldShard` (`mono.engine/game/src/WorldShard.cpp:147`) refuses a world with `OriginDistance`. Planned: the driver moves the origin of all shards at one barrier. Its players are often too far apart for the origin to help, so wait for a game that needs it |
| SW4 | Studio says what a split would meet | Planned: Validate lists scripts outside cells and joints over a cut before anybody turns it on. `ValidateStreaming` (`mono.studio/src/StreamingCells.cpp:340`) knows neither. Today an operator learns of a joint when the server refuses to start, one joint at a time |
| SW5 | A large cell sealed over several ticks | Sealing is one tick: about 75 ms for 2,000 instances and 300 for 8,000 (`dev` build, loaded machine). Past 1 second the exchange runs out of time and every shard loses that tick. Limits allow 65,536 instances and 64 MB; the largest ever moved had 20,000 and 8 MB |
| SW6 | `PhysicsService:SetPartsCollidable` and attributes on `game` in every shard | Known only where they were set, and the first is forgotten when a part goes over. The other tables go through the home shard already (`ShardTables.hpp`, `ShardCommons.cpp`) |
| SW7 | Spawns that a script changes or makes | Known only in the shard where they stand, so the home shard may send a player to a spawn that is off |
| SW8 | Cloth, soft bodies and device bodies over a border | No transfer carries them. The unit would be an island, see [cloth](../engine/CLOTH.md) |

Stop and think again if SW1 shows less than 1.5 times the bodies on two machines. On one machine it was 1.5 times, and
nothing when other work filled the cores.

Not doing: hosts across the internet, a joint or a solver over two hosts, the same result whatever the split, hosts that
do not trust each other, transactions over shards, and making one crowded cell faster.

## Bad networks

Left open by the [network simulation](../engine/NETWORK_SIMULATION.md) work, as measured then and not run again since.

| id | what goes wrong | what is known |
|---|---|---|
| BN1 | On `extreme` a connection can go nearly silent for about ten seconds | 3 of 12 seeds, mostly while joining. The slowest of ten clients took 33.6 s to join. QUIC's retry and rate rules are behind it by the datagram counts: deduced, not proved. Nothing in the engine shortens it |
| BN2 | A body walks on after a slow door, and off an island | On `satellite` a client first saw its body 2.9 s after the door let it out, 49 studs on. On `extreme` up to 3.2 s. That its word to stop came too late is deduced from the times |
| BN3 | The teleport row with 16 clients on `extreme` is red | 3, 3 and 1 of them did not finish in three runs. One lost its connection while it joined, in each run |
| BN4 | The teleport row with a profile on every client is red when a host is started again | It happens when the host is over a second late in a tick exchange: 6 of 20 rounds. A pause of the disk or the scheduler is the guess |
| BN5 | A connection on `wifi` got nearly nothing for 8 seconds | Once in 730 crossings. Cause unknown |
| BN6 | A QUIC flush puts each message in a packet of its own | About three packets for a client's tick. ngtcp2 can put them in one, which leaves more of a small window free |

## Replication

| id | what is slow | numbers, and what to do |
|---|---|---|
| RP1 | Finding and offering rows when everything moves | StressPhysics in Play, 100,000 bodies: `Authority::GatherChanged` 3.5 ms, one thread, and `DetectRows` 4 to 5 ms, though the budget carries about 10,000 rows. Both still go row by row (`mono.engine/replication/src/Authority.cpp:1072`, `:3507`). E2 of [ECS improvements](ecs-improvements.md) takes the comparing away. Measure again after it |
| RP2 | The occlusion rays of the server | p95 6.0 to 6.3 ms over three clients in StressScripts. Their number is bounded by the byte budget, so what is left is the cost of one `physics::Raycast` (`Blocked` in `mono.server/src/Server.cpp`) |
| RP3 | Recording poses on a client when everything moves | 5.8 ms for 100,000 bodies: about 3 ms in `SnapshotBuffer::Record`, a look in an `unordered_map` and a ring of its own for each, and 2.8 in `physics.index-dynamic`. What stands still is left out since v0.28, so this is for scenes in which more than half moves. Dense tracks by index would take the look away |
| RP4 | Anchored parts that all move | Past an eighth of them the grid of still colliders is built anew each tick (`BULK_SHARE` in `mono.engine/physics/src/StaticColliders.cpp:45`). The old number, 1.5 to 1.7 ms for 20,000, is from before that file was written. Measure first |

Every experiment here records the profile, the guess, what was tried, the same build before and after, that nothing
changed to the bit, and whether it stays. A roadmap item asks for replication as a graph, with precision by distance and
by bot. No plan for it exists, and it is not worked out here.

## Bad code

- **`CellNeed` decides nothing.** A source says what it wants a cell for (`world/CellDemand.hpp`), the resolver joins
  it, leases save it and `CellStreamer.cpp:1004` copies it to the row. No code outside tests ever asks: `Includes` for
  it has no other caller, and no source sets `Navigation`. The comment promises that a camera never wakes simulation by
  asking, but what keeps that true is that `CellSimulation` lists its own sources. Either show it in the panel and say
  it is only for people, or remove it. A reader now believes there is a guard.
