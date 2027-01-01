# Profiling

How to measure the engine and report what was measured. Read it before adding
instrumentation, making a performance claim or building a cache.

## Builds and profilers

First-party code builds at `-O0` by default, and the `release` preset is the
one place that changes. This is deliberate: a profile should measure what the
engine does rather than what the optimiser rescued. An algorithm that is only
fast at `-O2` is a slow algorithm with a fast compiler.

Two profilers, and they are not the same thing:

- **Tracy** - the real one. `ENGINE_PROFILE(...)`, a second process, every
  thread, full history. On-demand, so it costs nothing until something attaches.
- **The F5 overlay** - the in-game frame graph, from the same macros. It has to
  work with nothing attached, on a machine that is not yours.

## The last ten frames

One frame says what is happening, not whether it is usual. The client, Studio
and the server all keep the last ten frames and read them four ways:

| Reading | What it shows |
| --- | --- |
| `raw` | The newest frame, as it was. |
| `q50` | Half of the ten cost this or less. |
| `q90` | Nine of the ten cost this or less. |
| `max` | The worst of the ten. |

| Program | Where |
| --- | --- |
| Client | The F5 overlay. `E` and `Q` step to the next and previous reading, and `F1` saves the report. The keys belong to the overlay only while it is open, and the game still sees them. `--profile-seconds` opens it too, but not with `--headless`: there it would only be part of what is measured, so ask with `--graph`. In a browser `O` opens it and `I` saves the report. |
| Studio | The frame graph panels, client and server. The same keys work while the panel has the keyboard, and the mode list and Save report button do the same. |
| Server | `server --graph` in a terminal. `E` and `Q` print the next and previous reading, and `F1` saves the report. Without a terminal, call the control tool `frame_statistics`. |

- `F1` writes one Markdown file with a section for each reading: categories,
  counts, spans, systems, counters and the heap. It goes to
  `~/Documents/atomic-game-engine/profiles/`.
- Every figure is picked on its own by nearest rank, so each is one that some
  frame really had. The spans of a `max` reading need not come from one frame,
  and need not add up to its total. Use `raw` or a snapshot to follow one frame.
  Studio draws such a reading with siblings end to end and each parent at least as
  wide as its children, so the picture can be wider than the frame. The table and
  the text about a bar give the picked figures.
- A span that did not run in a frame counts as zero there. Work done in fewer
  than half of the frames reads zero at `q50` and shows at `max`.
- Counters and systems are read over ten frames as well. The heap is sampled
  about once a second, so its ten readings cover about ten seconds.

## Flame graphs

- Put `ENGINE_PROFILE` or `ENGINE_PROFILE_CAT` around a meaningful unit of
  work. One scope feeds Tracy, the in-game `FrameGraph` and `HeapProfile`, so
  do not create a second set of timing-only instrumentation beside it.
  `ENGINE_HEAP_SCOPE` is only for work that allocates but is not worth timing.
- Bound the whole frame, including waits. A blocking display, device or worker
  wait is `Idle`, not missing time. Keep unmarked time and dropped spans visible:
  a partial flame graph must not look complete. A scope past
  `FrameGraph::MAXIMUM_DEPTH` or `MAXIMUM_SPANS` leaves its time in the parent's
  `DroppedMilliseconds`, which Studio draws as `dropped spans`, apart from
  `unaccounted`. A scope refused on another thread is counted and costs no time.
- `waiting for a core` is time in which the thread was ready and every core was busy
  with something else, often a build or another run. It is `Idle` and no work of the
  scope around it. Linux alone says so: `FrameGraph` asks in each scope of a quarter of
  a millisecond or more once a program called `SetCoreWaitsRecorded`, as Studio and the
  client do. Without it, a long block in another place each frame is the same thing.
- `precise breakdown` in the CPU FrameGraph switches between every scope and one bar for
  each system. The bar of a system then holds the time of all inside it, so the frame is
  as long either way. A scope of another category inside a system stays a bar of its own.
  The rule is `core::FoldToSystems`. A saved report always has every scope.
