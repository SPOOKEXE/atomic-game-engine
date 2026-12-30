# net - module invariants

L11, `shared` tier. Connection lifecycle, framing, channels, encryption, congestion, HTTP, WebSocket and TLS to public
servers. It links only `core`.

## Conventions the build does not check

- This module does not know what an entity, a component or a world is. Script calls and content bytes use the same wire
  as replication.
- Time is passed in, never read. Timeouts are something a suite states instead of waiting for, and no clock reaches a
  recorded run.
- A `Link` does no I/O. It says what to send and records what was sent, so the lifecycle is tested without a socket.
- No vendor type in a public header: no asio, `ngtcp2_` or `mbedtls_` name. All three are `VENDOR`, never
  `VENDOR_PUBLIC`.
- A `Transport` is not thread-safe. One owner, one thread.
- Loopback uses real encoding, so no configuration skips this path.

## Lifecycle

- `Connecting`, `Connected`, `Disconnecting`, `Disconnected`, one way. A reconnect is a new `ConnectionId` generation: a
  handle that can come back to life is one every caller must check again.
- Leave through `Disconnecting`. Without it a polite exit looks like a crash and costs the other end an idle timeout.
  The idle timeout also applies there, or a silent peer holds the slot.
- `CompleteHandshake` refuses a second call. A repeat is a replayed packet or two owners of one transition.

## Channels and sequences

- State is unreliable by default and events are reliable. A late position update is worse than a dropped one, because
  the next is already on its way. Do not add "reliable by default".
- The stale rule applies to unreliable traffic only. A late reliable packet is a resend and must be delivered.
- Each channel has its own sequence and its own receive window. A shared one makes a resend look like staleness.
- A channel's first packet is accepted whatever its sequence: zero is a real sequence, so the window has a flag.
- Compare sequences with `Packet::IsNewer`. The counter is 16 bits and wraps within one match.

## Budgets

- `Reserve` asks and books in one call. False means the payload did not go, and the caller must handle that. This
  module keeps no outbox, because it cannot know what a payload means.
- `SendsOverBudget` is the configured limit refusing. `SendsOverAllowance` is the path refusing. Keep them apart: raising
  a cap does not fix congestion.
- Size messages against `Packet::MAXIMUM_MESSAGE_BYTES`, which leaves room for the tag. Against `MAXIMUM_PAYLOAD_BYTES`
  a message can be built that never sends and looks like a busy link.
- Budgets reset once per tick, at the barrier.
- An oversized payload is refused and not fragmented: one lost fragment loses the whole datagram.

## Strangers

- Until a peer has answered a challenge it costs this end zero bytes, however many are outstanding. `Cookie` derives its
  answer again and never looks it up. A table of pending challenges is the target the challenge exists to remove.
- The same bargain on QUIC is a Retry (`quic::WriteRetry`, `quic::AnswersRetry`). An Initial is one spoofable datagram
  that takes a slot and a signature, so a listener holds a few unproven handshakes and asks everybody after that.
- A peer never decides how much this end holds or does. `Transport::MAXIMUM_DATAGRAMS_PER_POLL` bounds a poll and
  `quic::MAXIMUM_BACKLOG_BYTES` bounds what waits for a peer that takes nothing.
- A reply to a stranger is never larger than the question, or this end is a reflector.
- A returned cookie proves that the address received a datagram. Who may connect is decided above, in
  `replication::Listener::SetAdmission`.
- Every field is hostile in both directions. Range-check an enum byte before the cast. Refuse an unknown version: never
  negotiate down.

## Encryption

- A nonce must never repeat under one key. `Cipher` counters are private and only go forward, a moved-from `Sealer` is
  poisoned, and there is no `Sealer::FromKey`. Do not make a `Sealer` copyable to ease plumbing.
- The counter crosses whole in the header. Deriving it from the 16-bit sequence would repeat nonces.
- The packet header is the associated data. `ReliableSender` holds plaintext and a resend is sealed again, so it carries
  a current acknowledgement.
- `Opener` opens each counter once. The 16-bit packet sequence wraps within a session, so it cannot refuse a captured
  packet on its own. A resend is sealed again under a new counter, so it is never mistaken for a replay.
