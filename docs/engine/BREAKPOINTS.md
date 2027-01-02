# Breakpoints

A breakpoint records what a script line saw and what it cost, every time the
line is reached. It never pauses the game. The script runs on, and Studio shows
the record.

Only Luau scripts can have breakpoints. Studio refuses one in a JavaScript or
TypeScript script and says why. See `D00106` in [DEFERRED.md](../DEFERRED.md).

## Actions

A breakpoint does one or more of these things.

| Action | Effect |
|---|---|
| Capture | Records the call stack, the locals and the upvalues |
| Profile | Measures the time and the memory of each iteration |
| Stop | Records like Capture, then ends the script with an error |

A span is a pair of lines. It measures what runs from the first line to the
second. The second line itself is not measured. Both lines must be reached by
one call of one function.

## Set one in Studio

1. Open a script and click the gutter beside a line. Click again to remove it.
2. Right-click the gutter to choose Capture, Profile or Stop.
3. To make a span, choose Start a span here on one line. Then choose End the
   span on another line.

The Debugger panel (Windows > Script) lists every breakpoint. It also sets the
hit filter:

| Filter | Meaning |
|---|---|
| Skip | Ignore this many hits first |
| Every | Then act on every Nth hit |
| Limit | Stop after this many |

Every hit is counted, also the ones a filter ignores.

You can add a breakpoint while the game runs. It works from the next time the
line is reached. Breakpoints stay after Stop. They also reach the scripts of
each Play client, so a breakpoint in a `LocalScript` works.

## Read the history

Open Windows > Script > Breakpoint History, or right-click the gutter and
choose History of this line.

- The list on the left groups the breakpoints by script.
- The History tab has one row for each iteration and one column for each local
  of the innermost function. `^` marks an upvalue.
- A bright value differs from the iteration before it of the same script
  instance. A grey one does not. Point at a long value to see all of it.
- A number has a small plot of its values over time.
- Click a row to see its full stack. Ctrl-click a second row to compare the two.
- `text` and `csv` copy or save the whole history.

The history of a run stays after Stop and is marked `(ended)`. Studio keeps the
last run of each world, for up to four worlds. It is replaced when a later run
of the same world records something and ends. A run that records nothing
replaces nothing.

## What an iteration is

An iteration starts when the line is reached. It ends at the first of these:

- The same call reaches the line again (`next hit`).
- The span's second line is reached (`span end`).
- The function returns (`returned`).
- An error leaves the function (`failed`).
- The breakpoint is removed, the thread is dropped or the run stops (`closed`).

The last turn of a loop has no next hit. It ends when the function returns, so
it also holds the work after the loop. Use a span to leave that work out.

A thread that waits is not measured while it waits. In a recursive function an
inner iteration runs inside an outer one. It is marked nested, and the totals
leave it out so that nothing counts twice.

## Read the costs

The Profile tab draws the compute time, the allocated bytes and the released
bytes of each iteration as bars. Click a bar to see the flame graph of that
iteration. Worst selects the slowest one. All shows every iteration together.
The table gives the total, mean, minimum, maximum and 95th percentile (p95).
The percentile is over the iterations that are kept. The other numbers are over
all of them.

| Cost | What it holds |
|---|---|
| compute | Time the script VM ran for the iteration, without the profiler's hooks |
| wall | Clock time from start to end, with waits and the profiler |
| profiler | Time the profiler's hooks and the captures took |
| collector | Time in garbage collection steps. Part of compute |
| steps | Calls, returns and loop turns. The same on every machine |
| allocated, allocations | Bytes and objects the script made |
| released, releases | Bytes and objects the collector freed meanwhile |
| net | Allocated less released |
| live | Bytes the VM held when the iteration ended |
| engine | The engine's own heap on the same thread |

Four points help you read them.

- **Released memory often belongs to an earlier iteration.** Garbage waits for
  the collector.
- **Compute still holds a small profiler cost.** The hooks subtract their own
  time and the time to read the clock. They cannot subtract the VM's way into and
  out of a hook. The measurement below puts that near 15 ns for each call,
  return, loop turn and allocation, and near 100 ns more for each iteration. The
  profiler row shows how much was subtracted. Compare iterations with each other
  rather than with an unmeasured run.
- **A busy computer makes compute larger.** The clock keeps running when the
  system gives the processor to another program. Compare `steps` when two runs
  must agree.
- **Engine costs need a build with the heap profiler.** A build without it shows
  `n/a`, never zero.

The flame graph does not sample. The VM reports each call, return and loop turn,
and the time between two reports goes to the function that ran. A library
function that is not an engine function counts as part of its caller. Use
`debug.profilebegin("name")` and `debug.profileend()` to name a part of a
function in the graph.

## What it costs

A run with no breakpoint has no cost. A breakpoint is written into the code of
its own line, so every other line runs as before.

- A script with a Capture or a Stop is compiled without optimisation, because
  the optimiser removes lines and locals.
