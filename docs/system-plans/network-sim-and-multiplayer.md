# Network simulation plan

Goal: a developer picks a named bad network and a seed, and plays, serves or tests on it, sees what it did to the game,
and gets the same losses again tomorrow.

**The rule that settles new cases:** conditions act on datagrams at the edge of one end of a link, below every protocol.
Nothing above the transport knows whether the network is simulated, so what is tested is what ships.

## What exists

| id | part | where | what changes |
|---|---|---|---|
| K1 | `LossyTransport`: loss, reorder and delay, inbound only, one random stream for every peer | `mono.engine/net/LossyTransport.hpp` | rewritten in place: both directions, one conditioner for each peer, profiles |
| K2 | time is an argument to `Listener`, `Connector`, `Session` and `Authority` | `mono.engine/replication` | nothing. This is what makes a virtual clock possible |
| K3 | the datagram `Session` and the default `QuicSession`, behind `SessionPort` | `mono.engine/replication` | both report link statistics |
| K4 | QUIC link counters (bytes, packets, loss) read zero on the default wire | `QuicSession` | filled from ngtcp2 |
| K5 | `TrafficBreakdown` by message kind | `replication/Protocol.hpp` | grouped by channel too |
| K6 | network rows in the client debug panel | `mono.client/src/DebugPanel.cpp` | one shared inspector for the client and Studio |
| K7 | `loadtest`: virtual clients that join, walk, travel and are judged | `mono.tools/loadtest` | each client has a profile |
| K8 | Studio play: authority and replica joined by function calls, no transport | `mono.studio/src/PlayLink.cpp` | real sessions over a conditioned loopback while a profile is on |
| K9 | `NetworkImpairment` options on the client, read by nothing | `mono.client/Options.hpp` | deleted |
| K10 | `GlobalSimulatedNetworkLatency` and its player form | `replication/SessionPort.hpp` | kept. It is a game property that holds messages back, and not a link condition |
| K11 | test hooks compiled out of a shipping build | `core::TEST_HOOKS_COMPILED` | client and server refuse a profile there |

## What a seed reproduces

| what | wall clock | virtual clock |
|---|---|---|
| loss, burst loss, duplication, reordering and jitter of the nth datagram of a link direction | yes | yes |
| loss at a full queue, loss in an interruption, arrival times | no: they depend on when each datagram was sent | yes |
| how many datagrams a whole client and server send, their sizes and times, and every value the client holds each tick | no | yes, on both wires, in one process |
| the bytes of a sealed datagram | no | no: keys and connection ids come from the operating system, and a cipher that repeated them would be broken |

The first row is by construction: each decision is a draw indexed by the datagram's number, so no thread can reorder it.
The third row was the risky one, and it holds. `engine.replication.reproduction` runs a client and a server twice for
every preset on both wires and compares datagram times, sizes and the client's rows. QUIC needed one thing for it: its
random draws come from a seed the test gives (`ScheduleSeed`), where a shipped connection asks the operating system.

A run across processes reproduces the first row only. Those scenarios assert outcomes and never equality.

## Decisions

- **One end only.** A profile names both directions and goes on one end. Both ends with one profile is a network twice as
  bad, so the lab always puts it on the client and the server flag is for a server whose clients are not ours.
- **Data.** Presets are in code, and a file of `[name]` sections adds more. Every reader (file, option, slider, tool) uses
  the same table of fields with the same limits. The file is refused whole on the first mistake.
- **Bursts** are the two-state Gilbert model with total loss in the bad state. Its two numbers can be read off a trace.
- **Bandwidth** is a rate and a byte-bounded queue that drops at the tail. No packet is held past the queue's length.
- **Shipping.** Client and server refuse the options and the tool answers `unavailable` when `ENGINE_TEST_HOOKS` is off.
  `loadtest` and Studio are developer programs and always take them. Off is the default everywhere.
- **Changing while running** keeps the datagram count, so a scripted change is as repeatable as the run.
- **Studio** keeps its direct path when no profile is on. While one is on, the same encoded messages go through a
  `Session` pair over a loopback, and time is the step count, so pausing freezes the network with the world.
