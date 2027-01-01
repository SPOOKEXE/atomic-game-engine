# Teleports and reserved servers

How a player moves from one place to another, also when another server process holds the other place. The API is in
`docs/api/multiplayer.toml`. Try it with `scripts/demos/run-teleport.sh`.

A place is a world's name. Where Roblox has a number, this engine has text.

## Who may move a player

Only the server. A client's `TeleportService:Teleport` sends a request that names a place and no player. The game's
`TeleportService.TeleportRequested` callback answers it. A game that sets no callback refuses everything. `Processed`
starts an ordinary server teleport, and every normal check still runs.

One call moves 1 to 50 players, all of them or none. They travel in one envelope. A destination without room for the
whole group, or without a `Players` service, refuses it.

## The steps

1. The source asks the destination and keeps its player. The client hears each step: requested, started, waiting
   (after 1 second), failed, or in progress.
2. The destination rebuilds the player and answers.
3. In one process the player then moves over. In another process the client gets an address and a token, drops its
   session, dials, and presents the token.
4. The destination tells the source, which drops a client that kept its old session too. Nobody plays in two places.

`Player.OnTeleport` fires at the source with `InProgress` once the destination has accepted. For a move to another
process `PlayerRemoving` fires only when the client disconnects. A failed teleport fires `TeleportInitFailed` and the
player stays where it was.

The token is 32 random bytes, works once and is bound to the client's key.

| Wait | Seconds |
|---|---:|
| Source waits for an answer | 10 |
| The same, for a reserved server that has to start | 60 |
| Destination holds the player for the client | 30 |
| Client waits for its claim, then rejoins the source | 20 |
| Source waits for the client to leave | 32 |

A client that rejoins the source is a fresh join, so `PlayerAdded` fires again there.

## Addresses

- A destination stamps its own public address (`--host-address`, or the one the driver sees).
- A destination on the driver's machine stamps none. A source elsewhere fills the gap with the driver's address.
- A client reads an empty address as the host it is connected to.
- Only a bare IPv4 or IPv6 address is taken. A name or a port is refused, so a route cannot send a client to look up
  a name.

Portal routes follow the same rule.

## Reserved servers

A reserved server is a second copy of a place that only its access code reaches. `ReserveServerAsync` only draws a
code. The host starts with the first teleport to it.

- The world is named `Place@` and 32 hex digits hashed from the code. So `game.PrivateServerId` can be shown without
  letting anybody in.
- `--reserved-servers N` allows N at once. The default is 0, which allows none.
- `--reserved-server-idle` closes an empty one, after 60 seconds by default. The same code then starts it fresh.
- Studio starts none. A reserve fails there with the reason.

## When a server is lost

The client dials it again up to `client.reconnect-attempts` times (5), a second apart. Then it goes home: to the server
the person first asked for, with the key they pinned. Home is kept through teleports and portals. It is tried once, as
a fresh join. With 0 attempts the client stays disconnected. A connect or disconnect by hand picks a new home.

A redial is a fresh join too. The server removes a player as soon as the connection drops.

## What travels

Teleport data goes with the envelope, and the destination reads it with `Player:GetJoinData`. A loading screen
(`SetTeleportGui`) and teleport settings stay on the client. Keep large or lasting state in a DataStore.

A `UserId` is given by each world, in the order people join. It changes with a teleport and with a new run. Do not use
it to find a person's saved data again.

## Left out on purpose

- `GetPlayerPlaceInstanceAsync`: a `UserId` belongs to one world.
- `PromptExperienceDetailsAsync`: there is no catalogue to show.

[What is planned](../system-plans/session-and-social.md): accounts, tickets, parties, and a place kept for a player who
lost the connection.
