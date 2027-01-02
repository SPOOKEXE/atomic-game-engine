# Tasks that can wait

Work that waits must not hold a thread. A **task** is a C++20 coroutine: where its data is not there yet it stops, and
its worker takes other ready work. When the data arrives the task is queued again and any worker goes on with it.

The interface is `engine/parallel/Tasks.hpp` (L2), the scheduler `src/Tasks.cpp`, and `src/Jobs.cpp` the pool that
tasks and `Jobs` share. What a change must keep is in `mono.engine/parallel/AGENTS.md`.

## Which one to use

| work | use |
|---|---|
| many equal ranges, done before the next line | `Jobs::For` |
| waits for a file, a process, the card or another result | a task in a `TaskScope` |
| takes many frames | a task in a scope of the lane `Background` |
| blocks in a socket poll or a driver call for its whole life | a thread of its own, and a line [below](#threads-that-remain) |

## The parts

| Part | What it is |
|---|---|
| `Task<T>` | a coroutine producing a `T`, run by whoever awaits it |
| `TaskScope` | owns every task it starts; its destructor cancels and drains |
| `Arrival<T>` | a value or failure delivered once, from any thread |
| `Countdown` | ready after N arrivals |
| `Until(ready, what)` | waits for something that cannot call back: a child process, a channel, a fence. It asks again each millisecond unless told otherwise |
| `Pause`, `Yield`, `WhenAll` | a delay, a trip to the back of the queue, all of a list |

```cpp
TaskScope scope("terrain", TaskLane::Background);
Arrival<Heights> heights("heights");
auto mesh = scope.Start("terrain.mesh", [heights]() -> Task<Mesh> {
	const Heights &ready = co_await heights; // no thread waits here
	co_return BuildMesh(ready);
});
```

A failure travels through the await that asked for the value. `Join` rethrows the failure of the task that was started
first, so which one is reported does not depend on timing. Cancelling a scope makes every wait throw `TaskCancelled`.
A long computation that never awaits reads `CancelFlag`.

## One pool, two lanes

A `Jobs` batch goes before any task.

- **Frame** tasks run on any worker and are joined inside the tick that started them.
- **Background** tasks run on half of the workers, at least one, so a tick always has the rest. Their owner polls.

In a lane the names of scopes take turns, a task each. A thread that joins a scope runs that scope's ready tasks and
no other's, then spins for 20 microseconds and sleeps. With no workers, or under `SetForceSerialCompute`, `Join` and
`Poll` run the tasks on the owner in the order they were started. One background worker at a time watches the clock
for every paused task, and leaves that as soon as there is work.

## Rules for use

- Declare the scope after the data its tasks use.
- `co_await` inside a task; never `Join` there.
- Hold no lock, profile scope or thread-local reference across `co_await`.
- Join frame work in the tick that started it. Publish background results at one point on the owner's thread, in the
  order they were asked for.
- Name scopes and tasks after the system, by a fixed text. The name is a heap and profile tag and is never freed.

## When one hangs

A join without progress for two seconds logs each task and the name of what it waits for. `TaskScope::Waiting` gives
the same list. The frame graph gets the time of each task name on other threads from `Join` or `Poll`, and the metrics
are `tasks.resumed`, `tasks.stolen`, `tasks.ready` and `tasks.waiting`.

## What it costs

Starting and joining an empty task takes 1.8 to 3.1 microseconds, suspending and continuing one 150 to 490 ns. Below
about 50 microseconds of work, batch it or use `Jobs::For`. Measured with the `bench` preset on 12 cores that other
builds kept busy; `just bench suite.engine.parallel.bench.tasks` repeats it.

| work | threads that wait, or a join after each stage | tasks |
|---|---|---|
| 256 loads: 50 us, 1 ms until the data is there, 50 us | 13.4 ms | 4.2 ms |
| 192 chains of three uneven stages | 4.2 ms | 2.0 ms |

A world tick on a pinned lane gets help with its own `Jobs::For` loops from the workers that have no lane: 0.41 ms in
place of 2.89 for two lanes of which one holds seven eighths of a million rows.

## Threads that remain

Each of these blocks for its whole life, or must be one certain thread.

| Thread | Why it is no task |
|---|---|
| web client and websocket hub, `net/src/fetch/Client.cpp`, `net/src/websocket/Hub.hpp` | they block in the socket poll |
| page of the dashboard, `dashboard/src/Dashboard.cpp` | the same |
| one for each queue of the card, `render/src/presentation/GpuQueueBatch.cpp` | an SDL command buffer belongs to the thread that acquired it |
| two of `client::VideoWorker`, `mono.client/src/Videos.cpp` | on a small pool the background lane is one worker, and a file that takes a hundred milliseconds to open would hold up the picture |
| reader of finished frames, `core/src/FrameGraph.cpp` | `core` is below this module, and the profiler must not stand in the queue it measures |
| one job at a time of the installer, `mono.installer/src/InstallerApp.cpp` | it blocks in downloads and unpacking while the window goes on |
