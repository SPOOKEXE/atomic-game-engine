# AGENTS.md - how AI contributes to this engine

This project uses AI models heavily and deliberately. That is a stated part of
the development cycle, not an embarrassment to be managed. What follows is how
to do it without the codebase turning into something nobody can maintain.

This file is policy. Each module has its own `AGENTS.md` carrying the
invariants specific to that module, and those are the ones that catch real
mistakes. **Read the module's `AGENTS.md` before changing anything in it.**

NEVER ADD AGENT AS CO-AUTHOR CREDITS OR GENERATED FOOTERS.

NEVER INCLUDE "grug" OR MODEL NAMES IN COMMIT MESSAGES.

NEVER USE EM-DASHES.

---

## RULES!

- Cannot edit AGENTS.md
- Cannot edit CLAUDE.md
- Cannot edit CONTRIBUTING.md
- Cannot edit README.md
- Cannot edit CODE_DOCUMENTING.md
- Cannot edit CODE_FORMAT.md
- Cannot edit CODE_QUALITY.md
- Cannot edit CODE_BAD_PRACTICES.md

Do NOT put random crap in these documents.
These are critical to AI operations.

## Exceptions

- Important changes (of which will be verified)

---

Build ccache note:
1. "The plugin agent cleared 8.4 GB of ccache entries because the cache was full and the build stopped." this is likely a cache miss bug. If it is NOT a cache miss bug, increase until satisfied and see the difference. If it consumes gigabytes, it is likely a cache miss bug and will need to be debugged and fixes.
2. Found one: GCC writes different `.gch` bytes on every compile, so each PCH rebuild re-stored every object in its target. GCC + ccache now builds without PCH (see `CMakeLists.txt` launcher block). To find the next one, use `just cachemiss` (`mono.tools/cachemiss`).
3. To see which sources are compiled twice in one tree, or apart in every preset, without building anything, use `just build-overlap` (`mono.tools/buildoverlap`).

---

## MCP Servers

### codegraph (https://github.com/colbymchenry/codegraph#cli-reference)

Use `codegraph init` to index the codebase in a terminal.
Use `codegraph sync` to update your codebase index.
Use codegraph mcp tools to search codebase more effectively.

---

## Read these first, in this order

1. This file.
2. The `AGENTS.md` of every folder you are about to touch -
   `mono.engine/<module>/`, `mono.client/`, `mono.server/`, `mono.tools/`,
   `mono.vendor/`.
3. [`docs/CODE_FORMAT.md`](docs/CODE_FORMAT.md) - how the code looks.
4. [`docs/CODE_DOCUMENTING.md`](docs/CODE_DOCUMENTING.md) - where a comment ends
   up once `just docs` has run, and the tags that are available.
5. [`docs/CODE_QUALITY.md`](docs/CODE_QUALITY.md) - the checklist a change is
   reviewed against.
6. [`docs/CODE_BAD_PRACTICES.md`](docs/CODE_BAD_PRACTICES.md) - avoid these practices
7. `ROADMAP.md` - what version we are on, and therefore what is in scope.

[`RUNNING.md`](RUNNING.md) is the reference for running anything - the client,
the server, one test suite, the tools. Read it before inventing a command line.

[`.claude/`](.claude/README.md) holds the skills and workflows checked in for
this repository - `/run-checklist` before a pull request, `/new-module` when
adding a module. They sit under these rules rather than beside them: a skill changes how
something is approached, not whether the layer stack applies.

Skipping step 2 is the most common way to produce a change that compiles,
passes, and is wrong.

---

## Versioning

Versions are `v[major].[minor].[patch]`. Everything before `1.0.0` is a
pre-release with no compatibility promise.

The number lives in one file, [`VERSION`](VERSION), and everything derives from
it - the build, the artifact names, and `--version` on any program:

```console
$ client --version
client 0.22.0
```

See [`docs/RELEASING.md`](docs/RELEASING.md) for what each number means and how a
release is cut, and [`ROADMAP.md`](ROADMAP.md) for what is in each one.

---

## Releases

Pushing a `vX.Y.Z` tag builds the `release` preset on Linux, Windows and macOS
and publishes what it built to the GitHub releases page:

