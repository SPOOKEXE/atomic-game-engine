---
name: atomic-cpp-engine
description: C++ inside the Atomic engine - module layers, the ECS store, components, systems, jobs, names, world buses, script classes, generated files, vendor rules. Use when changing mono.engine or a program, or adding a component, property or module.
---

# C++ in the engine

`mono.engine` is libraries only; programs link what they need. The ECS owns all storage.
Read the root [`AGENTS.md`](../../AGENTS.md) and each touched folder's `AGENTS.md` first.

## Layers

A module sees every layer below it and none above. A same-layer edge must be in its `lateral` array in
`mono.tools/architecture/expected_graph.json`. Tiers: `shared` in every program, `client`, `server`.
[`CODE_ARCH.md`](../../docs/CODE_ARCH.md) has the reasons. `just test-architecture` checks it.

| Module | L | Holds |
|---|---|---|
| `control` | 13 | The MCP surface of a running program. |
| `render` | 12 client | Device work: uploads and draws what `graph` decides. |
| `ui` | 12 client | Dear ImGui, the editor toolkit. |
| `input` | 12 client | SDL events into input state. |
| `audio` | 12 client | Mixer and device. |
| `datastore` | 12 | Host-side persistence providers. |
| `replication` | 12 | What the server tells a client. |
| `game` | 12 | The game file format and what hosts do with it. |
| `examples` | 12 | Built-in demo scenes. |
| `orchestration` | 12 server | A host on another machine joining a driver. |
| `net` | 11 | Connections, channels, encryption, HTTP, WebSocket. |
| `delivery` | 11 | Fetching, caching and relaying content. |
| `scripthost` | 11 | Picks the VM for a language. |
| `resources` | 11 client | Built-in GLSL. |
| `msl` | 11 client | SPIR-V to Metal. |
| `scriptluau` | 10 | Every `lua_State`. |
| `scriptjs` | 10 | Every `JSContext`. |
| `script` | 9 | What a script may name, with no VM. |
| `graph` | 9 | Render passes and order, with no device types. |
| `bake` | 9 | Importers into asset types. |
| `bakegraph` | 9 | The bake pipeline document. |
| `deform` | 9 | Cloth, soft bodies, strands. |
| `imagegraph` | 9 | Authored image graph, CPU evaluation. |
| `water` | 9 | Waves, bodies, buoyancy, shallow water. |
| `assets` | 8 | Content addressing, manifests, runtime formats. |
| `physics` | 8 | Integration, contacts, solver, queries. |
| `effects` | 8 | Particles, beams, trails, decals. |
| `inputactions` | 8 | Named typed actions over controls. |
| `vegetation` | 8 | Plant species, growth, scatter. |
| `weather` | 8 | Weather definitions, evaluation, checkpoints. |
| `audiocodec`, `imagecodec`, `videocodec` | 8 | Bounded decoders. |
| `scene` | 7 | What a thing in a world is: components and class tree. |
| `gui` | 7 | The 2D tree, layout and draw list. |
| `spatial` | 6 | Indexes over boxes and queries. |
| `collision` | 5 | Hulls, compounds, triangle meshes. |
| `world` | 4 | Universe, worlds, buses, hosts, streaming cells. |
| `angview` | 4 | A node graph as a canvas. |
| `ecs` | 3 | Columns, entities, classes, scheduler. |
| `ang` | 3 | Node graph model, compiler, runner. |
| `computegraph` | 3 | Typed GPU compute graphs. |
| `procedural` | 3 | Bounded recipe generation. |
| `testing` | 3 | Scenario checks for tests. |
| `parallel` | 2 | Jobs, tasks, processes, channels. |
| `graphcore` | 2 | Dependency declarations and compilation. |
| `wormhole` | 2 | Wormhole lensing reference. |
| `core` | 1 | Platform and values: math, names, log, bytes, profiling. |

## Capabilities

| You want | Use | Facts |
|---|---|---|
| Make and drop rows | `Store::Create`, `CreateInstance(classId, name)`, `Destroy`, `Alive` | One thread owns a store. A mutation from another aborts. |
| Read, write | `Get<T>`, `GetMutable<T>`, `Set`, `Has`, `Remove` | `GetUnobserved` skips change tracking. |
| Walk | `Each<Ts...>`, `EachBatch`, `Query<Ts...>().With<>().Without<>()` | Structural changes inside are deferred. |
| Walk in parallel | `EachParallel`, `EachBatchParallel`, `EachBatchEntitiesParallel` | Blocks until done. Inline when small. |
| One per world | `SetResource`, `Resource<T>`, `ResourceMutable<T>` | Not a one-row component. |
| React to writes | `Observe<T>`, `EachChanged<T>`, `OnChanged<T>`, `MarkChanged<T>` | Signals fire at a phase boundary, once per tick. |
| Run each tick | `Scheduler::Add`, `AddParallel` (read-only), `SystemOrder` | A system takes `Store &` and reads `store.Time()`. |
| Phases, in order | `Input`, `Simulation`, `Physics`, `Animation`, `Replication`, `RenderPreparation`, `Render` | Order edges stay inside one phase. |
| Fork and join | `parallel::Jobs::For(count, grain, body, minimum)` | Default grain 4096; inline under 8 grains unless `minimum`. |
| A name that leaves the process | `core::Name` | Compare names in process; save `Text()`, never `Id()`. |
| Talk between worlds | `world::Postbox`: `Publish`, `Subscribe`, `Get`, `Set`, `Update`, `Push`, `Pop`, `SendTo`, `Teleport` | Routed at the tick barrier. 64 operations per world per tick. |
| Reach a world | `Universe::Create`, `Enter(id, body)` | Payloads are bytes. |