- **Inspector.** One `LinkHistory` holds 10 samples a second for a minute as running totals, so any window is one
  subtraction. The panel, Studio and the `network_inspect` tool read that same object.
- **Lab.** One program, `netlab`, holds the in-process scenarios on a virtual clock. Teleports and host failure need real
  processes, so those rows drive the real server from outside with a profile on the client side.

- **No component and no script binding.** A simulated network is a property of a socket and not of a world. A game that
  could see or set it would behave differently on the network it is being tested on. People reach it through options,
  Studio, the debug panel and the control tools.

## Joins and threads

| where | owner | rule |
|---|---|---|
| conditions and the socket | the transport that wraps it | used from the thread that polls. It has no lock, as `Transport` has none |
| live change | the client frame or the server tick | control hooks already run there, so a change lands between polls |
| server shards and hosts | distributed agent | a server gives its host children the same options on their command line. Nothing else crosses |
| link history | client frame, server tick when a control port is open | written by one thread. Control reads it from the same thread |
| prediction totals | `LocalPlayerPrediction` | survive a reset of the prediction, so a teleport does not zero them |

## Slices

| id | what | done when |
|---|---|---|
| P1 | conditions, profiles, per-peer links | `engine.net.conditions`, `engine.net.lossytransport`: each condition meets its number within a stated bound, same seed same fate, a hostile profile file is refused |
| P2 | whole-run reproduction | `engine.replication.reproduction` on both wires |
| P3 | options on client, server, loadtest, live change, refusal in shipping | `engine.net.conditions` option cases, `engine.control.network` |
| P4 | inspector: link history, prediction corrections, panel, tools | `engine.replication.linkhistory`, `engine.control.network`, `client.*` contracts |
| P5 | virtual clients with a profile each, report grouped by network | `tools.loadtest.*` |
| P6 | Studio play on a profile, inspector in Studio | `studio.playlink` with conditions |
| P7 | `netlab` and `just network-lab`: the scenario matrix, each with an asserted outcome and a report beside the build | the program's own exit code, `unified.networklab` for the short matrix, `unified.e2e.hostfailover` |
| P8 | guide, example profile file | `docs/engine/NETWORK_SIMULATION.md`, and a test that parses the example |

## Scenarios

| scenario | where | must hold |
|---|---|---|
| prediction and reconciliation | in process | the body ends where the server put it, corrections are bounded, no snap on a mild profile |
| steering | in process | the server walks a body by moves, and its client holds places, no older than the link makes them |
| congestion | in process | the client ends equal to the server, and the queue stays inside its bound |
| streaming | in process | rows near the player arrive before rows far from it, and all arrive |
| hundreds of clients | in process | every client joins on its own profile, catches up, sees everybody and sees its character walk |
| reproduction | in process | the same scenario twice gives the same report |
| teleport | real servers | every traveller arrives |
| host failure | real servers | the world comes back and clients rejoin inside the deadline |

## What the lab found

Fixed, each with a regression test:

- A client whose first QUIC attempt was lost never joined a server that serves only QUIC: the datagram wire was refused
  and nothing asked QUIC again. `Connector` now does, up to five attempts in all.
- With `extreme` a crowd's client fell behind without end. A tick was up to 18 datagrams because every unanswered value
  is offered again, only a whole tick is acknowledged, so none was, and after four seconds the server sent the whole
  world again, during which nothing moved. The server now cuts the tick until it arrives, hears of the datagrams QUIC
  dropped, and gets acknowledgements that do not wait for a lost one. Fifty clients on every preset, dev build, seed 1:
  the worst was 402 ticks of a thirtieth behind and still over 90 a minute later, and is 34 now.
- The server walks a player on with the last move it has, and a lost move held back every later one until it was sent
  again. The last moves now go again in each tick, and the server counts each once. The table below has the numbers.
- A second flush in one tick sent nothing, because the pacing time was set after each flush. So each move left a tick
  late, and what was unreliable beside it was dropped. All flushes at one instant are one burst now.
