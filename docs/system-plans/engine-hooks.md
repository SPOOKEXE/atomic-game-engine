# Engine hooks

A hook is a named, fixed point in an engine pipeline where a consumer
(benchmark, test, data factory, MCP client, Studio panel) reads an owned value
record, or, for the few mutation and test kinds, applies an owned patch. Hooks
are how anything outside a pipeline reads it. Reaching into `src/` headers or
branching on `Metrics::Get` is what hooks replace.

## Families

Every hook belongs to one family. A family is the unit that is compiled in or
out, and switched on or off at runtime, so a live server pays nothing for test
or benchmark hooks it never reads.

| Family | Prefix | Reads or writes | Compiled into `release` | Default at runtime |
|---|---|---|---|---|
| Data factory | `data_capture.*`, `view.*` | Async GPU readback, one-shot view patch | Yes | Off until a session connects |
| Render pipeline | `render.*` | Per-frame, per-node and per-pass records | Yes | Off until a consumer subscribes |
| Physics pipeline | `physics.*` | Per-step boundary records | Yes | Off until a consumer subscribes |
| Replication pipeline | `replication.*` | Completed exchange records | Yes | Off until a consumer subscribes |
| Test | `test.*` | Fault injection and output overrides | No | Off |

A disabled family costs one predictable branch per boundary and allocates
nothing. Turning a family on never changes what the simulation computes:
records are copies taken after the work, so a recorded run replays the same
with any mask.

## Contract

These hold for every family. `docs/render-hooks.toml` states the render ones;
they are the same rules.

- **Stable string names.** `<family>.<boundary>` is the identity in manifests,
  logs, MCP and benchmark output. Enum values and slots stay process-local.
- **Owned values only.** A record holds names, counts, timings and copied
  values. No `Store`, renderer, device, ECS row or callback pointer.
- **Records, not callbacks.** The pipeline appends to a bounded ring per world;
  consumers copy completed records after the tick or frame. No consumer code
  runs on the solver or render thread.
- **Bounded, overwrite on full, counted.** Fixed capacity, an `Overwritten`
  counter, never a backlog.
- **Availability mask.** A record says which fields are valid. Zero is never
  "not measured".
- **Read to report.** A record never steers engine behaviour, same rule as
  `core::Metrics`.
- **One registry, checked.** Every hook is listed in the registry file and the
  checker fails when code and registry disagree.

## Progress

| Area | What exists | Where |
|---|---|---|
| Data factory | 22 `data_capture.<channel>` hooks and `view.camera`, generation handles, budgets, teardown, registry and check | `render/capture/DataFactoryHookBind.hpp`, `docs/render-hooks.toml`, `just render-hooks-check` (in `check-pr`) |
| Render pipeline | Per-node CPU timing for one observed pipeline, Studio only | `render/pipeline/PipelineObserver.hpp` |
| Render GPU timing | Per-pass timestamp queries into the GPU FrameGraph | `core::FrameGraph`, `Gpu` category |
| Physics pipeline | Three boundaries (`physics.post-integration`, `physics.pre-solve`, `physics.completed-solver`), counts only, Workspace root only, 96-record ring | `physics/Observation.hpp`, read by `control/features/PhysicsObservation.hpp`, `mono.server/src/ObservationSink.cpp` |
| Replication pipeline | Eight `ReplicationHook` boundaries, value records | `replication/Observation.hpp`, `control/features/ReplicationObservation.hpp` |
| Test | Global setters for fault injection and output override, no registry | `render/src/RendererTestHooks.hpp`, `*ForTests` in `render/src/presentation/FrameBatch.hpp` and `portal/` |
| Metrics | About 200 ad hoc `physics.*` and render counter names, no catalogue | `Metrics::Count`/`SetGauge` in `physics/src`, `render/src` |
| MCP providers | Transactional provider registration (not engine data hooks) | `control/HookRegistry.hpp` |

How benchmarks and tests read pipelines today, which is the gap:

- Physics benchmarks and tests include the private `physics/src/PipelineInternals.hpp`
  (8 benchmark files, 9 test files) to read stage state.
- Render benchmarks include `render/src` headers (`resources/GpuHeap.hpp`,
  `weather/WeatherGpu.hpp`).
- Tests and benchmarks call `Metrics::Clear` about 99 times and `Metrics::Get`
  about 89 times on the process-global sink, keyed by names nothing lists.
- `docs/render-hooks.toml` still carries the rule "No physics or replication
  hooks until a second real render consumer". Both families now exist, so the
  rule is stale.

## To build

1. **One registry.** Fold `docs/render-hooks.toml` into `docs/hooks.toml` with a
   `family` field on every `[[hook]]`. Generalise `scripts/render-hooks-doc.py`
   into a `just hooks-check` that scans each family's registration site
   (`PhysicsObservationHooks()`, `replication::Describe`, the data factory
   binder, the render pipeline list, the test hook list) and fails on any
   name missing from either side. Replace `render-hooks-check` in `check-pr`
   and run it from the pre-commit hook when a registration file is staged.
2. **Family switch.** `core::HookFamily` enum plus a per-world enable mask set
   by the host. A `MONO_TEST_HOOKS` CMake option (off in `release`) compiles the
   test family out. Studio, the server and the MCP host turn on only the
   families a connected consumer asked for.
3. **Physics pipeline coverage.** Add boundaries for broad phase (pairs, cells,
   rebuild vs refit), continuous (swept bodies, resweeps, fallbacks), publish
   (bodies written, woken, slept), joints, contact events and queries (count,
   hits, nodes visited). Record every frame root, not only Workspace. Move the
   gauges and counters now in `physics/src` onto these records, and keep
   `Metrics` as the report mirror.
4. **Render pipeline coverage.** Promote `PipelineObserver` from Studio-only to
   the `render` family: frame, view, node and pass records with CPU time, GPU
   time (completed queries only, late is fine), draw and dispatch counts,
   visible instances, culled instances, and the byte counters from the tracked
   GPU wrappers. Add boundaries for scene plan, shadow, surface capture
   (mirrors, portals), weather and particles.
5. **Test family.** Move `RendererTestHooks.hpp` and the `*ForTests` setters
   behind named `test.*` hooks with the same registry and compile gate. Delete
   the global setters as each moves.
6. **Consumers.** Port the physics and render benchmarks off
   `PipelineInternals.hpp` and `src/` headers onto hook records, one benchmark
   per commit, and port test reads of `Metrics::Get` to the matching record.
   A benchmark prints the hook names it read beside its numbers.
7. **Delete the stale rule** in `docs/render-hooks.toml` as part of step 1.
