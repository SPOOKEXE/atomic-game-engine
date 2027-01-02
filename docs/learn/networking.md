# Servers, clients and replication

This page gives an overview of who owns what in a multiplayer game, what crosses the network and
where to read more.

## The model

The server owns the world. A client holds a copy, called a replica. A client sends input, events
and the state of bodies it owns. The result comes back as state.

```text
  client A  ---- input, remote events, owned bodies ---->  server
  client A  <--- changes it may see ---------------------  (owns the world,
  client B  <--- changes it may see ---------------------   30 ticks a second)
```

```sh
server --game FILE --listen 7000
client --connect 127.0.0.1:7000
```

The default tick rate is 30 Hz (`--tick-rate`). `--replication-tick-rate` sets how often the
server sends. The default cap is 64 clients (`--max-clients`). `scripts/demos/run-local-server.sh 2`
starts a server and two clients on one machine.

The client also runs in a web page, in desktop Chrome or Edge. A server lets pages in only from the addresses it is
given: `--page-origin http://localhost:8080` for one served by `just browser`, which then joins with
`/?server=127.0.0.1:7000`. The page draws without traced light.

## What the server owns

| Thing | Rule |
|---|---|
| The tree and all properties | A client write to a replicated instance raises. What a client script creates is its own: no other machine sees it. |
| Player characters | A client sends direction, jump and possession. It sends no positions. |
| Data stores, HTTP, WebSockets | Server scripts only. |
| Teleports | The server moves players. A client can only ask. |
| Physics of a part | The server simulates it, unless `SetNetworkOwner(player)` gives it away. |

Never trust a remote argument. Check its type and range on the server.
`RunService:IsReplica` tells a script that another side owns the world.

## What replicates

| Where | Crosses to clients |
|---|---|
| `Workspace`, `ReplicatedStorage`, `ReplicatedFirst`, `Lighting` | Yes |
| `ServerScriptService`, `ServerStorage`, anything under a `Script` | No |
| `Instance.Replicates = false` | Not the instance or its subtree |
| `Instance.ReplicateDescendants = false` | Not its subtree |
| Cloth and soft body shapes | No. Each client simulates its own. |
| Script-defined ECS components | Only with the `replicated` tag |

Creating and destroying travel on a reliable channel. Property values are sent as changes, not
as the whole world. An audit finds a client with a stale value and repairs it.

## Remotes

`RemoteEvent` has `FireServer`, `FireClient` and `FireAllClients`. `RemoteFunction` asks a question
and gets an answer. Both are reliable and ordered. There is no unreliable remote.

An event arrives after the changes the server made before it. A part position can be older than
the event, so send the position as an argument. A client request holds 4096 bytes of arguments and
a server push holds 64 KiB. See [SCRIPT_REMOTE_EVENTS.md](../engine/SCRIPT_REMOTE_EVENTS.md).

## Prediction and smoothing

- A client predicts only its own player.
- It draws other bodies a little late and interpolates between updates.
- There is no lag compensation for shots.
- `SetNetworkOwner` works on an unanchored part and takes its whole jointed assembly.

## Bandwidth and interest

| Mechanism | What it does |
|---|---|
| Byte budget | Each client has a budget for each tick. The measured link sets the limit. |
| Priority | When not all rows fit, priority orders them. A value that waited long goes first. |
| Interest | In a streaming world the server sends each player the cells near them. |
| Without streaming | A player is sent everything they may see. |
| Leaving range | The client forgets the instance. It is not destroyed on the server. |

Streaming is set on `WorldStreamingService`. On a client, a far instance is `nil`, so use
`CollectionService` added signals. See
[atomic-worlds-streaming](../../skills/atomic-worlds-streaming/SKILL.md) and [HLOD.md](../engine/HLOD.md).

To test a bad link, use `--net-profile` on one end. See
[NETWORK_SIMULATION.md](../engine/NETWORK_SIMULATION.md). To measure, use the client F4 panel
(`client --net`) or `just stress`.

## Transports

| Transport | Use |
|---|---|
| QUIC | The default. One UDP port. |
| Datagram | The engine's own UDP protocol. The client falls back to it. `server --transport quic`, `datagram` or `both`. |
| WebSocket | For browser clients. `server --page-origin ORIGIN` also listens on TCP at the game port. |
| WebTransport | For browser clients, on the UDP port. Add `--page-webtransport`. The server logs what the page's address needs. |

The browser client is early. See [RUNNING.md](../../RUNNING.md#the-browser-client). A page from
another machine needs HTTPS, and a TLS proxy at the server if it uses the WebSocket.

To pin a server, set `server --identity-key` and `client --server-key`. Without this, a relay in
the path can read the traffic. `server --advertise` and `client --browse` find servers on a LAN.
`--rendezvous` reaches servers off the subnet. There is no relay.

Scripts can also open their own HTTP and WebSocket connections, but only to targets that the
server operator allows. See [SCRIPT_WEBSOCKETS.md](../engine/SCRIPT_WEBSOCKETS.md).

## Many worlds and split worlds

A world is a simulation of its own. Worlds share only messages.

| You want | Use |
|---|---|
| Messages between worlds | `CrossWorldService`, `MessagingService` |
| Shared data | `MemoryStoreService`, `DataStoreService` |
| Move players | `TeleportService` |
| A doorway to another world | `Wormhole.DestinationWorld` |
| Worlds on several machines | `--accept-hosts`, `--join`, `--remote-world` |
| One world over several processes | `--split-world` |

The host machines must have the same engine version and game. A dead host's world restarts from a
checkpoint, and its scripts run again from the top. See
[RUNNING.md](../../RUNNING.md#run-one-game-on-several-machines) and
[SPLIT_WORLDS.md](../engine/SPLIT_WORLDS.md).

## Read next

- [atomic-multiplayer](../../skills/atomic-multiplayer/SKILL.md): remotes, stores, chat, teleports.
- [Your first game](first-game.md)