- The client's answer went out before its move, and the shipped client sent a move only in the next frame. While BBR
  measures the round trip, for a fifth of a second in every five, it leaves a window of four packets. The answer took the
  last room in it, and at 240 moves a second about 27 moves of a walk waited. Both now leave in one flush, moves first,
  and fewer than three wait. Repeats leave one packet of the window free. When they filled it, the walk through
  doorways at 144 moves a second was wrong by 0.16 studs in each of 100 runs.
- A published height is rounded to 6.25 cm. With no move left to replay, a client took that rounding for a new
  misprediction every tick, and drew a standing body 0.11 studs too high. Inside the rounding the prediction stands.
- A client of another protocol version finished the QUIC handshake, and then each end dropped all the other one said. The
  handshake now names the version, and a refusal in it is sent to the peer: the client hears it in one round trip.
  Before, a server that refused a handshake said nothing. The version is 30, because repeats change what is sent.
- A body inside a doorway has the coordinates of the door it entered, and a second component says that it is inside. The
  two could go in different datagrams, so a client that lost one drew the body at the other door, 100 studs away in the
  hub. A pose and that component now go in one datagram, also when one is sent again and when the body comes out. A body
  in no doorway costs the same bytes as before. v0.27.0 has this fault too, by reading its code. In the hub with 16
  clients on four profiles it happened 56 to 94 times in each of 6 runs before, and in none of 8 runs now.
- A host that started again refused its own journal when a handoff in it was of a body that another session or world had
  named, failed the same way three times, and its world was held down for good. Any player who goes through a doorway in
  the moment its host stops could leave such a handoff behind. No player can stop the host with it. It needs a data
  store and worlds on hosts. v0.27.0 has the same line. The key of a travelling body is now left as it is.
- The load test's walker steered by the place it last heard, so on a slow and regular link it circled its goal. It now
  adds the moves the server has not answered, as a client that predicts does. See "Repeats and who steers" below.
- One slow client failed a whole run of the load test: everybody walked until the last had its doors, and then all were
  out of time. The run now stops everybody 40 s before its end, and a client that is short says so for itself.
- The load test called a body misplaced that was not. It counted from when the client heard of the crossing, and on
  `poor` that word came up to 1.6 s late. It now counts from the last tick in which the source showed the body. And a
  client that had stopped was silent, so its body walked on through the next door. It now says stop each tick, and
  measures from the door the body really took. In 614 crossings each place a client held was one the server had given
  that body, at most 0.05 studs off. Of 1158 crossings after the change the nearest was 10.6 studs inside the limit. The
  limit was never above 72 studs, and the fault it is for is 100.
- The lab's crowd stopped at fifty players, which is what a world admits unless told otherwise, and it checked that
  everybody sees everybody before a full link had brought every row. It now waits for that and says how long it took.
- Jitter used to shuffle datagrams. It now keeps their order, as a queue does, and `reorder-percent` is what reorders.

Largest correction in one walk, in studs, median and worst of seeds 1 to 8 (`netlab --scenario prediction`, dev build):

| profile | before | pacing alone | with repeats |
|---|---|---|---|
| wifi | 1.89, 2.68 | 2.15, 2.42 | 0.40, 1.84 |
| mobile | 3.09, 8.80 | 3.06, 3.22 | 0.32, 0.55 |
| poor | 9.07, 9.21 | 9.07, 9.07 | 1.07, 1.88 |
| satellite | 0.8 | 0.8 | 0.80, 0.80 |
| extreme | 3.37, 21.87 | 3.60, 24.96 | 3.33, 28.40 |

On `poor` a walk had 23.5 snaps before, 25.6 with pacing alone and none with repeats. `extreme` is no better: with
a round trip of 600 ms there is always more in flight than a repeat may add to, and a move is lost, and lost again.

What repeats cost one client, in kilobytes a second of messages with 35 bytes for each packet, without IP and UDP
headers. The first number is for walking straight and the second for turning all the time:

| moves a second | round trip | all without repeats | repeats |
|---|---|---|---|
| 60 | under a tick | 14.7 | 0 |
| 60 | 100 ms | 10.6 | 8.0 to 12.0 |
| 240 | under a tick | 58.8 | 0 |
| 240 | 100 ms | 41.7 | 5.1 to 5.6 |

