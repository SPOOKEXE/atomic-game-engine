# Resumable tasks

## Status

Built. `engine/parallel/Tasks.hpp` (L2) is the interface, `src/Tasks.cpp` the
scheduler and `src/Jobs.cpp` the worker pool both it and `Jobs` use. The rules a
change must keep are in [`parallel/AGENTS.md`](../../../mono.engine/parallel/AGENTS.md).

## The problem

Work that waits used to hold a thread while it waited: one thread per script
compute job, per procedural request, per mesh bake, and an extra pool for node
graphs. A worker blocked on data does nothing for anybody else, and each owner
had its own copy of the same start, cancel, collect and join code.

A task that needs data which is not there stops at that line, and its worker
takes other ready work. When the data arrives the task is queued again and any
worker continues it.

## The parts

| Part | What it is |
|---|---|
| `Task<T>` | a coroutine producing a `T`, run by whoever awaits it |
| `TaskScope` | owns every task it starts; its destructor cancels and drains |
| `Arrival<T>` | a value or failure delivered once, from any thread |
| `Countdown` | ready after N arrivals |
| `Until(ready, what)` | waits for something that cannot call back: a child process, a channel, a fence |
| `Pause`, `Yield`, `WhenAll` | a delay, a trip to the back of the queue, all of a list |

```cpp
TaskScope scope("terrain", TaskLane::Background);
Arrival<Heights> heights("heights");
auto mesh = scope.Start("terrain.mesh", [heights]() -> Task<Mesh> {
    const Heights &ready = co_await heights;   // no thread waits here
    co_return BuildMesh(ready);
});
```

A failure travels through the await that asked for the value. `Join` rethrows
the failure of the earliest started task, so the one reported does not depend on
timing. Cancelling a scope makes every wait throw `TaskCancelled`; a long
computation that never awaits reads `CancelFlag`.

### One pool, two lanes

Tasks and `Jobs` share the workers, and a `Jobs` batch goes first.

- **Frame** tasks run on any worker and are joined inside the tick that started
  them.
- **Background** tasks run on a third of the workers, at least one, so a tick
  always has the rest. Their owner polls.

A thread that joins a scope runs that scope's ready tasks and no other scope's,
then spins for 20 us and sleeps. With no workers, or under
`SetForceSerialCompute`, `Join` and `Poll` run the tasks on the owner, in the
order they were started.

### Waiting on what cannot call back

One background worker at a time watches the clock for every paused task, and
leaves as soon as there is work. `Until` asks its question again after each
interval, one millisecond unless told otherwise.

### Diagnosing a stall

A join that makes no progress for two seconds logs each task and the name of
what it waits for. `TaskScope::Waiting` returns the same list. The frame graph
gets each task name's time on other threads from `Join` or `Poll`, and the
metrics `tasks.resumed`, `tasks.stolen`, `tasks.ready` and `tasks.waiting`.

## Rules for use

- Declare the scope after the data its tasks use.
- `co_await` inside a task; never `Join` there.
- Hold no lock, profile scope or thread-local reference across `co_await`.
- Join frame work in the tick that started it. Publish background results at one
  point on the owner's thread, in the order they were asked for.
- Name tasks after the subsystem, not after the item: the name is a heap and
  profile tag and is never freed.
- A task costs microseconds to start. Below about 50 us of work, batch it or use
  `Jobs::For`.

## Who uses it

| Owner | Before | Now |
|---|---|---|
| script `ComputeJobs` | a thread per job, a channel polled each heartbeat | a task per job; the process result through `Until` |
| script `ProceduralJobs` | a thread per request | one scope per runtime |
| render `AutomaticMeshLod` | a thread per build | a task per build |
| render `ImageGraphMeshes` | `std::async` to rasterize and to free | one scope |
| render wormhole lens tables | `std::async` per table | one scope |
| render `ShaderLibrary` | a warm-up thread | a task |
| render `StartupCompilation` | `std::async` with a pumping owner | a joined task; with no workers the owner pumps between operations |
| `ang::Runner` | `AsyncPool`, its own threads | a scope per runner, bounded by `RunnerOptions::MaximumAsync` |
| client screenshots | a detached thread | a task that shutdown waits for |
| Studio world import | a member thread and a done flag | a task |

### Threads that remain

- The websocket server's workers block in the socket poll for the server's life.
- `GpuQueueBatch` keeps one thread per queue, because an SDL command buffer
  belongs to the thread that acquired it.
- `client::VideoWorker` keeps one thread for pictures and one for files. On a
  small pool the background lane is a single worker, and a file that takes a
  hundred milliseconds to open would hold up the picture.

## Measurements

`bench` preset, 24 logical and 12 physical processors, while other builds loaded
the machine, so compare within a pair. `just bench suite.engine.parallel.bench.tasks` repeats the first
table.

| Work | Blocking or joined | Tasks |
|---|---|---|
| 256 loads: 50 us, 1 ms until the data is there, 50 us | 13.4 ms | 4.2 ms |
| 192 chains of three uneven stages | 4.2 ms, a join after each stage | 2.0 ms, a task per chain |

Starting and joining an empty task takes 1.8 to 3.1 us, and suspending and
continuing one 150 to 490 ns.

### Joins inside a tick

A world tick on a pinned lane used to run its own `Jobs::For` loops alone while
the workers without a lane stood idle. They now help. Two lanes, one holding
seven eighths of a million rows (`engine.parallel.bench.contention`):

| Loops inside the lanes | |
|---|---|
| on the lane alone | 2.89 ms |
| helped by idle workers | 0.41 ms |

The handover did not get dearer. Medians of interleaved runs of
`engine.parallel.bench.dispatch`, before and after:

| | before | after |
|---|---|---|
| below the floor, inline | 52 ns | 45 ns |
| 8 empty ranges, one worker | 824 ns | 762 ns |
| 128 empty ranges, four workers | 7.4 us | 5.3 us |
| 1024 empty ranges | 272 us | 180 us |
| `ForWorkers`, 2 empty tasks | 495 ns | 472 ns |
| `ForWorkers`, 1024 empty tasks | 149 us | 10 us |

The waves of the ecs scheduler keep their joins. No system in the engine, the
client, the server or Studio registers as `Execution::ParallelReadOnly`, so no
two parallel waves follow each other and there is no idle wait between them to
remove. The uneven-chain row above is what one task per chain would buy once
there are.