- **Linux:** a `.tar.gz` of all four programs, plus an `.AppImage` each for the
  client and the studio
- **Windows:** a `.zip` of all four programs as executables.
- **macOS:** a `.tar.gz`, unsigned and untested

Development builds and media are in the discord server below.

---

## Benchmarks

There are `just` jobs for benchmarking.

Do NOT write benchmarks to file.

If you are creating new benchmarks, add a `just` job for that benchmark.

Ensure benchmark outputs are under where the builds are.

---

## Hooks

A benchmark, test, data factory or MCP client reads a pipeline (render,
physics, replication) through a **hook**: a named boundary that appends an
owned value record to a bounded per-world ring. The plan, the families and
what exists so far are in
[`docs/system-plans/engine-hooks.md`](docs/system-plans/engine-hooks.md).

**Add a hook** when you add a pipeline stage, or when a benchmark or test
needs to read pipeline state:

- Name it `<family>.<boundary>` (`physics.pre-solve`, `render.shadow`,
  `test.frame-batch-submit-failure`). The string is the identity; enums stay
  process-local.
- Pick its family: data factory, render pipeline, physics pipeline,
  replication pipeline or test. The family decides the compile gate and the
  runtime switch, so test hooks never ship in `release` and a live server
  enables only what a connected consumer asked for.
- Record copies after the work: names, counts, timings, an availability mask.
  No pointers, no callbacks on the solver or render thread, and nothing reads
  a record to decide what the engine does.
- List it in the registry and run its check (`just render-hooks-check` today,
  see the plan for the shared `docs/hooks.toml`).
- Cover it in the module's suite and read it from the benchmark that needed it.

A benchmark or test that includes a module's `src/` header or calls
`Metrics::Get` to read pipeline state is the gap a hook closes: add the hook
and port the reader.

---

## The six rules

### 1. The layer stack is not negotiable

Every module sits at a height, and **a layer may see every layer below it and
none above it.** [`docs/CODE_ARCH.md`](docs/CODE_ARCH.md) is the map: the stack,
the tiers, the dependency rule and what is allowed to cross it.

**Two checks, and they catch different things.** The tier rule is enforced by
`mono.build/MonoLibrary.cmake` at configure time, which fails the build with the
offending edge named - that is client, server and shared. The *layer* rule is
enforced by `mono.tools/architecture/CheckTargetGraph.cmake` under `just
test-architecture`, which reads the `layer` on every module in
`expected_graph.json` and refuses an edge that does not run downward. Until v0.19
only the first existed and this paragraph claimed both.

**Sideways is allowed only where it is named.** Three edges in this repository
run to a module at their own layer, each for a reason written beside it, and
each listed in that module's `lateral` array. Adding a fourth is a diff a
reviewer sees rather than a rule quietly widening.

If a change needs an edge either check refuses, that is the design telling you
something. The fix is almost never `ALLOW_TIER_ESCAPE`.

### 2. The ECS owns the storage

A module does not keep private vectors or dirty flags for data another module
also reads. Two copies of the same fact drift apart the first time one of them
is updated inside a branch, and the resulting bug reproduces about once a week.

### 3. Nothing crossing a world boundary is a pointer

This is what keeps thread-per-world and process-per-world interchangeable.
Everything crossing is a message carrying a copy. One shared pointer added
because "it is only threads today" ends the process option permanently, and the
thing that ended it is invisible.

### 4. A name crosses boundaries. A number does not

Anything that has to survive a save file, a wire format, a manifest or a rename
of the file it was declared in is identified by its **string**. Ids derived from
declaration order are not stable - reorder two `add_subdirectory` lines and
every saved reference points somewhere else, silently.

Inside one process a string is the wrong thing to compare with, so `core::Name`
interns once and hands back a dense counter. Construction is a hash lookup;
everything after is an integer compare. Serializing `Name::Id()` undoes the
whole point of the type.

### 5. Work inside a tick may be parallel. Work across ticks may not

`Store::EachParallel` and `Jobs::For` both block until done, so a tick stays one
thing that starts and finishes and a recorded run still replays. A result that
lands a tick later on a slower machine is a desync.

