# orchestration - module invariants

L12, server. How a server process on another machine joins a driver: a TCP
connection, a proof that both ends hold the host secret, one offer and one
answer. It links `core`, `net` (handshake and cipher) and `parallel` (the
channel).

## What may not go in

- **`world`, and so placement.** The layer check would allow the edge. Which host
  gets which world, and what happens when one dies, is decided by the code that
  owns worlds. `HostGate` hands an offer up and is told yes or no.
- **A host protocol.** After the answer the channel carries `world::HostLink`
  frames, which this module never reads.
- **Reconnecting or retrying.** A host that lost its connection lost its worlds,
  and a socket that came back quietly would hide that from the supervisor.
- **Players.** A player's client arrives through `replication::Listener`.

## Nothing is believed before the proof

Anybody can reach a listening port, so keep this order:

1. **The stranger's limits come first.** `SealedChannel` limits the inner channel
   to one hello-sized frame until the peer is established. Without the limit each
   connection could buffer `ChannelSettings::Capacity`, 64 MB.
2. **The initiator proves itself first.** Sending both proofs at once would hand
   an HMAC under the secret to anybody who dials.
3. **The proof covers both public keys, in one order.** Anything less lets a
   relay pass a proof along.
4. **The role is in the label**, or a reflected proof verifies.

Compare proofs with `net::quic::SameBytes`, never `==`. Do not tell the peer
which check failed: log it, rate limited, because the peer chooses how often it
is written.

## The secret

- `HostSecret` is thirty-two random bytes, not a string. A dialled process sees
  the initiator's proof, so a typed password could be searched for offline. Code
  that reads a secret decodes thirty-two bytes or refuses; it never hashes a
  shorter one into shape.
- It authenticates and never encrypts. Frame keys come from the ephemeral
  exchange, so a recorded session stays closed if the secret leaks.

## Sealed frames

- The counter is implied by order and is not on the wire, so a sealed frame
  cannot be dropped. If the inner channel is full, the sealed frame is kept and
  `Send` answers `Full` until it has gone. Sealing first and then returning `Full`
  puts the two ends one apart for ever.
- Make the inner channel with `SealedChannel::CarrierSettings`. The default is
  sixteen bytes too small for the largest frame, which ends the channel.

## Time and sockets

- `HostGate::Pump` takes `now` and reads no clock. `JoinDriver` and `DialHost`
  block on a real clock, so never call them from a driver's loop. A name given to
  `DialHost` also blocks in the system resolver with no timeout.
- asio stays in `src/HostSocket.cpp`, and no header names it.
  Test for an OS-specific option by its own macro, not by the system's name.
- Every listening socket goes through `parallel::KeepFromChildren`. A spawned
  host that holds a copy keeps the port taken after the driver has gone.

## Not checked by the build

- Change the sealing version in `src/SealedChannel.cpp` with any change to the
  hello, the proofs, the sealing or a message in `Join.hpp`.
- `HostGate::MAXIMUM_PENDING` stalled connections delay an honest host for
  `ADMISSION_SECONDS`. That is a delay and not a breach, and a firewall is the
  answer. Do not raise the count.

Suites: `engine.orchestration.hostsocket`, `.join`, `.sealedchannel`.