## Component to script property

1. Define the struct. Avoid padding: a raw-saved padded type fails `components-check`. A struct with a
   `core::Name`, `ClassId` or other process-local value needs written `write` and `read` functions.
2. `Components::Register<T>("module.Name", ...)` in the module's `Register...Components`, before
   `Components::Seal()`. A `WireFormat` gives a compact replication form; `Write` and `Read` stay lossless.
3. Describe it in an `ecs::ComponentDoc` table applied with `Components::Document`.
4. `Classes::Register(name, parent, components)`, then `Property<&T::Field>`, `ClampedProperty`, or
   `Computed(owner, PropertyDescriptor)` for a conversion. Describe with `Classes::Document`.
5. Both languages get the class from the table. A method or signal is a row in `script`, installed by both.
6. A new registration function is also called from `mono.tools/bindings/app/main.cpp` and
   `mono.tools/componentdoc/app/main.cpp`, or the generated files miss it.

## Generated files

Never edit these by hand.

| File | Recipe | Check |
|---|---|---|
| `mono.engine/script/bindings/` (`api-dump.json`, `engine.d.luau`, `engine.d.ts`, `manifest.json`) | `just bindings` | `just bindings-check`, `just typecheck` |
| [`ECS_COMPONENTS.md`](../../docs/engine/ECS_COMPONENTS.md) | `just components` | `just components-check`, `just component-descriptions` |
| `docs/engine/HOOKS.md` from `docs/hooks.toml` | `just hooks` | `just hooks-check` |
| `docs/schema.toml`, `docs/schema-data.toml` | `just schema-dump` | |
| `docs/api/properties.json`, the property texts of the site | `just components` | `just components-check` |

## Rules that catch mistakes

- Keep no private copy or dirty flag of data another module reads. Use a column or a change channel.
- No pointer crosses a world. Mark a crossing record `// arch-crossing`; `just source-check` reads it.
  Waive a rule with `// arch-waiver <rule>: <reason>`.
- Parallel work ends inside the tick. A body writes only what its own range names.
- Measure in `release` before you pick a grain, and put the number in a comment.
- A column is chunked: there is no base pointer. Walk `Column::ChunkData` or use `At`.
- Draw code and device types stay out of `shared` modules. The server links no graphics.
- A system scope is `ENGINE_PROFILE_CAT`; `Scheduler::SetCategory` files a system in the frame graph.
- Every inbound length and field is validated: clients and servers are both untrusted.

## Tests, docs, vendor

- One suite per public header in `<module>/tests/`, with `TEST_SUITE_ID`. Whole-system suites go in
  `tests/e2e/`. `physics` and `deform` suites live in `mono.complexsims`. See `atomic-build-test-profile`.
- A plain `//` comment above a declaration in `include/` is the API reference. Private headers go in `src/`.
- A game developer's guide goes in `docs/engine/` with a place in `docs/site.toml`; a module's invariants in its `AGENTS.md`.
- A new script name needs its text in `docs/api/*.toml`. `just docs-pages-check` fails without it.
- A new module needs a row in `expected_graph.json`, `AGENTS.md` and `tests/`. Use `/new-module`.
- `mono.vendor/` holds submodules only, plus fonts and patches. Fix through a patch, never edit a
  submodule. `VENDOR` keeps headers private; `VENDOR_PUBLIC` only for a type in a public header.
  A new dependency is also listed in `docs/THIRD_PARTY_NOTICES.md`.
  See [`mono.vendor/AGENTS.md`](../../mono.vendor/AGENTS.md).

Guides to the inside: [tasks](../../docs/engine/TASKS.md), [hooks](../../docs/engine/ENGINE_HOOKS.md), [the render graph](../../docs/engine/RENDER_GRAPH.md).

## Examples

- [Component.cpp](examples/Component.cpp): component, description, class and properties.
- [Systems.cpp](examples/Systems.cpp): ordered systems, a parallel walk and a deterministic `Jobs::For`.
- [Worlds.cpp](examples/Worlds.cpp): a message from one world to another.
