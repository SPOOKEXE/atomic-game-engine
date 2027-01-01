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

These hold for every family. `docs/hooks.toml` states them, and
`docs/engine/HOOKS.md` is generated from it.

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
| Registry | Every hook of every family with its `family`, checked against each registration site in `check-pr`, the pre-commit hook and the release packaging | `docs/hooks.toml`, `scripts/checks/hooks-doc.py`, `just hooks-check`, `just hooks-release-check` |
| Family switch | One mask per world, the union of what the host, the control client and a panel asked for. A disconnected MCP client gives its families back | `core/Hooks.hpp`, `Store::AskHooks`, `control/HookClient.hpp` |
| Record ring | Fixed capacity, storage on first append, overwrites counted | `core/HookRing.hpp` |
| Data factory | 22 `data_capture.<channel>` hooks and `view.camera`, generation handles, budgets, teardown | `render/capture/DataFactoryHookBind.hpp` |
| Render pipeline | 16 boundaries: frame, view, node, pass and pass-gpu, the stages (scene plan, shadow, surface capture, wormholes, weather, weather shadow, weather simulation, particles, composite, capture) and image releases. 129 named counters on the stage that did the work. A ring per drawn world; the switch is the renderer's, because one frame draws several worlds | `render/pipeline/PipelineRecords.hpp`, readers in `PipelineReaders.hpp`, read by `control/features/RenderObservation.hpp` (client and Studio) and Studio's pipeline panels |
| Render GPU timing | Timestamps of completed frames only, as late `render.pass-gpu` records and in the GPU FrameGraph. Nothing waits for them | `ProfilingTier::Full`, every fourth frame |
| Physics pipeline | 12 boundaries: assemblies, integration, continuous, broad phase index, broad phase, narrow phase, solver, joints, publish, contact events, memory and queries. One record per stage, physics root and step, with 77 named fields, an availability mask and the stage's time. The 384-record ring holds several steps of every root | `physics/Observation.hpp`, filled by `physics/src/ObservationInternal.hpp`, read by `control/features/PhysicsObservation.hpp`, `mono.server/src/ObservationSink.cpp` |
| Replication pipeline | Eight `ReplicationHook` boundaries, value records | `replication/Observation.hpp`, `control/features/ReplicationObservation.hpp` |
| Test hook type | `ENGINE_TEST_HOOK` declares a named hook. `MONO_TEST_HOOKS` is off in `release`, where the type is empty and no name is in the program | `core/TestHook.hpp` |
| Test | 20 named hooks and no global setter: frame and queue submission failures, pipeline and particle field refusals, wormhole and weather output overrides, portal faults, cloth step capture, cloth islands and cloth energy. The server's `--test-*` flags exist only where the hooks do | `render/src/RendererTestHooks.hpp`, `server/TestHooks.hpp` |
| Metrics | A report of the same numbers. Every `physics.*` name a stage reports is a row of `PhysicsFields()` and exists only while the physics family is on; other modules still name counters ad hoc | `Metrics::Count`/`SetGauge`, `physics/src/Observation.cpp` |
| MCP providers | Transactional provider registration (not engine data hooks) | `control/HookRegistry.hpp` |

## Render pipeline numbers

Measured with `just bench suite.engine.render.bench.render-hooks` in the `bench` preset, offscreen at 60 fps,
three runs on a busy machine. The scene is 2,000 boxes in two 1280 by 720 views.
Nobody recording: below the 1 ns the runner resolves per boundary. Recording: 85
records and 70 to 170 microseconds more on a 2.5 to 2.8 millisecond `Render` call
at p50, so 1 to 2 microseconds per record. The p95 values differ by more between
runs than between off and on.

## Physics pipeline numbers

Measured with `engine.physics.bench.observation` in the `bench` preset, on a busy
machine, so read them as sizes rather than limits. Nobody recording: below the
1 ns the runner resolves per boundary. Recording: 0.16 to 0.19 microseconds per
record, and 2 to 5 microseconds more on a 64-body tick of 3.4 microseconds. A
ray costs the same either way within the noise. `mono.complexsims/suites/physics/tests/Observation.cpp`
runs two scenes under all 32 masks and compares state, change versions and ray
answers.

The query record has `tested_colliders`, the candidates the indexes handed to the
exact shape test, and not nodes visited: the ray walks in `engine.spatial` count
nothing, and counting there would put a branch in their inner loop for everyone.
For the same reason the broad phase record has the pairs it kept and not the ones
a mask, weld or exclusion refused. `DiagnosePair` answers that for one pair.

## What still links physics `src/`

A test or benchmark of one private algorithm or its storage may include that
header. None of these uses it to learn what a stage did; records say that.

