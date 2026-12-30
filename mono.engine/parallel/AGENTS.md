# parallel - module invariants

L2, shared. Jobs, tasks, processes and the channel between them. It links `core`
only, and it is below `ecs` because a store records which thread owns it.

## `Jobs::For` blocks, and a task waits

`Jobs::For` is fork-join with no handle: every range finishes before it returns. A
tick stays one thing that starts and finishes, so a recorded run replays. Work
that waits, or that takes many frames, is a task in a `TaskScope`. Do not start a
thread for work that fits either one:
[`resumable-tasks.md`](../../docs/system-plans/resumable-tasks.md) lists the
threads that remain and why.

**Dispatch**

- A `For` body writes only what its own range names. That is what makes inline,
  helped and pooled runs identical.
- `For` inside `For` is safe. A dispatch that finds the pool taken drains its own
  batch, with help from idle workers.
- `ForWorkers` pins each task to a worker. Map only to workers below
  `PinnedWorkerCount()`, which counts physical cores and not threads. When it is
  zero, fall back.
- `For` still finishes if the workers go away. `ForWorkers` cannot, so `Jobs::Stop`
  must never race a dispatch.

**Tasks**

- No task starts without a scope, and do not add a way to. The scope's destructor
  cancels and drains, so declare it after the data its tasks use.
- A frame scope is joined inside the tick that started it. A background scope is
  polled, and its results are published at one point, on the owner's thread, in
  the order they were asked for.
- Background tasks take turns by the name of their scope, not by who came first. Name a
  scope after its system with a fixed text, however many scopes that system starts.
- Never `Join` inside a task, because that holds the worker. `co_await` the
  arrival.
- Hold no lock, profile scope or thread-local reference across `co_await`. The task
  may continue on another thread.
- A joiner runs its own scope's tasks and no others, so a tick never picks up
  somebody's mesh bake. Background tasks stay off the front of the pool, which the
  pinned lanes use.
- With no workers, or under forced serial compute, tasks run in the owner's `Join`
  and `Poll`. An owner that never polls never finishes there.

## Grain

- **The crossover is an amount of time, about thirty microseconds of serial work,
  and the API states it in rows.** `DEFAULT_GRAIN` suits a body that does almost
  nothing. Pass a grain when the work per index is real, with its measurement in a
  comment; `physics::INTEGRATE_GRAIN` is the example.
- **A span below `grain * MINIMUM_GRAINS` runs inline and nothing says so.** A
  system that dispatches per chunk, not per tick, runs wholly on the caller.
- A body limited by memory bandwidth tops out near 1.3x however many threads it
  gets.
- Measure with `engine.parallel.bench.dispatch` and
  `engine.parallel.bench.contention` in `bench`. Compare wide rows by interleaving
  two builds, because they wait on the slowest thread and are noisy.

## The pool

- **One pool per process, and the program starts it.** A library must not: only the
  program knows how many hosts share the machine (`WorkersPerHost`). `Start` is
  idempotent, so a second call with another count is ignored.
- `Start(0)` leaves a core for the caller, which drains ranges too.
- **`Start` and `Stop` are not thread-safe**, against each other or a dispatch. No
  lock here can fix it. The other calls are safe from any thread.
- **Never give `Pool` a destructor**, even to quiet a leak checker. Destroying a
  pool with parked workers hangs the process at exit, after its tests have passed.
- **A dispatch never waits for a worker that has not started.** Once the caller
  runs out of ranges it takes back every name nobody answered to, so a loop does
  not pay for the last sleeper the loop before it woke.
- Only the pinned workers spin before they sleep. A whole pool spinning across
  hyperthreads is slower on a loaded machine.

## Processes

- They buy crash isolation and not speed. A soft fault is caught at the world-tick
  boundary and needs no process.
- `Process` has one owner and no locks. To poll from elsewhere, move the handle.
- Do not install a `SIGCHLD` handler that reaps children anywhere in the engine.
  `waitpid` here would fail and turn every clean exit into `ExitReason::Gone`.
- `Capture` reads to the end before it waits, because waiting first deadlocks once
  the child fills the pipe. Between its fork and exec, only system calls: no
  allocation and no lock.

## Channels

- **A channel never blocks.** A full one refuses and says so. A send that waited
  would hold a job worker and stall the other worlds in the host.
- It is bounded in bytes, because frame sizes vary by a factor of a thousand.
- A closed channel still delivers what the peer already sent.
- `SocketChannel` pumps both directions on every entry point, read-only ones
  included. Otherwise half a large frame waits for a caller that is itself waiting
  for the answer.
- `SocketChannel` holds its mutex across `send` and `recv`. That is allowed only
  because both handles are non-blocking.
- **`AdoptSocketChannel` checks nothing about the peer.** Its caller bounds a
  stranger with `Channel::LimitInbound`, and `orchestration` owns the proof. No
  address, key or retry goes here.
- Keep every socket out of spawned children (`KeepFromChildren`), or a connection
  stays open after its owner closes it.

## Platform code

It lives in `src/platform/<os>/`, with `posix` as the family for everything but
Windows. Keep an `#ifdef` for an operating system out of `src/*.cpp` and
`include/`. Do not define one symbol in both `posix/` and `<os>/`: both compile,
and the link order picks the winner. Framing, buffering and backpressure stay
shared.

## Settings

This module declares `engine.jobs.workers`, `engine.serial-compute` and
`engine.jobs.occupancy`, because `core` cannot reach up to apply them.
`ConfiguredWorkers` is read by the program.

`Occupancy.hpp` counts what each dispatch did with its workers. Off, it must cost
a dispatch one load and a range one branch, so keep every reading behind
`Batch::Watched`.

## Tests

- Suites are `engine.parallel.*`. `Capture.hpp` and `Settings.hpp` have none, and
  that is a gap.
- **The runner's filter matches hidden `[.]` cases too**, in no fixed order. A case
  that changes process-wide state restores it however it exits, and a child case
  first checks that it is a child (`HasInheritedChannel`). `Pool`, `EmptyPool` and
  `ForcedSerial` in `tests/Jobs.cpp` are the helpers.