- The GPU frame graph holds frames that drew a world. Repaints of Studio's own panels
  are not timed. A still world is drawn for a moment when the graph opens, and then its
  last reading stays.
- Time all work on the GPU, or it shows as `unaccounted`. In a render node call
  `EnterNamedPass` before the first copy, dispatch or blit. Outside a node use
  `TimeDeviceWork`. For a command buffer of its own put a `SubmissionRange`
  (`render/src/diagnostics/SubmissionTimings.hpp`) around the work, which shows as
  `gpu <name>`.
- Say what a new scope or pass does in `mono.studio/src/SpanDescriptions.cpp`, which
  the tooltips of both graphs read. A render node gives its text by its `Summary`.
- Read a flame graph as a time-ordered hierarchy, not as a ranked bar chart.
  Use the retained history, an event-scheduler rule or a written snapshot for
  intermittent spikes. An interval average is useful for steady cost and can
  hide the single bad frame.
- `client --profile-folded PATH` writes every span under the ones around it, as Studio
  does, for `scripts/flamegraph.py`. `--profile-folded-from FRAME` leaves the frames out
  in which a scene still loads.
- Separate inclusive duration, self time and idle time. Category totals use
  self time, while the actionable share of a frame is busy time. Adding nested
  inclusive spans double-counts work.
- Profile the build whose performance is being claimed. `dev` is `-O0`; use
  `release` for shipped-cost conclusions and name the preset, backend, scene
  count and relevant runtime settings beside every reported number.

## Systems and counts

- File a scope under the system it belongs to: `Interface`, `Particles`,
  `Animation`, `Bones`, `Cloth`, `Audio`, `Weather`, `Terrain`, `Images`,
  `Portals`, or one of the broader categories. A scheduler system is `ECS` until
  `Scheduler::SetCategory` names another.
- `FrameGraph::Count` adds how much a system handled in the frame: elements,
  joints, live particles. Pass a number the code already has. It shows beside the
  system's time, so a slow system can be told from a busy one.
- Studio's frame graph has a switch per category. Click one to hide it, or shift
  click to show it alone. Hidden self time leaves the tree, its ancestors, the
  frame total and the shares. Worker time never was part of the frame total, so
  hiding it only removes its spans.

## What a demo, a server or a function costs

`just bench` lists what it can measure, each with an id. `just bench demo.island` runs one for a measured minute
after ten seconds that are left out, a big world for 30 seconds: no window, 2560x1440, at most 240 frames a second, from the demo's own camera.

- It prints and keeps frame times, GPU time by pass, the largest spans, heap by tag and its growth, card memory,
  bus traffic by label, draw calls and network bytes. All of it is for each drawn frame, or each tick of a server.
- `just bench @big` measures the big worlds, which say how fast the engine is, and `@core` adds a server and links. A set that was stopped goes on where it was.
- `just bench @affected` runs the function benchmarks that a change reaches.
- `just bench ID --against BUILD` runs a build kept with `--keep NAME` and this one in turns. `self` gives the noise.
- `just bench --page` draws the whole history as one HTML file.
- A demo below 238 frames a second is a finding, with the pass or the span to make faster.
- It is a report about one machine. Do not put it in a gate, and give the card, the clock and the load with its numbers.
- A card with little to do lowers its clock and its times grow. So no time is called a cause while the rate holds.
- Another program on the card or on the processors voids the times of a run. Its counts hold.
- A long span whose inside is short is a thread that lost its core, not work. The result says for how much of the time
  the main thread stood ready without one.
- Nothing is presented without a window, so the cost of that is not in the numbers.
- The longest frame is given twice: `longest_ms`, and `longest_own_ms` without the time the main thread stood ready
  and got no core. Judge a hitch by the second. `demo.planet.fall` is the entry for how a wood arrives.