- No field says whether a packet is sealed, so a peer has no downgrade to ask for.
- `quic::Seal` takes its nonce from the caller. That is safe only because QUIC packet numbers do not repeat within a key
  phase. Nothing but the transport may call it. The same holds for `quic::PacketCipher`, which keeps the expanded key of
  one phase and goes with it.

## Two stacks

`quic/` stands beside the datagram stack and not instead of it. QUIC is the default, `WireMode` is the listener's choice,
and the client's fallback lands on the datagram stack. A change to one stack is a question about the other.

- `Wire.hpp` separates them by bit 7 of the first byte, for a packet from an unknown peer only. A short-header QUIC
  packet can look like a `Packet`, so it is routed by connection id first.
- Refuse the wrong stack with an answer, so the client pays a round trip and not a timeout. Both answers are stateless
  and smaller than the question.
- The QUIC stack uses BBR. A loss-based controller collapses on a lossy player link and stalls portal handoffs.
- `LinkSettings::BytesPerTick` is an operator's ceiling above either stack's congestion controller.
- In one QUIC flush, reliable control channels go before unreliable messages and `BulkChannels`. A late control message
  stalls what waits on it. A channel blocked on its window is skipped and does not end the flush.
- All flushes at one instant are one burst for ngtcp2's pacing. Its next send time is set when the clock moves on
  (`MoveTo`), and not after each flush: that held back every later flush of the tick.
- `Connection::Flush` is `Write`, which fills and seals packets and touches only its own connection, and `SendWritten`,
  which gives them to the socket. A host may run `Write` for many connections in jobs. `SendWritten` stays with the
  owner of the transport.
- `Write` adds messages to a packet until it is full, and ngtcp2 then allows no other call for that connection. Every
  way out of that loop has to close the packet first, also when a stream turns out blocked or gone.
- A packet the wire had no room for stays written and goes first on the next flush. It is never sealed again.

## Congestion and round trip (datagram stack)

- `CongestionControl` is Copa, based on delay. A loss-based window fills the router's buffer and adds that delay to every
  input.
- The decision runs once a tick, in `Link::Advance`, called immediately before `ResetBudget`. Observations only
  accumulate.
- Use the acknowledgements that already cross. Do not add a second path. They cover the reliable channel only, so the
  controller must make progress with no samples.
