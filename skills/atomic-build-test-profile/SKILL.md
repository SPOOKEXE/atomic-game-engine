---
name: atomic-build-test-profile
description: Build, run, test, benchmark, profile and fuzz the Atomic engine - just recipes, presets, headless runs with captures, test tiers, flame graphs, heap reports. Use when running anything in this repository or checking a change.
---

# Build, test and profile

Run `just` from the repository root. `just` lists every recipe and each program has `--help`.
[`RUNNING.md`](../../RUNNING.md) is the command index. `just preset=NAME recipe` picks the preset.

## Capabilities

| You want | Use | Facts |
|---|---|---|
| First checkout | `just setup`, `just build` | Output is in `.cache/build/<preset>/`. |
| One program or target | `just client`, `server`, `studio`, `cdn`, `launcher`, or `just build engine_ecs` | Programs are at `<preset>/client/client` and so on. |
| Run | `just run`, `just host`, `just edit`, `just serve` | Each builds, then passes flags through. |
| Daily work, with tests and Tracy | preset `dev` (default) | First-party code at `-O0`. Studio is several times slower. |
| Shipped speed | preset `release` | No tests, heap hooks, test hooks or asserts. |
| Speed with heap reports | preset `profile` | Release plus heap tracking. |
| Strict, as a pull request | preset `ci` | Warnings are fatal. `dev` only warns. |
| Physics and deform alone | `just sims-test [suites] [filter]` | Preset `sims`, optimised, no programs. |
| Other presets | `server`, `cdn`, `bench`, `release-tests`, `dist-dev`, `windows-cross` | `server` and `cdn` configure with no graphics stack. |

## Run with no window

| Program | Load | Stop | Capture |
|---|---|---|---|
| client | `--demo NAME.luau`, `--script FILE.luau` or `--game FILE` | `--headless --frames N` or `--profile-seconds S` | `--capture out.bmp`, `--capture-sequence DIR` |
| server | `--game FILE` (also a script) | `--ticks N`, `--seconds N` | `--record PATH`, `--replay PATH` |
| studio | `--game FILE`, `--demo NAME.luau` | `--headless --frames N` | `--capture out.bmp`, `--capture-world NAME`, `--run edit\|server\|play` |

- Read script output with `... 2>&1 | grep script`. No error is not proof that it worked.
- `--device ID`, `--landscape` and `--net-profile NAME` play as a phone or on a bad network.
- `just demo-check [frames]` runs the staged scenes and validates their captures.
- `just studio-smoke`, `just client-smoke` and `just ui-check` drive the interface headlessly.

## Tests

Tests are Catch2 suites in each module's `tests/`. `just test` runs only suites the change affects,
and `just test-list` says which.
The `testing` module holds scenario observations and checks, linked only by tests. See [`TESTING.md`](../../docs/TESTING.md).

| When | Use | Runs |
|---|---|---|
| While writing | `just test-fast` | `TEST_TIER("fast")`, no GPU. |
| After a system change | `just test-e2e` | `tests/e2e/`, GPU and `[slow]` included. |
| Before a commit | `just test-pre-commit` | All suites, no GPU, no `[slow]`. |
| Before a pull request | `just preset=ci check-pr` | All but `[slow]`, plus static, determinism, replay and smoke checks. |
| Before a release | `just check` | `check-pr`, then `just test-slow`. |
| GPU cases | `just render-check [filter]` | Vulkan only. |
| One suite | `.cache/build/dev/tests/test_ecs "[changes]"` | Build it first: `just build test_ecs`. Catch2 filters. |
| Across modules | `just unified --all` | Every transport, content and discovery arrangement. |
| Same bytes twice | `just determinism`, `just replay-check` | Server recordings must match exactly. |
| Heap leaks | `just heap-soak`, `just unified-soak` | Fails on live-byte growth. |
| Load and bad networks | `just stress`, `just network-lab`, `just portal-crowd` | Use `release`. |

Checks for one kind of change: `just format-check`, `just test-architecture` (layers),
`just source-check`, `just shader-check`, `just bindings-check`, `just components-check`,
`just hooks-check`, `just typecheck`, `just docs-check`, `just em-dash-check`.
Type-check one script or plugin with `just scriptcheck PATH`.
`just install-hooks` adds a pre-commit check and a pre-push hook that runs `check-pr`.

## Test hooks

`ENGINE_TEST_HOOK(Variable, "test.boundary")` (`engine/core/TestHook.hpp`) forces a fault at a
boundary. A test calls `Arm`, the engine asks `Armed` or `Consume`. List the name in `docs/hooks.toml`
and run `just hooks`. In builds without them `Arm` does not compile. [HOOKS.md](../../docs/engine/HOOKS.md)
lists every hook, also the observation hooks that benchmarks and tools read.

## Measure and profile

