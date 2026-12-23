# mono.unified_tests - module invariants

One process holds every arrangement of the engine's halves, and every module's own report. It answers two questions:

- Which stage lost the world? Under `direct`, `replication::Authority::Outgoing` feeds `replication::Replica::Receive`
  with nothing between. A failure that reproduces there is above `net`. One that does not is below it: corner it in
  `mono.engine/replication/tests/Wire.hpp`.
- Do the modules agree? A claim that spans two modules has only this place, because the tiers stop either from linking
  the other.

`just unified` runs one arrangement, `just unified --all` runs all of them, and `just unified-soak` looks for heap growth
in each. `just heap-soak` is the client's, and cannot see a leak in a session or a relay.

## Arrangements

- The arrangements are the full product of transport, content and discovery. Do not prune it. The bugs are in the
  interactions: content over a lossy link is neither module's own case.
- Add an axis in `AllArrangements`, `Arrangement::Name` and the table it parses from, and nowhere else. The soak reads
  `--list-arrangements`, and `tests/Crossing.cpp` iterates the product.

## The network lab

- `netlab` runs whole games on simulated networks (`unified/NetworkLab.hpp`). `just network-lab` adds the parts that need
  real servers. [The guide](../docs/engine/NETWORK_SIMULATION.md) says what each part proves.
- A scenario asserts an outcome a player would notice. One that only reports numbers proves nothing.
- Time is the scenario's own clock, and every scenario runs twice and must end with the same digest. Do not read a wall
  clock in one, and do not walk an unordered container into the digest.
- The profile goes on the client end only.
- Its virtual clients are `loadtest`'s, so a crowd here and a crowd on a real server are the same code.
- `tests/e2e/HostFailover.cpp` drives `mono.server` from outside. It asserts what came back and never when.

## Reports and contradictions

- `unified/Reports.hpp` holds the types the modules define. Never copy fields into a local struct: a renamed field must
  break this build, where a copy keeps reporting a number nobody produces.
- An omitted module is an empty `std::optional`, not zeros. A relay that served nothing and no relay are different.
- Every `CrossCheck` finding names two modules. If it names one, move it to that module's suite.

## It uses the programs' own code

- Draw through `client::BuildReplicatedWorld` and `client::RecordReplicatedTick`, and move content through the client's
  `ContentLink` and the server's `ContentRelay`. A copy of the draw pass would prove only the copy. The cost is
  `Engine::render` on the link line of a program with no window.
- The authority registers `replication::DefaultReplicatedComponents`, the list the server and Studio Play also use. Do
  not add a local list.
- `ALLOW_TIER_ESCAPE Mono::server` is deliberate here: one process hosts a server and draws its world. It is no
  precedent for `mono.client`, which would declare its own.

## Determinism

- Settings and arrangement alone determine a run. Feed every clock from `Crossing::Now`, and keep `Settings::Workers`
  at one by default. `tests/Harness.cpp` asserts that two runs agree.
- `--seconds` is the one wall clock. It sets how many ticks run, because a heap slope is bytes per second. It never
  changes what a tick does.
- Loss is given by ordinal, never by percentage. An ordinal counts messages under `direct` and datagrams under `lossy`.
- Each stage of `Crossing::Step` opens its `ENGINE_HEAP_SCOPE`. Without it a soak blames `untagged`.
  `tests/Crossing.cpp` checks the tags.

## Reading the report

Read the columns in order. The first that stops making sense is the answer.

- `msgs` and `bytes` zero: the authority produced nothing. A component is not replicated, or nothing is dirty.
- `applied` zero: the replica refused what it got, and its counters say why. Under `direct` it cannot be loss.
- `cli-ent` below `srv-ent`: rows did not arrive.
- `drawn` below `cli-ent`: rows lack `Bounds` or `Visual`. Those cross once, in the joining snapshot.
- `drawn` equal to `cli-ent` and an empty scene: a camera problem, not replication.
- `frozen` equal to `frames-per-tick - 1`: the world steps once per tick and is not interpolated.
- `routes` zero under `relayed`: no route completed. See the relay's `refused` and `rate-dropped`.

The module reports and the contradictions follow. No contradictions is the result, and the reports are its evidence.