- Measure the round trip only from packets never resent (Karn's rule). `Held::Attempts` counts resends and starts at
  zero. A round trip of zero means unknown.

## Simulated networks

One way to make a network bad: `Conditions.hpp` holds the numbers and the profiles, `LinkConditioner` decides, and
`LossyTransport` carries it out in front of a real transport. Do not add a second.

- A profile covers both directions and goes on one end. On both ends it is twice as bad.
- The nth datagram of a direction has the same loss, duplicate, reorder and jitter for one seed, whatever the clock did.
  The queue, an interruption and the arrival time follow the clock, so they repeat only on a virtual one
  (`LossSettings::Now`). Draw every number for every datagram before anything reads the time, or this stops being true.
- Jitter keeps the order. A tick is several datagrams, and jitter that shuffled them would starve the replica's
  whole-tick acknowledgement on links no player has. `ReorderChance` is what reorders.
- Each peer has its own link. A limit shared by every client of a server is another model.
- `Send` answers `Ok` for a datagram the network took. A sender is told no more than on a real one.
- Prefer `DropNext` to a percentage in a test of one behaviour.
- `ConditionOptions` refuses a profile in a build without test hooks, and `Condition` then adds no wrapper. A shipped
  program must not have a flag that ruins its network. The developer tools pass `allowed`.
- `quic::ConnectionSettings::ScheduleSeed` seeds packet number skips and probe times, never a key or a connection id.
  Zero, the operating system's entropy, is the only value a shipped program uses.

## http/

A content protocol, not a web framework. Widening it is a security change.

- `GET`, `HEAD` and `PUT` only. Any other method is refused.
- `Content-Length` framing only. `Transfer-Encoding`, two `Content-Length` fields (even equal ones), folded headers, bare
  `LF` and absolute-form targets are refused: two parsers that read one message differently are request smuggling.
- A response without `Content-Length` is refused, or a dropped socket looks like a complete body. A `HEAD` response has a
  length and no body, so the reader passes `bodyOmitted`.
- `Message.hpp` parses spans and owns no socket. Keep the wire format testable there.
- Everything runs inside `Pump` on the caller's thread, so a handler must not block.
- Connection count, buffer size and message size all have bounds in `ServerSettings`. Timeouts count polls.
- It is for this engine's own content servers. A request to anybody else's goes through `fetch/`.
- `ReceivedBytes` and `SentBytes` are counted at the socket. Counted from parsed requests, a peer that never finishes a
  message would show as zero.

## websocket/

RFC 6455, both ends. `Frame` and `Handshake` are private and parse spans; `Hub` is the sockets, shared by `Client` and
`Server`. Fix a rule there once, not in one end.

- It is the exception to the caller's-thread rule: callbacks run on one worker thread. Nothing inside a tick may read
  what they write without a handover. No callback runs after the owner is destroyed.
- Peers are untrusted in both roles. A length is judged before a payload byte is kept, and every queue, handshake and
  close has a bound in `ConnectionLimits`. A peer that breaks a rule gets the close code for it.
- A request with an `Origin` not in `ServerSettings::Origins` gets a 403. Any web page can reach a loopback port, so the
  default admits no browser.
- `wss` is for the client only. A server that needs it stands behind a proxy.
- No extensions and no subprotocols are offered or accepted.
- Destroying a `Client` waits for a name lookup in progress. The operating system cannot abandon one.

## webtransport/

How a web page's datagrams reach the UDP port. `PageTransport` puts `Gate` around the socket when
`PageSettings::Datagrams` is set, and everything above a `Transport` stays the same.

- A session is a tunnel: one datagram of this engine's own connection in one datagram of the page's. The inner handshake
  carries all trust, so nothing may ever be decided by the outer one except whether to forward bytes. Do not map channels
  to WebTransport streams: a page has no TLS exporter, which client identity needs.
- `quic::ConnectionSettings::RawStreams` is the QUIC a browser speaks, and `TlsSettings::Certificate` its certificate.
  Nothing else may set either.
- `PageCertificate` follows from the identity seed and the week, so a server that restarts keeps the hash in its join
  link. Change one byte of what it encodes and every link in use stops working. Chrome is stricter than the standard:
  lengths in the fewest bytes, extensions present, at most 14 days.
- A client of this engine opens with an 8 byte connection id and a browser with another length. That is the only way the
  two are told apart, so `CONNECTION_ID_BYTES` cannot change alone. A browser that used 8 would be refused by the listener
  and falls back to a WebSocket.
- `Http3` reads one request and allows no dynamic table. Bytes on a page's one-way streams are thrown away. Widening it is
  a security change.
- Datagrams on the wire grow to `Transport::MAXIMUM_WRAPPED_BYTES`. What goes up stays at `MAXIMUM_DATAGRAM_BYTES`.

## fetch/, tls/ and Dial

What a script's request to somebody else's server runs on. `fetch::Client` is the requests, `tls::Trust` the certificate
authorities, and `src/Dial` and `src/Stream` the connection under them and under `websocket/`.

- There is no way to skip a certificate check, not in an option, a build or a test. A test makes its own authority. Do
  not add a mode that encrypts and verifies nothing.
- mbedTLS is named in `src/tls/` only. `quic/Tls` is separate: it pins one game server's key and knows no chain.
- `FindEndpoints` refuses what a DNS name may not lead to: loopback, link-local, multicast, unspecified, cloud metadata
  services, an IPv6 form that carries one of those, and this machine's own address on any network. The lookup happens
  once, and only the answers judged are connected to. `localhost` and a literal address are not judged.
- mbedTLS accepts two things that `tls::Session` refuses: a certificate with only a common name, and an authority with a
  name constraint that is not marked critical. Check both again when mbedTLS moves.
- `AnswerReader` parses spans and owns no socket. Conflicting lengths, a coding other than `chunked` and a cut body are
  failures. A body that ends with its connection counts as whole only after a TLS goodbye.
- A redirect is an answer and is never followed here.
- Never log a header's value or a body. They hold keys.
- `fetch::Client` hands outcomes over with `Take` and calls nobody back. Name lookups of one client run one at a time,
  so a slow DNS server delays the others.

## Checking a change

Suites are `engine.net.*`. `just peer-fuzz` covers what a script's peer sends: WebSocket frames, both halves of the
upgrade, and HTTP answers. It also covers the request a page opens a WebTransport session with. There is no NAT traversal
here (see `mono.network`), and no HTTP/3 beyond that one request.