A demo and a suite have an id by being there. To add a server, a link, a tag or a second implementation to set beside
the first, write an entry in `scripts/bench/entries.toml`. Its first lines explain the keys.

### How `just bench` judges, and why

- A number is compared only with one of the same id, scene, settings, content, preset and machine. The rest is shown,
  not judged.
- It divides by drawn frames, never by turns of the loop. A run had 10,330 turns for 1,196 frames, so a loop that only
  turned faster looked cheaper.
- A count is judged from one pair, a time from three. Between equal runs counts moved by 0 to 2.2 % and times by 3 to
  66 %. A count has changed when it moved more than its known spread and 1 %, a time when all three pairs agree, do
  not overlap and lie 3 % apart.
- A run is disturbed when another program used 5 % of the card (the desktop 25 %) or others used 3 cores, or when the
  main thread stood ready without a core for 2 %. It is measured again only when that was over in the last ten
  seconds.
- The bus counter of the card is shown and never judged, as it counts every program.
- Runs never overlap. One lock file sees to it.
- Only `--strict` ends with an error.

## What the profiler costs

- Recording a span is two clock readings and an append. Self time, category
  totals, history, rules and folding are worked out after the frame. Studio and
  the client call `FrameGraph::SetBackgroundAnalysis`, which moves that to its own
  thread. Studio averages its window and lays its panel out there too.
- With background analysis on, a reading is one or two frames old. Call
  `FrameGraph::Flush` to wait for the last one. A frame that ends while
  `MAXIMUM_PENDING_FRAMES` wait is skipped and counted, never waited for.
- Tests, a server without `--dashboard` and `--benchmark-report` runs analyse inline.

## Two builds, and what the workers did

- `just bench ID --against BUILD` sets a kept build beside this one, in turns.
- `just bench --a COMMAND --b COMMAND` does so for any two commands and reports the
  paired change. Read instructions and cycles first on a busy machine: wall time moves
  with the load, they hardly do.
- `--flag engine.jobs.occupancy=true` on any program logs a table when its pool
  stops, one line for each `Jobs` call site. `longest` near `wall` with few
  `used` threads is a bad split. A `stall` close to `join` is a worker the system
  had taken off its processor, which no split fixes. Time in no pooled dispatch
  is the serial share. `engine/parallel/Occupancy.hpp` has the same in code.

## Switches of the renderer and of crossings

`client --flags` lists every setting with its value and where it came from. Each is
set with `--flag NAME=VALUE`, in a file given to `--config`, or through the
environment, where `render.gpu-queues` is `ATOMIC_RENDER_GPU_QUEUES`. A test or
benchmark binary reads only the environment.

- `render.*` says how fast a run without a window draws, which depth format and GPU
  queues it uses, whether traced light is allowed, whether mesh deformation is timed, and where `render.probe.dir`
  writes the stages of a frame.
- `portal.trace.*` logs one part of a crossing between worlds each
  (`engine/world/PortalTrace.hpp`). The server has these too.

## Asynchronous work

- Tracy records every thread directly. `FrameGraph` owns one thread and drops
  live scopes opened elsewhere, unless the worker holds a
  `FrameGraph::TraceRecording`. It records into a `Trace` kept with the work, and
  the owner calls `FrameGraph::Splice` after the join. A single duration still goes through
  `FrameGraph::Report`, `ReportNamed` or `ReportedScope`. Do not put a lock in the
  per-scope path to make worker spans appear live.
- `Jobs::ForWorkers` records each worker by itself, so open scopes in its body and no
  trace. Below `jobs.join.assigned` stands one lane for each worker, `worker 0` and so
  on, with its worlds at the times they ran. The space before a lane is the worker
  waking up or waiting for a core. The lane that ends last is what the join waited for.
  How a lane is made, and which of its spans keep their times, is in
  `engine/core/WorkerLanes.hpp`.