Parallel is also not free: below a crossover it is *slower*, and the crossover
is higher than it looks. Measure in `release`, and put the number in a comment.

### 6. A rule the build does not check is documentation

If you introduce a constraint, either make the build enforce it or write down
in the relevant `AGENTS.md` that it is a convention. Do not leave a third
category of rules that exist only in somebody's memory.

---

## What a good change looks like here

**Finish the thing.** A feature that is half-added is worse than one not
started, because the next person cannot tell which half is intentional. If you
run out of room, leave the codebase in a state that builds and passes, and say
plainly what is missing.

**Write the test with the code, not after it.** Every `mono.X` folder carries
its own `tests/` - `mono.engine/<module>/tests/`, `mono.client/tests/`,
`mono.server/tests/`, `mono.tools/<tool>/tests/`. There is no central test
directory, because a test belongs with the thing it tests and moves when that
moves. `TEST_SUITE_ID` is hand-declared; the file set the runner uses is
derived, so you do not maintain a list.

**Every public header is covered by a suite, and the suite is usually named
after it.** One test file per header is the default, because a suite is one
file and that is the granularity the runner re-runs at - so a narrow suite
means a narrow re-run. That is measurable rather than theoretical: while
`Vector3`, `Color3` and `CFrame` shared one `Types.cpp`, touching `Color3.hpp`
re-ran all three plus everything downstream. Split, it re-runs two suites.

Three cases depart from the default deliberately:

- A type with no behaviour of its own is covered where it is used.
  `Entity.hpp` is a handle, and `Store.cpp` exercises it.
- A program's own headers are covered by the suite that drives them, because
  testing them apart from the loop that runs them tests nothing. `Client.hpp`
  and `Scene.hpp` are covered by `SceneTick.cpp`; `Simulation.hpp` by
  `Server.cpp`.
- **A header needing a GPU has no unit suite.** `Renderer.hpp` is the only one,
  and it is checked by running the client rather than by a test. Do not add a
  mock renderer to close the gap on paper.

Anything else without a suite is a gap, not a convention.

**Two kinds of suite: unit and end-to-end.**

- **Unit** suites check one part, one file per header as above. Keep them lean.
- **End-to-end** suites live in `<module>/tests/e2e/<Goal>.cpp`, declare
  `TEST_SUITE_ID("<prefix>.e2e.<goal>")` and `TEST_TIER("e2e")`, and run with
  `just test-e2e`. Each drives a whole system through one goal and checks many
  features on the way. Overlap is fine when goals differ: wormholes have one
  for travelling through, one for travelling along the rim without entering,
  and one for sitting in the middle. An e2e suite is never also `"fast"`.

**How to write a test:**

- **One case, many checks.** Build the setup once and assert the behaviours in
  sequence. Use `SECTION`s only when a check truly needs fresh setup. Ten tiny
  cases on one feature is one case.
- **Test behaviour a caller sees.** No getter-returns-setter, constant-equals-
  itself, or default-field cases. No "does not crash" case when another case
  drives the same path with real assertions.
- **Do not duplicate.** Before adding a case, check no other case already
  asserts the same thing on the same path.
- **Keep the cases that matter.** Error paths, bounds checks on untrusted input,
  and the behaviour a fixed bug pinned. Do not keep a test that only asserts a
  deleted feature stays deleted.
- **Be deterministic.** Compare simulated floats with `WithinAbs`/`WithinRel`
  and a one-line reason for the epsilon, never `==`. Use fixed timesteps or
  step counts, never wall clock or `sleep`. Seed every random source, including
  lossy transports. Assert results that do not depend on thread or job order.
  A test must pass the same alone, in any order, and run three times over.
- **Deleting a suite?** Grep its id in every `TEST_DEPENDS` and fix them.

**Run the test tier that fits the moment.** Plan a test's cost as well as what it
covers: cheap, fast suites carry the day-to-day loop, and longer validation
waits for the pull request. Even the pull-request tier must stay fast to run,
so a case that takes minutes is fenced off rather than paid on every push.

