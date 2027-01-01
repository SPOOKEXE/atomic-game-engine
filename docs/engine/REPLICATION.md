# Replication

How the server finds what changed, what it sends first, and how a client puts it together. For what a game sees, read
[servers, clients and replication](../learn/networking.md). The rules a change must keep are in
`mono.engine/replication/AGENTS.md`, and this page does not repeat them. What is still slow is in
[the plan](../system-plans/worlds.md).

## One publish

1. **Survey**, once for all clients, on the thread that owns the world. It finds the rows that changed and works out
   what is the same for everybody: their order, the code of each pose, and from a few clients on their bytes.
2. **For each client**: leave out what it may not see, add the rest to what it has not confirmed, rank, and write until
   the budget is full. Many clients are done on several threads.
3. **Seal and send.**

So a publish costs the rows that moved or are not confirmed, and not the size of the world.

### What changed

- A component with trusted change marks gives the rows that were marked.
- One that somebody holds a pointer to cannot be trusted. Its rows are signed: a hash for each row, compared with the
  last. Only rows whose bytes differ from last time are hashed.
- A large type, such as a mesh, has a `ContentRevision`. Its revision is the signature, so no row is encoded to see
  whether it changed. For the cloth demo that took 6.7 ms a tick to 0.1.

### What goes first

Each candidate gets one whole number as its rank: priority by distance from the eye, and how long it has waited. The
best are **drawn** in chunks until the budget is full, and the rest stay unsorted. The occlusion ray that may lower a
score runs only for a row that got to the front. Equal ranks go by entity and then by component.

### When a row is confirmed

A row that is not confirmed remembers which of the last 64 publications carried its present value. An answer to any of
them ends it. When only an answer to the newest counted, a late answer never matched, and ten changed rows sent 51,683
bytes a tick in place of 5,124.

## The pose lane

Where parts stand is most of the traffic, so it has a short way of its own (`replication/Poses.hpp`).

| Entry | When | What it holds |
|---|---|---|
| `Bind` | Until the client confirms it | A slot, the handle, the whole code |
| `Delta` | After that | The difference from a pose the client has confirmed, one or two bytes an axis, and the turn only if it changed |
| `Same` | The pose went back to a confirmed one | Two bytes |
| `Full` | The confirmed one is over 15 revisions old, or the part jumped | The whole code |

- The lane carries codes and never values. The client turns an entry back into the code the ordinary way would have
  sent, so the row is the same to the bit.
- A pose outside the grid of codes has none and goes as an ordinary row.
- A client says in `Applied::Lanes` that it can read the lane. Any other end gets ordinary rows.

## Attributes

They cross as the slots that changed since the revision that client confirmed. A join carries the whole table. Once the
table went whole each tick: with 5,000 instances whose attributes all change, one of three clients finished joining. Now
all three do.

## What stays home

The server draws nothing, but Studio's Play server does while a panel shows it. What a drawing machine writes on cloth,
soft bodies and limbs is left out by tag (`SuppressWhenTagged`), or 627 KB of meshes crossed each tick. An in-place mesh
whose last writer was the picture counts as unchanged.

## On the client

- A message that makes many entities makes them in one go (`Store::CreateAt` with a span). One at a time built the free
  list anew for each, 7.4 ms against 0.3 in the churn bench.
- Poses go into `SnapshotBuffer`, and the picture runs a little behind them. Once all are recorded, only bodies that
  changed are recorded again. Past a half of them a walk over all costs less.

## Measured

`bench` preset, budget of 48 KB and 48 messages a tick, `just bench suite.studio.bench.replicationstress`. An all-moving
scene always fills its budget, so what it gains is rows and not bytes.

| Scene | What | Before the lane | After |
|---|---|---|---|
| 20,000 moving, one client | Rows a tick | 2,208 | 10,970 |
| | `Authority::Publish` | 10.2 to 11.5 ms | 5.0 to 5.8 ms |
| 200 of 20,000 moving | Bytes a tick | 4,005 | 1,412 |
| 20,000 moving, four clients | `Authority::PublishMany` | 35.8 to 38.7 ms | 12.3 to 15.7 ms |
| 10,000 rows changed, three clients | `Authority::Publish` | 9,530 us | 2,794 us |
| 10 rows changed, three clients | `Authority::Publish` | 391 us | 37 us |

## Judging a change

- The same as the slow way, bit for bit: the received transforms against an ordinary replica, also through loss and
  swapped messages once the world is still (`replication/tests/PoseLane.cpp`, `ChangedRows.cpp`).
- The same bytes whatever the number of threads.
- Measure bytes a tick, `PublishMany` and `collect-replicated` in `ReplicationStress`, in a scene with few movers, and
  in Play with several clients (`--play-clients N`). Use the same build before and after.
- A step on the wire raises `PROTOCOL_VERSION`, and the ordinary way stays.

## Tried and refused

| Idea | What happened |
|---|---|
| Encoding each pose for each client inside the row path | Five times the rows, but 43 ms in place of 10.7: each confirmed row was put back into a sorted list one at a time. Rows are merged in one go now |
| Sending a pose only when a guess from its speed is wrong | In a scene where parts turn back each tick nothing is saved, and the client would show a guess and not what was sent |
| Writing received poses straight into the buffer by slot | Decoding was 0.03 to 0.78 ms of 6 to 7.6. The cost was the walk over what stands still, which is gone by another way |
| One tree for all anchored parts that move | 45.7 to 49.2 ms when all 20,000 move, because each leaves its margin each tick. Physics keeps a tree for a few loose ones and builds its grid anew when an eighth moved |
| A fast way to take back one reused handle | It never applied: each destroy puts its index out of order |
