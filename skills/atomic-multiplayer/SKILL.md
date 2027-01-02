---
name: atomic-multiplayer
description: Multiplayer in the Atomic engine - hosting, joining, replication, remotes, players, teams, chat, teleports, stores, HTTP, WebSockets, bad networks and load tests. Use when a game has more than one player, keeps data or talks to another machine.
---

# Multiplayer

The server owns the world. Clients get copies of what they may see and send input, events and
the state of bodies they own. Most of the script API looks like Roblox and differs in places.

## Host and join

| You want | Use | Facts |
|---|---|---|
| Host a game | `server --game FILE --listen 7000` (`mono.server`, `Engine::replication`) | Ticks at 30 Hz (`--tick-rate`). `--max-clients` is 64. |
| Join | `client --connect HOST:PORT` | QUIC by default, one UDP port. The client retries 5 times. |
| Join from a web page | `server --page-origin ORIGIN`, `just browser`, then `/?server=HOST:PORT` (`mono.browserclient`) | Off unless an origin is named. One WebSocket on the TCP port of the same number, or WebTransport on the UDP port with `--page-webtransport` and the `&cert=` words from the server's log. See [RUNNING.md](../../RUNNING.md#the-browser-client). |
| Local test | `scripts/demos/run-local-server.sh 2` | A server and two clients. `SCENE=X.luau` picks the game. |
| LAN list | `server --advertise --session-name N`, `client --browse` (`mono.network`) | `--session-name` or `--session-id` picks one. |
| Off the subnet | `--rendezvous HOST:PORT` on both | Punches through both routers. There is no relay. |
| Private session | `--session-key SECRET` on both | 64 hex characters or a passphrase. The name stays visible. |
| Pin the server | `server --identity-key HEX`, `client --server-key HEX` | Without it a relay in the path can read everything. `--admit-key` and `--play-key` admit known clients. |
| Know a person again | `Player.UserId`, from the key the client keeps | From 2^52 up it is the same person on every server and after a restart. A smaller one is a guest's and lasts for the run. See [TELEPORTS.md](../../docs/engine/TELEPORTS.md#who-a-person-is). |
| Several machines | `--accept-hosts`, `--join`, `--remote-world` | See [RUNNING.md](../../RUNNING.md#run-one-game-on-several-machines). |

## Replication

| You want | Use | Facts |
|---|---|---|
| Visible to all | `Workspace`, `ReplicatedStorage`, `ReplicatedFirst`, `Lighting` | The net sends changes, not the whole world. |
| Server only | `ServerScriptService`, `ServerStorage`, anything under a `Script` | A `ModuleScript` a client needs goes in `ReplicatedStorage`. |
| Hide one thing | `Instance.Replicates = false`, `ReplicateDescendants = false` | Withholds it and its subtree, or the subtree alone. |
| Client-driven physics | `part:SetNetworkOwner(player)` | Unanchored only. Takes the whole jointed assembly, at most 512 parts. |
| Own character | prediction | The client predicts only its own player. Others are drawn late and interpolated. |
| Steer from the server | `Player:Move`, `SetFacingDirection`, `SetActiveCharacter`, `AddCharacter` | A player may hold several characters (`GetCharacters`). |

## Events, players, chat

| You want | Use | Facts |
|---|---|---|
| Fire and forget | `RemoteEvent` | `FireServer`, `FireClient`, `FireAllClients`. Reliable and ordered. There is no unreliable remote. |
| Question and answer | `RemoteFunction` | Set `OnServerInvoke` or `OnClientInvoke`. 1024 open questions at most. |
| Who is here | `Players`, `Player` | `MaxPlayers` 50, `RespawnTime` 5 s by default. `CharacterAutoLoads` turns spawning off. |
| Sides | `Team` under `Teams`, `Player.Team` | A `SpawnLocation` filters by `TeamColor`, matched as a `Color3` with a tolerance. |
| Text chat | `ChatService`, `ChatChannel`, `ChatMember` | Channels `General` (all write) and `System` (server writes). No `TextChatService` script API. |
| Chat window | `PlayerGui.Chat` | Starts hidden. The button in the top left, Tab or "/" shows it, and a red dot on the button marks unread messages. `Enabled = false` takes the window and the button away. |
| Server line | `ChatChannel:DisplaySystemMessage` | `SendAsync` is for clients only and answers a status string. |
| Moderate | `ChatMember.Muted`, `CanSend`, `ChatChannel.ReadOnly`, `AutoJoin` | Checked on the server. No hosted filter, block or report. |

## Teleports

`TeleportService` moves players between places. A teleport that fails leaves the player
where they were and fires `TeleportInitFailed`.

| You want | Use | Facts |
|---|---|---|
| One player, or a party to one server | `Teleport`, `TeleportAsync`, `TeleportPartyAsync` | Party of 1 to 50, all or nothing, server only. |
| A given server | `TeleportToPlaceInstance`, `TeleportToSpawnByName` | By `game.JobId`, or to a named `SpawnLocation`. |
| Private server | `ReserveServerAsync`, `TeleportToPrivateServer`, `TeleportOptions.ShouldReserveServer` | Needs `server --reserved-servers N` (default 0). Idle ones close after 60 s. |
| Carry data | `TeleportOptions:SetTeleportData`, `Player:GetJoinData`, `GetLocalPlayerTeleportData` | Data is sent, instances are not. |
| Client asks | `TeleportService.TeleportRequested` on the server | Answer `Enum.TeleportRequestDecision`; only `Processed` moves them. |
| Loading screen, progress | `SetTeleportGui`, `GetArrivingTeleportGui`, `Player.OnTeleport`, `TeleportResult` | `SetTeleportSetting` survives teleports until the client quits. |

## Stores and messages

Each call yields and returns `(value, status, version)`. Check `status`: `Ok`, `NotFound`,
`Conflict`, `OverBudget`, `Overflow` and others.

| You want | Use | Facts |
|---|---|---|
| Saved data | `DataStoreService:GetAsync`, `SetAsync`, `RemoveAsync` | Key it by `Player.UserId`. One store, no `GetDataStore`. Values up to 64 KiB. |
| Persist it | `server --datastore-root DIR` | `--datastore-environment live` (default) or `mock` use separate files. |
| Fast shared state | `MemoryStoreService:GetAsync`, `SetAsync`, `UpdateAsync(key, version, value)` | `UpdateAsync` writes only if `version` matches. No queues or sorted maps. |
| Tell other worlds | `MessagingService:PublishAsync`, `SubscribeAsync` | Never delivered to the publishing world. |
| Tell one world | `CrossWorldService:OpenChannel`, `SendAsync(world, channel, value)` | Opens at the next barrier. |

## Outside the game

| You want | Use | Facts |
|---|---|---|
| JSON, GUIDs, URL encoding | `HttpService:JSONEncode`, `JSONDecode`, `GenerateGUID`, `UrlEncode` | GUIDs repeat from run to run: not secrets. |
| Web requests | `HttpService:RequestAsync`, `GetAsync`, `PostAsync` | Server scripts only. `server --http-request HOST`. [Guide](../../docs/engine/SCRIPT_HTTP.md). |
| Sockets | `WebSocketService:Connect`, `Listen` | Returns `WebSocket` or `WebSocketServer`. `--websocket-connect`, `--websocket-listen`, `--websocket-origin`. [Guide](../../docs/engine/SCRIPT_WEBSOCKETS.md). |

## Testing

| You want | Use | Facts |
|---|---|---|
| A bad network | `--net-profile NAME[,key=value]` | `broadband`, `wifi`, `mobile`, `poor`, `congested`, `satellite`, `extreme`, `dropouts`. Put it on one end. [NETWORK_SIMULATION.md](../../docs/engine/NETWORK_SIMULATION.md). |
| Full network check | `just network-lab [clients] [seed]` | Prediction, events, teleport, failover and more. |
| Bots | `loadtest --clients 200 --port P` | Also `--travel N`. `just stress` and `just stress-motion` wrap it. |
| Measure | F4 panel (`client --net`), MCP `network_inspect`, `network_conditions` | Round trip, queue, rows behind, corrections. |

## Rules that catch mistakes

- A client write to a replicated instance raises, and what a client creates is seen by that client only. Change shared state on the server.
- A client request holds 4096 bytes of arguments and raises past it. A server push holds 64 KiB. Tables nest 16 deep.
- An event arrives after everything the server changed before it, but a part's position may be older. Send positions as arguments. [Guide](../../docs/engine/SCRIPT_REMOTE_EVENTS.md).
- An instance argument can be `nil` when it was destroyed, is out of view or is hidden.
- Never trust an argument. Check its type and range on the server.
- Server input is intent. Clients send no positions or hits for their characters, and shots have no lag compensation.
- A replay sends no HTTP and opens no sockets: those calls raise.
- Under `--!strict` pass `WaitForChild` a timeout, and cast `GetPlayers` results to `Player`.
- In a game played with no network (`client --script`), a client's chat line stays `Sending`.
- Scripts restart on a restored or moved world. Look for what already exists before building.

## Examples

- [Remotes.luau](examples/Remotes.luau) with [Remotes.client.luau](examples/Remotes.client.luau): remotes, validation, team, ownership, the size limit.
- [Stores.server.luau](examples/Stores.server.luau): data store, compare and set, messaging, the value limit.
- [Chat.luau](examples/Chat.luau) with [Chat.client.luau](examples/Chat.client.luau): system and player channels.
- [SocketEcho.server.luau](examples/needs-flags/SocketEcho.server.luau): WebSocket echo and a refused request. Needs permission flags, so it is only type-checked.

## Read next

- Demos: `Teleport` (run `scripts/demos/run-teleport.sh`), `ReplicationStress` (20000 moving parts), `StressChurn` (create and destroy load), `ServerDefault` (headless default scene), `StreamedTown` (interest and streaming).
- Modules: `net` (wire, encryption), `replication` (deltas, joins, interest), `datastore` (persistence providers), `mono.network` (discovery), `mono.server` (host program).
- [REPLICATION.md](../../docs/engine/REPLICATION.md): what is sent, in which order, and the rules a change must keep.
- [TELEPORTS.md](../../docs/engine/TELEPORTS.md): teleports over servers, groups, tokens and reserved servers.