- A reported span is producer work, not elapsed time on the frame-owning thread.
  It may overlap other reported work and must not be subtracted from its measured
  parent's self time. Preserve the producer's hierarchy and mark the result as
  reported so the flame graph cannot imply serial execution.
- GPU timings come from nonblocking device timestamp queries. Collect only
  completed query slots, accept that results arrive frames late and out of
  order, and report every submitted measurement exactly once. Use the `Gpu`
  category and a `gpu ` name prefix; never fold device time into CPU `Render`
  time or place a late result at a fabricated wall-clock position.
- "Async eligible" is not proof of physical overlap. Report dependency waves,
  queue transfers and the command buffers actually submitted separately. The
  SDL backend currently uses one unified queue, so its split command buffers are
  structural boundaries for a future multi-queue backend, not evidence that the
  GPU ran them concurrently.

## Allocation and byte counters

- If a path allocates, uploads, downloads or transfers memory, report byte and
  operation counts at the boundary that performs the work. Do not infer bytes
  from entity counts or treat a non-zero boolean as an allocation profile.
- CPU allocation attribution comes from the heap tag opened by every
  `ENGINE_PROFILE` scope. Add `ENGINE_HEAP_SCOPE` only where an allocation-only
  boundary would otherwise be untagged. Use bounded subsystem names, not names
  generated per entity, asset or script chunk.
- Report live bytes, live blocks, peak bytes, total allocated bytes and profiler
  overhead as different figures. Live bytes describe residency; a large total
  with flat live bytes describes churn. A leak is a sustained live-byte slope
  with a credible fit, not one scene-load step or a high allocation total.
- CPU heap sampling belongs on its one-second sampler, not in every frame.
  `--heap-report` writes the tagged tree and growth rates, and `just heap-soak`
  is the automatic slope-and-fit check. Heap hooks are compiled out of the
  shipped `release` build, so use a profiling-enabled preset or the diagnostic
  `-dev` archive and say when the hooks were unavailable.
- GPU memory counters are logical payload, not driver heap commitments. Route
  buffer, transfer-buffer and texture creation and release through the tracked
  wrappers, including mip levels and sample counts. Report live and peak bytes
  beside cumulative allocated and released bytes and resource creation counts,
  because a flat live heap can still be rebuilding a target every frame.
- Use `Metrics::Count` for a per-frame byte or operation total, and a gauge for
  a current level. Counters are drained rates; gauges are not. Read metrics to
  report them, never to steer engine behaviour.

## Memory graphs

`CPU Memory Graph` and `GPU Memory Graph` show who holds how much, as a flame graph with a
bar as wide as its bytes. They are under Profilers in Studio, below the frame graphs, and in
F9 of the client. A click on a bar zooms in and a right click goes back up. The line above
the bars is the total over the last two minutes. They read twice a second, and only while
they are seen.

| `precise breakdown` | CPU | GPU |
|---|---|---|
| Off | One bar for each system | One bar for each system |
| On | The scopes the memory was asked for in, or the components, buffers and VMs that state their size | Render targets, textures, buffers and transfer buffers, by shape, format and use |

- The system is the category of the innermost `ENGINE_PROFILE_CAT` around the allocation.
  `Engine` is no system: such a scope pays into the one around it. Give a scope the category
  of the system that owns what it makes.
- The CPU's whole is what the process has in RAM. What no figure accounts for is the bar
  `not counted`: code, stacks, the graphics driver and what the allocator keeps. On Linux a
  precise breakdown shows the files of the program and its libraries, and the shared memory,
  as bars of their own in it.
- The allocator hooks give every allocation a system, so read the CPU graph in a dev build.
  A release build has script VMs, worlds, physics, sounds and videos, and the rest is
  `not counted`.
- The GPU graph is the same in every build. Its bytes are the logical ones above. A render
  target that waits in the pool belongs to `render`.
- `mesh copies` is what the CPU keeps of every mesh. It is taken from the system and no heap tag has it.
- The heap panels stay the place for growth, peaks and leaks. A memory graph says what is
  held now.