At 240 moves a second and 100 ms most ticks have more in flight than a repeat may add to, so 26 to 37 of the 240 ticks
carry one. Each holds up to eight moves.

### Repeats and who steers

With repeats the hub's teleport row got worse, and the cause was the load test and not the engine. A client that steers
by the place it hears is always one round trip late. Lost moves shake it out of its circle, and repeats bring those
moves back. **Such a client, for example a bot without prediction, does worse on `satellite` when loss is repaired.** A
client that predicts does not.

Posts reached in 120 s of the lab's `steering`, mean of 12 seeds (11 for steering by what is heard on `poor`). It has
no doorway, so it settles the steering and not the door:

| profile | heard place, repeats | heard place, none | predicted place, repeats | predicted place, none |
|---|---|---|---|---|
| wifi | 153.7 | 153.2 | 171.2 | 171.0 |
| mobile | 138.5 | 137.2 | 170.9 | 171.2 |
| poor | 128.9 | 106.6 | 170.9 | 159.3 |
| satellite | 14.2 | 28.8 | 166.6 | 168.3 |

On `satellite` steering by the heard place was worse with repeats for each of the 12 seeds, and with no loss at all it
reached 1 post, with repeats or without. The predicted place on `satellite` was 1.8 posts lower with repeats, with a
standard deviation of 4.4, and lower for 9 of 12 seeds. Repeats lower the age of the move the server uses, 95th
percentile: 200 to 133 ms on `mobile`, 539 to 200 on `poor`, about 940 to 780 on `satellite`. The age of the place the
client holds does not change.

The hub, 16 clients on four profiles, five variants side by side, with the walker that steers by the heard place. Of 8
rounds 6 count; the others had a host that was started again:

| variant | crossings a run | turned back for each crossing | clients under 3 doors, of 96 |
|---|---|---|---|
| before repeats | 149 | 0.47 | 4 |
| all three: repeats, moves sent first, doorway rows together | 130 | 0.65 | 15 |
| none of the three | 150 | 0.50 | 4 |
| no repeats | 150 | 0.42 | 4 |
| no moves first | 126 | 0.55 | 20 |

The hub again, crossings of one client with the walker that predicts, 14 rounds that count of 20:

| profile | repeats | none | difference, standard deviation | p |
|---|---|---|---|---|
| wifi | 16.34 | 16.41 | -0.07, 0.80 | 0.81 |
| mobile | 15.43 | 15.14 | +0.29, 0.88 | 0.33 |
| poor | 10.02 | 9.00 | +1.02, 1.18 | 0.005 |
| satellite | 7.43 | 7.48 | -0.05, 0.72 | 0.86 |

In 7 of those rounds the old walker ran beside it and had its fault again: 17 clients under 3 doors with repeats and 5
without, of 112. The new one had none.

**Decision: repeats stay on.** The rule was set before these results: a client that predicts must do no worse with them,
within the spread, on `mobile`, `poor` and `satellite`, in the lab and in at least 6 rounds of the hub.

Seen and not explained: in the first 7 rounds a predicting client on `wifi` turned back in front of a door 0.14 times
for each crossing with repeats and 0.07 without (p 0.057; against none of the three changes 0.06, p 0.015). That is one
of about 30 comparisons, and the next 7 rounds had 0.04 against 0.04 (p 0.97).

A crowd of 200 clients, each on its own preset, passed in a release build (`netlab --scenario crowd --clients 200`, seed
1): all were playing after 59.1 s, the worst was then 112 ticks of a thirtieth behind, all were current 11.9 s later and
saw everybody 23.9 s later. The 83.0 simulated seconds took 143.8 s of a machine with 24 cores and a load of 9 to 16
from other work.

A body that came out of a slow door and fell off the island had two causes, seen in a trace on `extreme`. The far world
played everything its player had sent while the handoff hung, up to 84 studs of it in one tick, though the client had
shown the body standing in the throat. It now moves a body half a second of walking at most as it comes out. And the
crowd test's client walked on without seeing its body, with moves that gave no time. It now lets go after 1.5 seconds,
as a player would, and gives the time as a real client does. A client that falls ends and says where.

