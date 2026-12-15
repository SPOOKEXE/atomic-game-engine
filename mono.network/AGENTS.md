# network - module invariants

Finding a peer, and being findable. `shared` tier, above `Engine::net` and below every program. The client, the server,
the Studio and the content origin link it.

## This module ends at an endpoint

It produces an `engine::net::Endpoint` and must not grow a connection. `replication::Listener` and
`replication::Connector` own sessions. A caller reading `Directory::Listings` need not know how a row was found.

An advert carries no connection id: those belong to one connection and can rotate, while a `SessionId` lives as long as
the host. `Advert::Transports` is a hint that saves the client a refused first attempt.

## Rules inherited from `net`

- Time is passed in, never read.
- Everything from a wire is hostile. Strings are capped, enums are range-checked, trailing bytes are a refusal, and a
  frame that disagrees with itself is dropped whole.

## An advert is never a trust decision

`Listing::Joinable` filters a list for a person. Whether a peer is who it claims is checked after connecting, against
`replication::ConnectorSettings::ServerIdentity`.

## Tables are bounded, and a full one drops the new entry

`Directory::MaximumListings`, `PointSettings::MaximumSessions`, `MAXIMUM_INTRODUCTIONS`. An entry already present still
refreshes. Evicting to make room would let a flood push out the sessions somebody is looking at.

## Wire numbers are append-only

`Reach`, `Access`, `Purpose` and the rendezvous `MessageKind` cross as numbers, and so does `engine::net::WireMode`. Add
at the end only. `tests/Enums.cpp` writes the numbers by hand so that a reorder fails. The order of `Reach` is also
behaviour: `Directory` keeps the smaller value when a session arrives twice.

## Private authenticates and does not hide

Anybody on the subnet can see a private session's name. Only a holder of the `SessionKey` can join.

- `Beacon` never announces a private advert without a key.
- A browser lists a private session it cannot verify, as not joinable, so a person can learn that it exists.
- `DecodedAdvert::Authenticated` does not say why it is false. A reason would answer "is this the right key" one guess at
  a time.
- A tagged advert costs one MAC attempt per key held, and a stranger chooses how many arrive. Give a browser the keys
  for the sessions a person cares about, not every key it was ever told. A key hint in the frame would bring the oracle
  back.

## The rendezvous point holds no keys

A key there would make every operator of a point a holder of every private session's secret. So private sessions are left
out of every browse reply and are reached by their `SessionId`. The host drops a poke whose tag does not verify.

## No relay

When both routers refuse, the answer is `ReachState::Failed`. A relay costs bandwidth and operations, so adding one is a
product decision and never a hidden fallback.

## A punched hole belongs to a port

The game's socket is reachable only if the game's socket did the punching. `RendezvousClient` borrows the transport it
punches on:

- `Pump` when it owns the receive loop.
- `Deliver` when the caller owns it, as for a session's own transport. Datagrams are told apart by magic: `ATN1` for
  `net`, `ATNA` for an advert, `ATNR` for rendezvous. A new format needs its own.

## `Presence` is the only thing that opens a socket

Everything else borrows a transport and is tested over a loopback.

- A host announces from an ephemeral port and a listener binds the well-known one, so a machine can host many sessions.
- A socket that fails to open sets a `PresenceFault` and turns off only its half. The program still starts.
- Registering with a point depends on having an advert, not on `Announce`. A dedicated server registers and broadcasts to
  nobody.

## Hosts announce and never answer

No datagram from a stranger makes a beacon reply, so it cannot amplify. Asking instead would also force every host onto
the well-known port.

## Checking a change

Suites are `network.*`.
