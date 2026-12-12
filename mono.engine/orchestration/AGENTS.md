# orchestration - module invariants

L12 server. How a server process on another machine joins a driver: a TCP
connection, a proof that both ends hold the host secret, one offer and one
answer. Above `net` for its handshake and cipher and above `parallel` for the
channel, and it links nothing else.

## What may not go in

- **`world`, and therefore placement.** The layer check would allow the edge and
  this module does not take it. Which host gets which world, how many hosts a
  driver waits for and what happens when one dies are decided by the code that
  owns worlds. `HostGate` hands an offer up and is told yes or no.
- **A host protocol.** After the answer the channel carries
  `world::HostLink`'s frames, and this module never reads one. A third message
  here is a message that belongs there.
- **Reconnecting or retrying.** A host that lost its connection lost its worlds.
  A socket that quietly came back would hide that from the supervisor.
- **Players.** A player's client arrives through `replication::Listener`, over
  `net`'s transport. Nothing here faces one.

## Nothing is believed before the proof

A listening port is reachable by anybody, so the order of these is the design:

1. **The stranger's limits come first.** `SealedChannel` holds its inner channel
   to one hello-sized frame, and one socket read of buffer, until the peer is
   established and only then widens it. An inner channel that was never limited buffers
   `ChannelSettings::Capacity`, sixty-four megabytes, for each connection.
2. **The initiator proves itself first.** The responder sends its proof only
   after checking the other one. Sending both at once is simpler, and it hands
   an HMAC under the secret to anybody who dials.
3. **The proof covers both public keys, in one order.** The key exchange alone
   stops a listener and not a relay. An HMAC over anything less than both keys
   lets a relay pass one along.
4. **The role is in the label.** Without it a reflected proof verifies.

Refuse a change that moves any of those, that compares a proof with `==`
instead of `net::quic::SameBytes`, or that tells the peer which check failed.
The log says it, rate limited, because the peer chooses how often it is written.

## The secret is random bytes

`HostSecret` is thirty-two bytes and not a string. A process that is dialled
does see the initiator's proof, so a typed password could be searched for
offline from one connection. Whatever reads a secret from a file or a flag
decodes thirty-two bytes or refuses; it does not hash a shorter one into shape.

It authenticates and never encrypts. The frame keys come from the ephemeral
exchange, which is what keeps a recorded session closed after the secret leaks.
Do not derive a frame key from it.

## A sealed frame cannot be dropped

The counter is implied by order and is not on the wire. Sealing spends one, so a
frame that was sealed and then refused by a full inner channel is kept and sent
later, and `Send` answers `Full` until it has gone. Sealing first and returning
`Full` looks equivalent and puts the two ends one apart for ever.

The inner channel is made with `SealedChannel::CarrierSettings`. One made with
the defaults is sixteen bytes too small for the largest frame, and a sealed
frame that does not fit ends the channel.

## Time is passed in, and one function waits

`HostGate::Pump` takes `now` and reads no clock, so a deadline is testable
without sleeping. `JoinDriver` and `DialHost` block and read a real clock. That
is allowed because a process calling them holds no worlds yet. Do not call
either from a driver's loop.

A name in `DialHost` goes through the operating system's resolver, which blocks
and does not take a timeout. The header says so. A numeric address skips it.

## asio stops at `src/HostSocket.cpp`

It is `VENDOR` and no public header names it. A socket leaves asio the moment it
is connected, so nothing here keeps an `io_context` alive or runs one outside
the single timed connect. No operating system is named either: an option that
exists only on some systems is tested for by its own macro.

Every listening socket goes through `parallel::KeepFromChildren`. A driver
spawns hosts, and a child holding a copy of the port keeps it taken after the
driver has gone.

## Conventions the build does not check

- `HostGate::MAXIMUM_PENDING` connections that never finish hold every place for
  `ADMISSION_SECONDS`, and an honest host waits behind them. That is a delay and
  not a breach, and the answer to it is a firewall. Do not raise the count to
  fix it.
- The sealing version in `src/SealedChannel.cpp` is bumped with any change to
  the hello, the proofs, the sealing or either message in `Join.hpp`. Nothing
  notices if it is not.