Walks of the hub on `wifi`, `mobile`, `poor` and `satellite` found two more faults, both fixed:

- A player who had come through a door lost its controls for good once the server had lost a second of ticks in total.
  Every later move was "past the horizon", 6,703 of them in one run. The server now plays such a move on its next tick,
  and takes back the wait that has built up since the first second.
- A body that began a tick inside a door was lost on its first step, put back and caught again without end, 927 times in
  one run. It now starts from the nearest point it could have come in by.

Six rounds after both (16 clients, about 2,490 crossings) had no stuck client, no refused move and no lost body.

Open:

- One client in those six rounds, on `satellite`, walked off the island: it first saw its body 2.9 s after the door had
  let it out, 49 studs on, and the edge is 44 from the door. The same happens on `extreme`, below. That its word to stop
  came too late is deduced from the times and not seen in a trace.
- On `extreme` (20 percent loss and bursts, 600 ms round trip) a connection can go nearly silent for around ten
  seconds: 3 of 12 seeds, mostly while joining. The slowest of ten clients took 33.6 s to join and about 20 s more to
  be current. QUIC's own retry and rate rules are behind it by the datagram counts. That is deduced and not proved,
  and nothing in the engine shortens it yet.
- The teleport row with 16 clients all on `extreme` is red: 3, 3 and 1 of them did not finish in three runs, against 9
  to 14 before the slow door was fixed. One client lost its connection while it joined, in all three runs. Two bodies
  walked off the island at walking speed while their clients had not seen them for up to 3.2 s. The other two ran out
  of time.
- The teleport row with a profile on every client is still red when a host is started again. That happens when it is
  more than a second late in a tick exchange, and a busy machine does it to a whole server: 6 of the 20 rounds above.
  Two servers beside each other lose a host in the same tenth of a second. That the cause is a pause of the disk or
  the scheduler is deduced from that, not proved.
- A connection on `wifi` got nearly nothing for 8 seconds, once in 730 crossings. Why is not known.
- A QUIC flush puts each message in a packet of its own, so a client's tick is about three packets. ngtcp2 can put them
  in one. That would leave more of a small window free, and is not done.

What the conditions cost, from `just bench suite.engine.net.bench.conditions` (`bench` preset, load 21 to 24): a datagram over the bare
loopback takes 141 ns, wrapped with no profile 148 ns, with delay alone 264 ns and with every condition at once 205 ns.
The last is less than delay alone, likely because a lost datagram is never handed on. Deciding a datagram's fate is 16 ns of that.

## Against the code before this work

The lab's walk on the lab's network, linked once with v0.28.0 at 986616873 and once with this work at 3db0c172c, which
does not repeat moves yet. Dev builds, seeds 1 to 8, largest correction in one walk in studs:

| profile | before, median and worst | after, median and worst | corrections in a walk, before and after |
|---|---|---|---|
| off | 0.05, 0.05 | 0.00, 0.00 | 328, 0 |
| broadband | 0.05, 0.05 | 0.00, 0.00 | 251, 0 |
| wifi | 1.84, 3.75 | 2.15, 2.42 | 219, 120 |
| mobile | 3.23, 4.80 | 3.15, 3.44 | 173, 121 |
| poor | 9.07, 12.03 | 9.07, 9.08 | 156, 136 |
| extreme | 26.93, 39.86 | 3.20, 24.96 | 32, 111 |

The worst walk is better on every profile that loses packets. The median on `wifi` is worse, 2.15 where it was 1.84.
The program for this was a copy of the scenario with its own counter, because the old code has neither, and it is not
kept. v0.27.0 was not measured.

## Costs to measure

Nanoseconds for each conditioned datagram and for a wrapped socket with no profile (`just bench suite.engine.net.bench.conditions`),
and the wall time and datagrams of the matrix, which the lab writes in its report.

## Limits

A direction's queue is at most what `ConditionFields` allows, a profile file 64 KiB and 64 profiles, a history 600
samples. Conditions are per datagram: path MTU, corruption, NAT rebinding and address changes are not simulated.

## Non-goals

Replaying a sealed capture. Shaping traffic of other programs. A packet model of a real carrier: presets are useful
tests, not measurements.