| When | Command | What runs |
|---|---|---|
| While writing a feature | `just test-fast` | The `TEST_TIER("fast")` smoke set: one or a few suites per core module, no GPU. Seconds. |
| After touching a system | `just test-e2e` | The `TEST_TIER("e2e")` end-to-end suites, GPU and `[slow]` cases included. |
| Before each commit | `just test-pre-commit` | Every suite, no GPU cases, no `[slow]` cases. A few minutes. |
| On a pull request | `just preset=ci check-pr` | The full suite with headless GPU cases, minus `[slow]`, plus format, architecture, source, shader, binding, typecheck, determinism, replay and smoke checks. `.githooks/pre-push` runs it too. |
| Before a release or at a milestone's end | `just check` | `check-pr`, then every `[slow]` case through `just test-slow`. |

`just test` (only what the change touched) still works for "did I break
anything" between those steps. Two rules keep the tiers honest:

- **Tag a case `[slow]` when it takes ten seconds or more** on `dev`. Today those
  are the long physics cell-size, portal walk and session, and replication
  stress cases. Write a new long case the same way. Do not fence off a fast case
  that merely feels important.
- **Add `TEST_TIER("fast")` only to a suite that finishes in about a second,
  needs no GPU, and covers a core path** a new feature could break. Keep the set
  to a few suites per module. A smoke set that grows into the full suite stops
  being run.

**Comment the decision, not the mechanics.** `// increment the counter` above
`counter++` is noise.
`// Cycling hands back a fresh allocation rather than stalling on the copy the previous frame may still be reading` is the reason
somebody will need in six months. If a line looks wrong but is right, that is
exactly the line that needs a comment. Be aggressive in keeping comments short
where possible, no reason for five lines of code when it can be described in two.

**Delete the thing you replaced.** Two ways to do one job is the most expensive
kind of debt in a monorepo, because both accumulate callers.

**Prefer the boring option.** This engine is aiming at something large. The
budget for cleverness is best spent where the problem is genuinely hard, and
almost none of it is in the plumbing.

---

## What not to do

- **Do not add a module without adding it to
  `mono.tools/architecture/expected_graph.json`.** A new module is an
  architectural change and should show up in review as a diff to that file.
- **Do not widen a public header to make a test easier.** The test can link the
  module's `src/` if it must; that is what the private include directory is
  for.
- **Do not reach for a vendor library in a public header.** `VENDOR_PUBLIC` in
  `mono_add_library` exists for the cases where a type genuinely has to
  propagate, and every use of it widens what the rest of the engine can see.
- **Do not "fix" something you have not reproduced.** A plausible explanation
  that happens to be wrong costs more than no explanation, because it stops the
  search.
- **Do not silently reduce scope.** If part of a task turns out to be blocked,
  finish everything else and say explicitly what was left out and why.
- **Do not put engine code elsewhere.** If you are adding a core system to the engine,
  it belongs in the mono.engine, NOT mono.server, mono.client, mono.cdn, etc.
  The mono.server, mono.client, mono.cdn, etc, all pull code from mono.engine,
  based on its needs, so everything is consolidated and unified under one location.

---

## The tree

```
mono.build/    the tier system, MonoLibrary.cmake, the shared test main
mono.vendor/   submodules, shared by every mono.X that needs one
mono.engine/   the libraries, L0 to L13 - never a product
mono.client/   the client library and its thin main        [client]
mono.server/   the server library and its thin main        [server]
mono.network/
mono.unified_tests/
mono.cdn/
mono.tools/    architecture check, test runner, doc filter, and their tests
```

Every one of those carries `AGENTS.md`, `docs/` and - except `mono.build` and
`mono.vendor` - its own `tests/`.

`mono.engine` is libraries only: no `main.cpp` lives under it and nothing ships
from it alone. `mono.client` and `mono.server` are each a library plus a thin
executable, which is what makes single-player possible later - the client links
the server library and hosts one in-process.

## Performance

First-party code builds at `-O0` by default, and the `release` preset is the
one place that changes. This is deliberate: a profile should measure what the
engine does rather than what the optimiser rescued. An algorithm that is only
fast at `-O2` is a slow algorithm with a fast compiler.