| Suite | Why it stays |
|---|---|
| Tests `NarrowPhase`, `Solver`, `SolverSetupParity`, `SolverIslands` | Check the keys, order, capacity and contents of the contact and impulse caches, or feed the solver a constraint graph the pipeline would not make |
| Tests `Broadphase`, `CellSizes`, `PhysicsWorld` | Check pair batches and their sources, buffers kept between ticks and the cells of one grid |
| Tests `WorkBudget`, `Continuous`, `Welds` | Set the private work limits, and compare stored state before and after a refused step |
| Tests `ConvexQuery`, `PairSort`, `BakedShapes`, `QueryRaycast` | Call the shape cast, the sort and the exact ray test directly, against a brute-force answer |
| Tests `Pipeline`, `Query` | Check the private lookup that refuses an unprepared world |
| Benchmarks `Solver`, `NarrowPhase`, `PileCells` | Empty a private cache or resting list between runs, which is the case they measure |
| Benchmarks `CellSizeCounterbalance`, `Integrate`, `Continuous`, `Observation` | Time one private unit: a grid's own counters, the integrator, the shape cast, one record |

These keep reading `core::Metrics`, because no hook family covers the number:
`spatial.grid.*` (the grid's own report), `weather.ground.*` and
`character.step.*` in `engine.game`, the phase histograms of
`replication.publish.*` in two replication benchmarks, presentation queue counts
in `engine.world`, process restarts in the server, the chunk pool in `engine.ecs`
and the job counters in `engine.parallel`. Other suites clear the sink because
the sink is what they test.

In the other modules a test includes the private header it is named after, or the
private value type it feeds. None of them reads a pipeline that way.

## Steps

Steps 1 (one registry), 2 (family switch), 3 (physics pipeline coverage), 4
(render pipeline coverage), 5 (test family), 6 (consumers) and 7 (the stale rule)
are built; see Progress. Their numbers are kept, because other documents name
them.

## What still links a renderer's `src/`

A test or benchmark of one private algorithm may include that algorithm's
header. None of these reads what a frame did; that comes from records.

| Private unit | Tests and benchmarks | Why it stays |
|---|---|---|
| Planning and admission: `Compositor`, `HardRender`, `EnvironmentModes`, `PipelineCompiler`, `PipelineNodeLookup`, `GraphBufferRoles`, `GraphHistory`, `ContextNodeTable`, `RenderNodeExecutor`, `ViewRecording`, `FramePreparation`, `PresentationSource*`, `IdentityForwarding`, `MaterialSamplerAdmission`, `TextureFormatSupport`, `StartupCompilation` | The suite named after each; benchmarks `PipelineNodeLookup`, `GraphRunner` | Pure functions from plain inputs to a plan, checked without a device |
| Portals and mirrors: `SurfaceCapturePlan`, `SurfaceCaptureCache`, `CaptureAtlas`, `PortalCaptureTreeImport`, `PortalImageBudget`, `PortalImageSamples`, `PortalResidentImages`, `WormholeLens` | The suite named after each, the portal fixtures; benchmark `SurfaceCapturePlan` | Admission limits and the lens table's error bound are properties of the function |
| Weather: `WeatherAssembly`, `WeatherFallback`, `WeatherGpu`, `WeatherGpuClock`, `WeatherResidency`, `WeatherShadows`, `WeatherSimulationGpu`, `WeatherTemporal`, `WeatherVortexGpu`, `PrecipitationGpu` | The weather suites; benchmarks `WeatherGpu`, `WeatherResidency`, `WeatherShadows`, `WeatherTemporal` | Compares each shader and plan with the library on chosen cells. `WeatherGpu` also needs the page size its report divides by |
| Compute: `ComputeGraph`, `ScriptComputeBridge`, `GpuQueueBatch`, `GpuHeap` | `ComputeGraphGpu`, `ScriptComputeBridgeGpu`, `GpuQueueBatchGpu`, the texture cancellation and defragmentation suites; benchmarks `ComputeGraph`, `ScriptComputeBridge`, `RecordingBatch` | Runs the unit alone on a device, with no renderer whose hooks could record |
| Capture packing: `DataCaptureCompact`, `DataCapturePacking`, `CaptureRecordValidation`, `SecondSurfaceDepth`, `SurfaceOcclusion`, `AmbientOcclusionCapture`, `DisplayColour` | `DataCapture`, `OpticalFlow`, `SurfaceOcclusion`, the resource image fixture | Packs and unpacks values the test made |
| Interface and geometry: `AdornmentBatch`, `PanelShares`, `ViewportFrameScene`, `Primitives`, `Tessellation` | The suite named after each | Geometry from plain inputs |
| Measuring tools: `FramePlanDiagnostics`, `RenderStageProbe`, `TextureAtlasProbe`, `VulkanTimestamps` | The suite named after each; benchmarks `FramePlanDiagnostics`, `GpuTextureAtlas` | The tool is the subject. `GpuTextureAtlas` reads the counters of its own probe |
| `PipelineRecorder`, `RenderCounters` | `PipelineRecords`, `WeatherGpuClockGpu` | What fills the records, and the count scope a unit without a frame reports to |
| `RendererState` through `RendererAccess` | `FrameBatch`, `WindowedGpuQueuesGpu`, `PipelineReaders` | History images, command ownership and the batch flag are device ownership. A record holds no handle, so a failure test looks at the owner |

`parallel::SetForceSerialCompute` is a product setting behind
`--force-serial-compute`, not a test hook. The client's and Studio's statistics
panels read `core::Metrics`, which is what the sink is for.