## The dashboard in a browser

`--dashboard` shows the profilers of a running client, server or Studio as a page. It works
without a window and beside one, so a second screen can watch a full-screen game.

```sh
.cache/build/dev/client/client --script SCENE.luau --dashboard
.cache/build/dev/server/server --game SCENE.luau --dashboard-port 9000
```

The log says the address. Each program has a port of its own, so all three run at once:

| Program | Address |
|---|---|
| Server | `http://127.0.0.1:8735` |
| Client | `http://127.0.0.1:8737` |
| Studio | `http://127.0.0.1:8739` |

`--dashboard-port PORT` takes another one, and `0` a free one.

Studio needs no flag: Windows > Engine > Web Dashboard has a button that starts and stops the page, the
port, the address and a button that opens it in the browser. Studio keeps the port for the next time, but
the page is off at every start. Stopping it drops what it had recorded.

| Tab | What it shows |
|---|---|
| `live` | Time of a frame or tick, frames a second, card, memory, processor and draw calls over the last minutes, and the worlds |
| `worlds` | Every world: state, tick rate against the wanted one, tick time, owed ticks, entities, storage. A click shows its systems and components |
| `flame` | CPU and GPU flame graph of one frame, or of the last seconds merged. Horizontal or vertical, all threads or one |
| `memory` | The two memory graphs above |
| `threads` | What each thread of the process uses, and how often it lost its core |
| `worst` | The slowest frames, and what they spent the time on |
| `updates` | The update profiler |
| `GPU traffic` | What is sent to the card, by label |
| `network` | Each connection: bytes, packets, losses, round trip |
| `counters` | Every counter and gauge, with its course |
| `compare` | Two kept profiles against each other |