- A script with only a Profile keeps its optimisation. It is compiled without it
  only when the measured line has no code of its own.
- A script with any breakpoint does not run as native code.
- `--!optimize` and `--!native` have no effect in a script with a breakpoint, because
  inlined code has no place for one. A breakpoint added to a script that already runs with
  `--!optimize 2` misses the inlined copies of its line until the script starts again.
- While an iteration is open, each call, loop turn and allocation of that VM
  does some more work.

These are the medians of five runs of a loop turn that makes one call and one
small table. The benchmark is `just bench suite.engine.scripthost.bench.breakpoints`.

| Loop turn | Time |
|---|---|
| No breakpoint | 81 ns |
| A breakpoint in another script | 84 ns |
| Inside one measured iteration | 419 ns |
| Each turn is a measured iteration | 1.09 us |
| Each turn is captured | 2.26 us |

The numbers come from a Ryzen 9 9900X under heavy load from other work. The
breakpoint code was compiled with `-O3` by hand and linked to `dev` libraries, so
a release build can differ. The first two rows are the same within the noise.
In the measured rows the reported compute time was 160 ns and 246 ns for each
turn, against 82 to 93 ns for a turn without a breakpoint.

## Limits

Everything is bounded. The panel shows how much was dropped.

| Limit | Value |
|---|---|
| Breakpoints and spans | 1024 |
| Captures kept for each breakpoint | 256 |
| Measured iterations kept for each breakpoint | 512 |
| Memory of all histories of one run | 16 MiB |
| Captures of one breakpoint in one beat | 4096 |
| Iterations open at one time | 64 |
| Call paths in one flame graph | 256 |
| Frames of one capture | 32 |
| Locals, and upvalues, of one frame | 32 |
| Entries of one table | 16, two tables deep |
| Text of one value | 256 bytes |

Each breakpoint has its own history, so a line that runs often does not push out
what a quiet line saw. When the memory limit is reached, the breakpoint that
holds the most drops its oldest iteration first. The totals still count dropped
iterations.

## Use it from a plugin

`BreakpointService` is a Luau service that exists only in Studio. In a plugin it
works on Studio's own list and on every running world. A script is given as an
instance or as its path.

```lua
local BreakpointService = game:GetService("BreakpointService")

BreakpointService:SetBreakpoint("enemy.luau", 12, { Capture = true, Profile = true, Every = 10 })
BreakpointService:SetSpan("enemy.luau", 20, 34)

for _, run in BreakpointService:GetProfile("enemy.luau", 20, 34) do
	local time = run.Totals.ComputeNanoseconds
	print(run.World, run.Count, time.Mean, time.P95, run.Totals.AllocatedBytes.Total)
end
```

| Method | Result |
|---|---|
| `SetBreakpoint(script, line, options?)` | Adds or replaces a breakpoint. `true` instead of a table means Stop |
| `SetSpan(script, line, endLine, options?)` | Adds or replaces a span |
| `RemoveBreakpoint(script, line, endLine?)` | Whether one was there |
| `SetEnabled(script, line, enabled, endLine?)` | Whether one was there |
| `ClearBreakpoints()` | Removes them all |
| `GetBreakpoints()` | A list with `Source`, `Line`, `EndLine`, `Enabled`, `Stops`, `Captures`, `Profiles`, `Skip`, `Every`, `Limit`, `Hits` and `Places` |
| `GetHits()` | The newest captures of every breakpoint |
| `GetHistory(script, line, endLine?)` | One entry for each run, with `Iterations`, `Dropped` and `Skipped` |
| `GetProfile(script, line, endLine?)` | One entry for each run, with `Iterations`, `Worst` and `Totals` |
| `GetFlame(script, line, endLine?, iteration?)` | One entry for each run, with `Nodes`. Without an iteration it holds all of them |
| `ClearHits()` | Forgets every history |
| `IsArmed()` | Whether any breakpoint is enabled |

The options are `Capture`, `Stop`, `Profile`, `Enabled`, `Skip`, `Every` and
`Limit`. An unknown option is an error.

An entry for a run has `World`, `Ended` and `Hits`. An iteration has `Hit`,
`Tick`, `Time` and `Thread`. A captured one also has `Frames` and `Changed`, the
names that differ from the iteration before. A measured one also has `Index`,
`End`, `Nested` and one field for each cost:

`ComputeNanoseconds`, `WallNanoseconds`, `ProfilerNanoseconds`,
`CollectorNanoseconds`, `Steps`, `AllocatedBytes`, `Allocations`,
`ReleasedBytes`, `Releases`, `NetBytes`, `LiveBytes`, `EngineAllocatedBytes`,
`EngineAllocations`, `EngineReleasedBytes`, `EngineReleases`.

An engine field is absent in a build that cannot measure it. `Places` is how many
loaded functions hold the breakpoint. Zero while the script is loaded means that
the line has no code.
