# Network simulation

How to play, serve and test on a bad network, and see what it did to the game.

```sh
client --net-profile mobile
client --net-profile poor,latency-ms=250,down.loss-percent=10 --net-seed 7
studio --net-profile wifi
loadtest --clients 200 --net-profile wifi --net-profile mobile --net-profile poor
just network-lab
```

It is off until a profile is chosen. The conditions act on datagrams at one end
of the link, under every protocol, so the game above runs the code that ships.

## Which end

A profile describes both directions, and it goes on **one** end. Put it on the
client. The server takes the same options for the case where its clients are not
yours to start. Both ends with one profile make a network twice as bad.

## Profiles

| name | round trip | what it is for |
|---|---|---|
| `off` | none added | the default |
| `broadband` | 20 ms | a good home link |
| `wifi` | 40 ms, uneven | jitter and short bursts of loss |
| `mobile` | 100 ms, uneven | 1% loss, some reordering, 3 Mbit/s up and 10 down |
| `poor` | 200 ms, uneven | 5% loss, duplicates, 0.5 Mbit/s up and 2 down |
| `congested` | 60 ms and its queue | 512 kbit/s with a 48 KiB queue |
| `satellite` | 600 ms | distance |
| `extreme` | 500 ms, very uneven | 20% loss with bursts, duplicates, reordering |
| `dropouts` | 80 ms | dead for 3 s in every 20 |

They are chosen as useful tests. They are not measurements of any carrier.

After a name come changes: `mobile,latency-ms=120,down.loss-percent=5`. A key
sets both directions unless it starts with `up.` (client to server) or `down.`.

| key | sets | most |
|---|---|---|
| `latency-ms` | delay one way | 10000 |
| `jitter-ms` | extra delay for each datagram, from none to this. Those behind a late one wait with it | 10000 |
| `loss-percent` | datagrams lost one by one | 100 |
| `burst-percent`, `burst-datagrams` | how often a burst of loss starts, and its average length | 100, 10000 |
| `duplicate-percent` | datagrams that arrive twice | 100 |
| `reorder-percent` | datagrams the next one overtakes | 100 |
| `rate-kbps`, `queue-kib` | what the link carries, and what may wait for it | 10000000, 16384 |
| `interrupt-at-seconds`, `interrupt-for-seconds`, `interrupt-every-seconds` | when the link goes dead, for how long, and how often again | a day, an hour, a day |

A profile of your own goes in a file, read with `--net-profiles FILE`:

```ini
[train]
base = mobile
latency-ms = 80
interrupt-at-seconds = 20
interrupt-for-seconds = 4
interrupt-every-seconds = 60
```

`base` starts from a known profile and comes first. A file is refused whole, with
its line, on the first mistake. `docs/engine/network-profiles.txt` has
three to start from.

## What a seed repeats

`--net-seed N` picks the draws.

- **Always the same:** whether the nth datagram of a direction is lost, doubled,
  overtaken, and its jitter. Each is drawn from the datagram's number, so threads
  and timing cannot change it.
- **The same only on a simulated clock:** what a full queue or an interruption
  loses, when things arrive, and so the whole run. `netlab` works that way, and
  the same seed gives the same report.
- **Never the same:** the encrypted bytes.

A real client and server on a wall clock send different datagrams each run, so
the nth one carries something else. Assert what must hold there, not equality.

## While it runs

- **Studio:** Windows, Engine, Network. "Play network" picks a profile for the play session,
  changes any number, or interrupts the link for a moment. Without a profile a
  play session hands messages straight across, as before. With one they cross a
  real connection, which stays until Stop.
- **Client:** the network section of the debug panel shows the link and the
  simulated network.
- **Control (MCP):** `network_conditions` reads or changes the profile and
  interrupts the link. `network_inspect` returns the numbers.

## The inspector

The debug panel, Studio and `network_inspect` read one record: ten samples a
second, for the last minute.

| number | meaning |
|---|---|
| round trip, variance | as the protocol measures it, simulated delay included |
| queue | how much later than its best the link delivers now |
| lost | datagrams the protocol found missing, each way |
| by kind, by channel | messages and bytes, sent and received |
| rows, rows behind | replicated rows applied, and rows older than the newest tick |
| corrections | how often and how far the server moved the predicted body |
| simulated | what the profile did: offered, lost and why, doubled, overtaken, waiting |

## The lab

`just network-lab [clients] [seed]` runs everything and writes
`<build>/network-lab/`. It fails when something that must hold did not.

| part | what must hold |
|---|---|
| prediction | the player's body ends where the server put it, with bounded corrections |
| steering | the move a body is walked by and the place its client holds are no older than the link makes them |
| congestion | the client ends equal to the server, and the queue stays bounded |
| streaming | what is near arrives before what is far, and all of it arrives |
| interruption | the session lives through the gap and catches up |
| events | a RemoteEvent is heard after the world it was sent after, and how long it waits for that ([guide](SCRIPT_REMOTE_EVENTS.md)) |
| crowd | every client joins, each on its own kind of network, catches up, sees everybody and sees its character walk |
| teleport | every traveller between server processes arrives |
| failover | a killed host's world comes back and its players rejoin it |

`just network-scenario streaming poor,loss-percent=20` runs one part on one
network. The first seven run in one process on a simulated clock, twice each, and
also fail when the two runs differ. The last two use real servers.

## Shipping

A build without test hooks refuses the options (exit code 2) and answers
`unavailable` to a change. `loadtest`, `netlab` and Studio are developer programs
and always take them.

## Limits

- Conditions are for whole datagrams. Damaged bytes, changing addresses and path
  size discovery are not simulated.
- A delay moves when the program next polls its socket, so it is as fine as a
  frame or a tick.
- One direction holds at most 64 MiB waiting. Past that it loses datagrams, as a
  full queue does.