Two profilers, and they are not the same thing:

- **Tracy** - the real one. `ENGINE_PROFILE(...)`, a second process, every
  thread, full history. On-demand, so it costs nothing until something attaches.
- **The F5 overlay** - the in-game frame graph, from the same macros. It has to
  work with nothing attached, on a machine that is not yours.

The userland profiler, when it arrives, is a third thing and shares no code
with either.

## Profiling

### Flame graphs

- Put `ENGINE_PROFILE` or `ENGINE_PROFILE_CAT` around a meaningful unit of
  work. One scope feeds Tracy, the in-game `FrameGraph` and `HeapProfile`, so
  do not create a second set of timing-only instrumentation beside it.
  `ENGINE_HEAP_SCOPE` is only for work that allocates but is not worth timing.
- Bound the whole frame, including waits. A blocking display, device or worker
  wait is `Idle`, not missing time. Keep unmarked time and dropped spans visible:
  a partial flame graph must not look complete.
- Read a flame graph as a time-ordered hierarchy, not as a ranked bar chart.
  Use the retained history, an event-scheduler rule or a written snapshot for
  intermittent spikes. An interval average is useful for steady cost and can
  hide the single bad frame.
- Separate inclusive duration, self time and idle time. Category totals use
  self time, while the actionable share of a frame is busy time. Adding nested
  inclusive spans double-counts work.
- Profile the build whose performance is being claimed. `dev` is `-O0`; use
  `release` for shipped-cost conclusions and name the preset, backend, scene
  count and relevant runtime settings beside every reported number.

### Asynchronous work

- Tracy records every thread directly. `FrameGraph` deliberately owns one
  thread and drops live scopes opened elsewhere. A worker measures its own work,
  then the owner reports the completed duration with `FrameGraph::Report`,
  `ReportNamed` or `ReportedScope` after the join. Do not put a lock in the
  per-scope path to make worker spans appear live.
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

### Allocation and byte counters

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

### Cascaded and Individual Caching

- Use caching to prevent numerous computations when the scenario does not require it.
  For example, the studio UI only needs to be recomputed when any state changes, not
  every frame. This would warrant a "individual cache".
- Cascaded caching is more for layered images, where if one image changes in a chain,
  you need to update the layered image again.

---

## Honesty in reporting

If tests fail, say so and show the output. If a step was skipped, say which. If
you could not verify something, say that rather than describing what would
probably happen. If you need to rename variables to match the context, do so. If
you need to separate large files into smaller ones, do so. A confident wrong report
is the single most expensive thing an agent can produce here, because it is
the one that gets believed.

---

## Completion Checklist

- Have you profiled the code?
- Have you tested the code?
- Are all code paths covered in tests?
- Can you improve the code further?
- Are variables and fields not named generic things?
- Are there dead code paths you must remove?
- Have you formatted your code correctly?
- Are you doing any 'negative' C++ code practices?
- Are you doing any 'negative' general code practices?

---

## Taste

- Complexity belongs at the adapter boundary. Orchestration stays pure, UI stays dumb.
- If a rule here fights the task in front of you, say so loudly and get a human sign-off or response before breaking it.

## Additional Tips

- Prefer headless tests during development. When browser, compute, or live Studio verification would
  improve confidence, either ask the user before running it or defer it to the final verification stage.
  At that stage, ask the user for approval. If they decline, report the skipped check clearly.
- Security is important, but not should be over-indexed on. If you think something should be audited, especially new items, add to ROADMAP.md under current work version.
- Setting up demo scenes as tests is significantly more useful then trying to compute with numbers for visual aspects. e.g. flying through portals, checking lighting, shadow and object visuals of different object types like MeshParts, Parts, EditableMeshes, etc.

---

## CHATGPT MODEL RULES

Use `gpt-6.1-sol` for implementation with low or medium reasoning, and for planning with xhigh reasoning.

Use Luna subagents for quick edits. Before modifying code, do a read-only review with `gpt-6.1-sol`, then make the changes with `gpt-6.1-sol`.

Keep tasks and context focused to reduce unnecessary agent work and output.