| You want | Use |
|---|---|
| Ids of what can be measured | `just bench` (runs nothing) |
| One demo, server or function | `just bench demo.island`, `'demo.lighting*'`, `@big`, `@core`, `@affected` |
| Compare builds | `just bench ID --keep NAME`, `--against NAME`; `--against self` shows noise |
| Panels in the client | F3 statistics, F4 network (needs `--connect`), F5 frame graph, F6 and F7 tabs, F9 debug |
| Frame graph keys | E and Q step raw, q50, q90, max of ten frames; F1 saves a report; F8 writes a snapshot |
| The same in a browser | J statistics, N network, O frame graph, K debug, M wireframe, P screenshot, L script input; with the graph open `[` and `]` tabs, I report, U snapshot |
| All of them as a web page | `--dashboard` on client (port 8737), server (8735), Studio (8739); `--dashboard-port PORT`. Also worlds with tick rates, threads, counters. Works with `--headless`. Module `dashboard` |
| Panels in Studio | F7 statistics, F8 frame graph (`--stats`, `--graph`, `--all-panels`) |
| Server frame graph | `server --graph` in a terminal |
| Flame graph | `--profile-folded PATH` (client, studio), `--profile-out PATH` (server), then `scripts/flamegraph.py` |
| Who holds memory now | CPU and GPU Memory Graph in Studio and in F9 of the client; `precise breakdown` for all inside a system. Use a dev build for the CPU |
| Heap | `--heap-report PATH`, `--heap-growth-limit` (client exits 3) |
| Tracy | attach to a `dev` or `release` build; client `--enable-profiler SECONDS` waits for it |
| Per-frame CSV | client `--frame-timings PATH`. `core_wait_ms` is how long the frame was ready and got no core: take it off before you call a frame slow on a busy machine |
| Job splits | `--flag engine.jobs.occupancy=true` |
| What is updated for nothing | `just updates demo.island`; Updates panel in Studio, Updates tab of F9 in the client; `--updates-report PATH` (client, server) |
| Code that may do so | `just updates-audit [PATH] [--since REF]` reads the source and guesses |

- Add `ENGINE_PROFILE` or `ENGINE_PROFILE_CAT` around real work. One scope feeds Tracy, the frame graph and the heap tags.
- Add `ENGINE_DELTA_ROWS("module.thing.verb", visited, changed)` where work repeats, after every test that could have skipped it.
- Judge speed in `release`, and name preset, card and load. `just bench` times are void when another program used the machine. Its counts hold.
- See [`PROFILING.md`](../../docs/PROFILING.md).

## Fuzz

Fuzz recipes need `clang++-21` and take `[runs]`: `content-fuzz`, `scene-fuzz`, `cell-fuzz`,
`peer-fuzz`, `video-fuzz`, `water-fuzz`, `weather-fuzz`, `vegetation-fuzz`, `procedural-fuzz`,
`input-fuzz`, `device-feed-fuzz`, `shard-fuzz`, `shader-fuzz`, `presentation-fuzz`,
`surface-mask-fuzz`, `fuzz-ui`.

## Tools in `mono.tools`

| Tool | What it does |
|---|---|
| `testrunner` | Runs the suites a change affects. `--all`, `--gpu-tests`, `--tier`, `--slow`, `--list`. |
| `architecture` | Checks the target graph against `expected_graph.json` and writes module pages. |
| `sourcecheck` | Source-text architecture rules (`just source-check`). |
| `smellscan` | String-comparison chains and unnamed integer dispatch (`just smellscan`). |
| `deadcode` | Functions no program reaches (`just dead-code`). |
| `buildoverlap` | Sources compiled more than once (`just build-overlap`). |
| `cachemiss` | The input behind repeated ccache misses (`just cachemiss`). |
| `linecount` | Line counts (`just linecount`). |
| `bindings` | Writes script declarations and the binding manifest (`just bindings`). |
| `apidump` | Library that builds `api-dump.json` for `bindings`. |
| `componentdoc` | Writes the component catalogue from the registry (`just components`). |
| `schemadump` | Writes the runtime schema as TOML (`just schema-dump`). |
| `scriptcheck` | Luau type checker over the engine declarations. |
| `shadercheck` | Checks compiled SPIR-V against SDL's binding contract. |
| `shadercross` | Translates SPIR-V to Metal at build time. |
| `assetc` | Bakes source art into a content store (`just cook`). |
| `contentimport` | Imports named files into the local content store. |
| `planetbake` | Makes the map of a `TerrainPlanet` and pictures of it (`just planet-bake`). |
| `loadtest` | Many real replication clients in one process (`just stress`). |
| `mcpbridge` | Pipes stdio MCP to a running program's `--mcp-port`. |
| `docgen` | Comment filter for the C++ pages of `just docs`. |

`mono.tools/docs` and `mono.tools/emdash` hold no program. `mono.unified_tests` is the harness behind
`just unified`. `mono.client` is the client library and its main.

## Benchmark scenes

Fixed layouts in `builtin_demos/`: `Empty` (fixed cost of an empty world), `BenchmarkSkyGrid`
(editable meshes, materials, lights), `Stress` (the world `just stress` hosts).

## Examples

- [BenchScene.luau](examples/BenchScene.luau): a benchmark scene with a fixed workload.
- [headless.sh](examples/headless.sh): one scene in client, server and Studio with captures.
- [profile.sh](examples/profile.sh): flame graph, frame CSV and heap report.
