# Engine hooks

A hook is a named, fixed point in a pipeline of the engine. A benchmark, a test, a data factory, an MCP client or a
panel reads an owned record of values there. A few hooks take a patch in place of giving a record: the camera of a
capture, and the faults a test injects. Nothing outside a pipeline includes its `src/` headers to learn what it did.

[HOOKS.md](HOOKS.md) lists every hook. It is made from `docs/hooks.toml` by `just hooks`. This page says how to read
one, how to add one, and what a change must keep.

## Families

A family is compiled in or out as one, and switched on or off as one.

| family | names | what it gives | in `release` |
|---|---|---|---|
| data factory | `data_capture.*`, `view.camera` | pictures read back from the card, a camera for one capture | yes |
| render | `render.*` | a record for a frame, view, node, pass or stage | yes |
| physics | `physics.*` | a record for a stage, physics root and step | yes |
| replication | `replication.*` | records of finished exchanges | yes |
| test | `test.*` | faults and values a test puts in | no |

All are off until someone asks. A family that is off costs one branch at a boundary and allocates nothing.

## Reading one

1. Ask for the family: `Store::AskHooks(HookConsumer, HookMask)` for a world, `render::AskRenderHooks(renderer,
   consumer, families)` for a renderer, as one frame draws several worlds. The switch keeps what the host, the control
   client and a panel asked for apart and runs the union, so one that leaves takes nothing from the others.
2. Run the tick or the frame.
3. Copy the records: `physics/Observation.hpp`, `render/pipeline/PipelineReaders.hpp`, `replication/Observation.hpp`.
4. Look at the mask of what is available before you read a field. Ask for no families when you are done.

Over MCP the same is `physics_observation_hooks` and `_records`, `render_observation_hooks` and `_records`, and
`replication_observation_hooks` and `_poll`. A client that disconnects gives its families back.

## Adding one

**A physics stage.** Add the boundary and its fields to `physics/Observation.hpp` and their rows to
`physics/src/Observation.cpp`. At the top of the stage declare a `StageRecord` with the store, the scope and the
boundary, and `Set` each field once it is known. The record takes the time and goes into the ring when it leaves
scope.

**A render stage.** It works between `BeginStage` and `EndStage` of `PipelineRecorder`. Its numbers are rows of
`RenderCounters.cpp`. The row says which boundary owns the number.

**A test hook.** `ENGINE_TEST_HOOK(Name, "test.boundary")` beside the code it changes. The test calls `Arm`, the
engine asks `Armed` or `Consume`. `MONO_TEST_HOOKS` is off in the presets people get, and there the type is empty and
the name is not in the program.

**A family.** Add it to `HookFamily`, `Describe` and `HOOK_FAMILY_COUNT` in `core/Hooks.hpp`, and a `[[family]]` in
the same order in `docs/hooks.toml`. The mask is a byte, so there is room for eight.

Then write the hook into `docs/hooks.toml` and run `just hooks`. `just hooks-check` and the hook before a commit fail
when the code and the registry disagree. `just hooks-release-check` looks for test names in a release program.

## What a change must keep

- **The name is the identity.** `<family>.<boundary>` stands in manifests, logs, MCP and benchmark output. Numbers of
  enums stay inside the process.
- **Values only.** A record holds names, counts, times and copies. Never a `Store`, a renderer, a handle of the card,
  a row or a pointer to a callback.
- **Records, not callbacks.** No code of a consumer runs on the solver's or the render thread.
- **A ring of fixed size.** `core::HookRing` allocates at the first record, overwrites the oldest and counts what it
  overwrote. There is never a backlog.
- **Zero is not "not measured".** The mask says which fields are there.
- **Nothing is steered by a record.** A run gives the same with any mask;
  `mono.complexsims/suites/physics/tests/Observation.cpp` compares all of them.
- **Time of the card comes late.** Only completed frames give `render.pass-gpu` records. Nothing waits for one.

`core::Metrics` stays a report for people: a panel may read it, a test that needs to know what a stage did reads
records. Some numbers have no family and are still read from there, such as `spatial.grid.*` and the counters of
`engine.parallel`.

## When a test may include a private header

When the private unit is the subject: a pure function from plain inputs to a plan, a cache whose order or capacity is
checked, a unit run alone on a device, a tool that measures. Also when a failure test must look at who owns a device
handle, which no record holds. Never to learn what a frame or step did.

## What it costs

Nobody recording: below the 1 ns the bench runner resolves, for each boundary. Recording: 1 to 2 microseconds for a
render record, 0.16 to 0.19 for a physics record. Repeat it with `just bench suite.engine.render.bench.render-hooks`
and `engine.physics.bench.observation`. They were measured on a busy machine, so read them as sizes.

## Not counted on purpose

- Nodes of a tree a ray visited. The count would put a branch into the inner loop for everyone. `tested_colliders`
  says how many candidates reached the exact test.
- Pairs that a mask, a weld or an exclusion refused. `DiagnosePair` answers that for one pair.