- The page reads what the panels read, so the figures agree. A profile can be saved for
  [speedscope](https://www.speedscope.app), for Chrome's trace viewer or as CSV.
- While the port is open the profilers run, whether or not a page looks. The section about
  [what the profiler costs](#what-the-profiler-costs) applies. Do not take a benchmark with it.
- It keeps ten minutes: at most 60 MB of whole frames, and sums of all of them. That memory is the
  `dashboard` scope in the precise CPU graph.
- Figures of threads and of cores come from `/proc`, so only Linux has them.
- The port is open to this machine alone. For a server elsewhere, forward it:
  `ssh -L 8735:127.0.0.1:8735 HOST`.

## What the card is sent and what it draws

A frame is wasted in two ways that no time by itself shows: something is sent that the card
already has, and something is drawn that nobody sees. Look for both before you make a pass faster.

### Sent for nothing

Stand still with the camera and read the bus traffic by label, in `just bench` or in Studio's GPU
Traffic panel. Only what moves by itself may be there: particles, water, a clock on a screen.
Every other label is a list that is made and sent again although nothing in it changed.

- **Keep it on the card.** What stays the same from frame to frame has a buffer that stays too, and
  the processor's copy of it stays the owner. Give each view and each picture in a view a buffer of
  its own. Two that take turns in one buffer both send everything, in every frame.
- **Send the difference.** Know what the buffer holds, by a revision or by the bytes that were sent,
  and send the ranges that differ. Do not send the whole list because one row of it is new.
- **Do not make what you will not send.** Compare the inputs first. A list that is built, compared
  and thrown away still costs the processor its time.
- **Send at one time.** Gather the changes of the frame, write them to one transfer buffer and
  record one copy pass before the first draw. A copy between two passes makes the card wait.
- **Take it as sent only once it is.** A frame that never reached the device has to send it again.
- **Do not wait for the card.** Ask whether a result is there and use the last one until it is. Work
  that depends on nothing in the frame goes to a compute pass, or to a queue of its own where the
  backend has one, and an answer that may be a frame old is spread over several frames.

### Drawn for nothing

Ask of every pass, for each kind of thing in it:

| Question | Then |
|---|---|
| Is it out of the view of *this* picture? A mirror, a cube and a shadow map have their own | Leave it out of the list |
| Is it smaller than a pixel, or than a texel of the map? | Leave it out, unless it glows, bends or has a shader of its own |
| Is it wholly behind something plain, or wholly see-through? | Leave it out, and out of passes that make pictures for it |
| Can there be any of it here at all? | Skip the whole pass, from a bound that is known before it starts |
| Does each pixel of a dear shader need all of it? | Find the answer once at low resolution, or end at the first test that settles it |
| Is it looked at only through its light, or from far off? | Draw a part of it each frame |

- A bound may be too wide and never too tight. Test it with something that just reaches in.
- The picture has to be the same. Take the noise first, the same build twice, then compare the two builds.
- Shadows, mirrors and light come from things outside the view. Cull them to their own view, not the eye's.
- Measure even what must be faster. Leaving out what lies behind walls through a depth pyramid made
  both demos it was tried in slower: the early depth test already did it for less.

### Shaded for nothing

The card shades pixels in groups that finish together, so what one pixel of a group does, all of them pay for.

- **A cut-out with a dear shader** pays for every layer it was cut from, and small cut-outs leave most of each
  group empty. Draw its depth first, by the tests alone. Then draw the colours where the depth is `EQUAL`,
  without a `discard`. Far grass and the ground under it went from 1.48 to 0.75 ms that way, and drawing the
  ground after the plants instead of before them had taken 1.78 to 1.48.
- **A dear step inside a march** is met by each pixel at another turn of the loop, and the rest wait. Let the
  march only note where, and do the dear step after it, as often for every pixel. The clouds of the wild
  demos went from 0.91 to 0.39 ms, where doing the step half as often inside the march gave 0.85.
- A pass whose time stays when its fragments and its vertex shader do nothing costs triangles. Only fewer of
  them make it faster.

### Measuring a small gain

- A card with little to do lowers its clock, and other programs share it. Run the two builds in turns,
  several times, and compare the lowest tenth of the times of the pass. Whole frames say what a player gets.
- Where times are too noisy, count: rows, draws, pixels, bytes. Put the count in the test.
- Take a shader apart by turning off one step after another. The sum of the steps is more than the
  whole, so judge each by the build in which only it is missing.

## What is updated in a frame

The frame graph says how long work took. The update profiler (`engine/core/DeltaProfile.hpp`) says that it
ran at all, how many rows it looked at and how many of those were new. It finds the third way to waste a
frame: work that is done again although nothing changed, a walk over thousands of rows for the three that
moved, and a job done once for each world where one batch would do.

It counts these places. Only the last kind needs a mark:

| Name | Rows | New |
|---|---|---|
| `ecs.written.NAME` | Writes to an observed component | Entities whose value is not the one it had before |
| `ecs.rows.moved` | Rows that were made, removed or moved to another table, by a tag for example | The same |
| `system.NAME` | Runs of a system that wrote or took over 50 us | Runs that wrote to the world |
| `render.*`, `physics.*` and other modules | What the marked place says | What the marked place says |

A system that keeps its result outside the store counts as one that found nothing new. Look at what it does
before you call that waste.

### Where to read it

- **Studio**: the `Updates` panel, under Profilers. F1 saves the report. The report that F1 saves in a frame
  graph panel has a section of it too.
- **Client**: the `Updates` tab of F9, and a section of the report that F1 writes.
- **Client and server**: `--updates-report PATH` writes it at the end, as JSON when the path ends in `.json`.
  `--updates-after SECONDS` leaves out the start (default 5).
- **`just updates ID`** runs a demo, a server or a link of `just bench` without a window and prints it.
  `just bench` lists the suspects beside its times.
- **The control tool `update_counts`** answers for a running client, server or Studio.

### The verdicts

A place is judged after 30 frames, and only while it keeps running. A tick runs in every few frames, and
that counts as keeping on.

| Verdict | It means | Then |
|---|---|---|
| `unchanged` | Found something new in 2 % of the frames it ran in, or fewer | Compare a revision first and skip the work |
| `scan` | Looks at 64 rows or more in a frame, and fewer than 5 % are new | Walk the list of what changed |
| `split` | Runs 8 times a frame or more, over fewer than 16 rows each time | Gather them, over all worlds, into one call |
| `always` | Does not say how much was new | Count its rows, or skip it when nothing changed |

A verdict is a place to look and not a fault. A test that fails cheaply may cost less than the memory that
would avoid it. Measure the time before and after.

### How to hunt

1. Stand still in a world that has finished loading, and reset the counts. Whatever still runs has to
   say why: particles, water, a clock on a screen.
2. Start with `ecs.written.*`. A component that is written again with the same value moves its version, so
   every reader that compares the version does its work again. One fixed writer quiets many readers.
   Is the writer the setter of a property? Write through `ecs::WriteField` or `ecs::EditComponent`.
3. Then `system.*`, for the systems that run and write nothing.
4. Then the marks, worst first. No mark where the time goes? Add one.
5. Move one part, then the camera, and look again. About as many rows may be new as really moved.

`just updates-audit` reads the source for the same shapes before anything runs, and `--since REF` keeps to the
files that changed since then. It guesses. The profiler decides.

### Mark a place

Mark where the work starts, after every test that could have skipped it. Say how many rows it looks at
and how many of them were new:

```cpp
if (revision == Built) return;
Built = revision;
const size_t rebuilt = RebuildMoved(chunks);
ENGINE_DELTA_ROWS("render.terrain.chunks", chunks.size(), rebuilt);
```

Not like this:

```cpp
// No path. It also stands before the test, so a skipped frame counts as work.
ENGINE_DELTA("Chunks");
if (revision == Built) return;
// Says that all of it is new, so no verdict can find it.
ENGINE_DELTA_ROWS("render.terrain.chunks", chunks.size(), chunks.size());
```

- The name is a literal in small letters, module first, with dots. It names a place in the code and never an instance.
- Use `ENGINE_DELTA` where there are no rows. Never give one count twice to be rid of a verdict.
  `just source-check` refuses that, and a wrong name (`delta-name`).
  Where the list holds only new rows to begin with, say so above the mark: `// arch-waiver delta-name: reason`.
- Off, a mark costs one relaxed load and does not work out its arguments. Pass numbers the code has already. Where the
  count costs time, ask `DeltaProfile::IsEnabled` first.
- The counts are for reports. Nothing in the engine may decide by them.

### Do only what changed

Three shapes cover most cases. Use one of them before you make a new one.

**A revision, compared before the work.** Keep the version the result was built from:

```cpp
store.Observe<Beam>(); // Once. A component nobody observes has version 0.

const uint64_t version = store.ComponentChangeVersion<Beam>();
if (version == Built) return;
```

`ComponentMembershipVersion<T>` moves only when an entity gains or loses the component.

**The rows that changed.** `EachChanged<const T>` and `ChangedEntitiesOf<T>` hold the writes since the last
`ClearChanges`. A reader that missed a clear has to look at everything once:

```cpp
if (Built < store.ComponentClearedChangeVersion<Beam>()) {
	store.Each<const Beam>(rebuild);
} else {
	store.EachChanged<const Beam>(rebuild);
}
Built = version;
```

**This holds only for a reader that runs last in a tick.** What is written after a reader is cleared before
it comes again, so one in the middle of a tick looks at everything in every tick, for as long as anything moves.
Let the fallback walk what the reader keeps, and not the world. The particle emitters did the second, and
0.26 ms a tick became 0.01 when each asked for its own parent (`ListWritten` in `effects/src/ParticleSystem.cpp`).

Neither tells of a row that is gone. `TakeMembership` (`engine/ecs/MembershipJournal.hpp`) does, and it can keep
the writes that were cleared before the reader came. When it returns `false`, look at everything.

**One batch over all worlds.** Gather in each world and do the work once: one buffer, one dispatch, one
copy pass. Cloth does this. Every sheet of every world lies in one set of buffers (`render/src/compute/ClothStage.hpp`).

**Writers decide whether the first two work.** A walk with a mutable `T &`, and `GetMutable<T>`, hand out a pointer that
the store cannot follow. From then on, readers that ask `ComponentMutationEscaped`, such as replication, compare every
row of that component in every pass. Walk `const T`, compare, and write what differs through `GetMutableImmediate<T>`.

## Faster scripts

Scripts run on one thread, as bytecode unless they ask for native code. Take a profile first:
the function that looks slow is often not the one that is.

- **Ask less.** Keep an answer instead of asking again for the same place, and leave out
  far candidates by a bound that cannot be wrong.
- **Work in numbers in a hot loop.** Copy the fields of tables and userdata to flat arrays of
  numbers, or use a `buffer`. A `Vector3` is a plain value in the VM and costs no allocation. A
  `Vector2`, `CFrame` or `Color3` that an operator returns is a new object.
- **Write the plain method.** `v:Dot(w)`, `v.Magnitude`, `Vector2.new`, `CFrame` operators and the
  other members of the value types run without a binding call when each argument is given, has the
  right type and one result is taken. That costs about half of a binding call. An alias of the
  `vector` library is for the hottest loops only: `vector.dot` costs about half of `v:Dot(w)`, and the
  Rally demo builds in the same time either way.
- **Put `--!optimize 2` in the first lines** of a module with many small local functions. They
  are then inlined, and loops with a short fixed count are unrolled. It saves 4 to 17 % of what
  was measured. An inlined function has no line in a traceback and no name in `debug.info`, so it is
  not the default.
- **Put `--!native` on the first line** of a module that computes, such as one that builds a mesh,
  or `@native` before one function. See [Native code](#native-code).
- **Give bulk work to the engine**: `math.mesh`, `math.streams` and `math.deform`. See
  [MATH.md](engine/MATH.md).

### Native code

`--!native` compiles a Luau module to machine code when it loads. `@native` does it for one
function. The answers are the same to the last bit, so a replay and a server with its clients agree
whichever of them runs native code.

| Runs native code | Stays bytecode |
|---|---|
| Server scripts, a game played in one program, Studio's Play, plugins | A client that joined a server, data packages, JavaScript |
| A CPU the backend supports: x86-64 with AVX, or ARM64 | Any other CPU |

| Loop, `bench` preset | Native against bytecode |
|---|---|
| `buffer` reads and writes, as in skinning | 9.8 times faster |
| `Vector3` methods and fields, parameters annotated | 2.2 times faster |
| Numbers | 1.9 times faster |
| `math` functions and noise | 1.4 times faster |
| `CFrame` products, tables, strings | the same |
| `Vector3` methods, parameters not annotated | 1.5 times slower |

- **Annotate the parameters** with `number`, `buffer` and `Vector3`. The backend then drops its checks
  and computes `Dot`, `Cross`, `Lerp`, `Min`, `Max`, `Magnitude` and `Unit` in place.
- Loading the whole Rally demo with `--!native` in every module takes 3.0 s of CPU time and not 4.9 s.
- Such a module compiles at level 2, so its small functions are inlined. See above for what that
  hides.
- Loading takes longer, and one runtime holds 64 MiB of machine code. A module past that runs as
  bytecode.
- A module with a breakpoint, or one that the source profiler watches, runs as bytecode.

## Caches

- An individual cache recomputes one thing when its inputs change. The Studio
  interface is rebuilt when its state changes, not every frame.
- A cascaded cache is a chain of layers. A change in one layer rebuilds it and
  every layer composed from it, and no other. The checks for one are in
  [`CODE_QUALITY.md`](CODE_QUALITY.md).
