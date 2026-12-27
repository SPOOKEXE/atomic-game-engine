# Build and run

This is the command index for this checkout: use `just` from the repository root, and use each program's `--help` for its runtime options.

`just` defaults to `preset=dev`. Override it before the recipe, for example
`just preset=release build` or `just preset=server test`. Build products live in
`.cache/build/<preset>/`. Build and test outputs live under `.cache/`;
documentation generators can update checked-in reference files.

`just clean-build <preset>` previews the size of one build tree. Add `yes` to
delete it, for example `just clean-build release yes`. Other presets and
shared caches are untouched. `just build-prune` previews all non-default builds.

Every Linux preset builds with GCC, and configure refuses any other compiler.
Only the fuzz recipes use `clang++-21`, because libFuzzer needs it. If a build
directory picked up another compiler, run `cmake --preset <name> --fresh`.
This does not change the compiler: `MONO_LINKER=auto` uses LLVM LLD on native
GCC/Linux when its probe succeeds, and otherwise uses the system linker. To
use the system linker, configure with
`cmake --preset dev -DMONO_LINKER=system`;
`MONO_LINK_JOBS` (default `2`) limits concurrent first-party Ninja links. Set
`MONO_LLD` to an `ld.lld` path when CMake cannot find it automatically.

Native GCC/Linux builds use thin archives for first-party static libraries when
the selected archiver supports them. The archives reference objects in the build
tree; packaged executables contain the linked code. Configure with
`cmake --preset dev -DMONO_THIN_ARCHIVES=OFF` when you need standalone `.a` files.
The `dev` and benchmark presets also use thin archives for the
build-only SPIRV-Tools, SPIRV-Cross, HarfBuzz, Luau, ImGui, spdlog and
Roblox-file compression libraries. Set
`-DMONO_THIN_VENDOR_ARCHIVES=OFF` to keep those archives standalone; setting
`MONO_THIN_ARCHIVES=OFF` disables both kinds. Release and distribution presets
leave vendor archives standalone.
Full debug information is retained. Native GCC/Linux builds share two precompiled
headers, one for libraries and one for tests, about 300 MB in each build tree. They
hold standard, glm and Catch2 headers, so an edit to one of those recompiles nearly
every first-party object. Other toolchains build one for each target with more than
two source files. `-DMONO_PCH=OFF` turns both off, and presets with a unity build use
none. A source can compile only because the shared header has an include it lacks:
build once with `-DMONO_PCH=OFF` to find those.

Native GCC/Linux links also compress debug sections with zstd when the selected
linker supports it. All locals and types remain available. Configure with
`cmake --preset dev -DMONO_COMPRESS_DEBUG=OFF` for older debug readers that
cannot read zstd sections. Link compression runs only during linking, so it does not
change compiler-cache keys or the debug information in object files.

On native GCC/Linux, first-party object debug sections also use zstd when the
compiler, assembler and linker support it. This retains full debug information,
but changes compiler-cache keys and requires a rebuild. Set
`-DMONO_COMPRESS_OBJECT_DEBUG=OFF` when a debugger cannot read these objects.
Selected vendor objects use the same compression when both the default and
selected linkers support it. Set `-DMONO_COMPRESS_VENDOR_OBJECT_DEBUG=OFF` to
disable it for those targets.

Compiled SPIR-V is cached in `.cache/shaders/` of the main checkout, outside preset
build trees so `just clean` preserves it. Every git worktree uses the same
directory. Cache keys hash source, compiler, flags and shared shader headers, with
paths relative to the checkout. Each source retains 16 recent variants. Delete
`.cache/shaders/` to discard this cache; `just clean-all` removes all caches.

Every checkout and preset shares one compiler cache. Objects carry paths relative
to the repository root, so run a debugger from there. A compile flag that names the
checkout breaks the sharing for each object it reaches: a test finds the repository
with `engine::testing::SourceRoot()` from `engine/testing/SourceRoot.hpp`.

A build of `all` runs `buildoverlap --check` and fails when code would be compiled
more than once: a source in two targets, an included `.cpp`, a flag that names the
checkout, or a build time macro. It lists every occurrence in one run. Run it on
its own with `just build-overlap --check`.

## Start here

```sh
just setup
just build
just run --stats
```

`just` with no arguments lists every recipe by group: `setup`, `build-check`,
`test`, `check`, `run`, `integration`, `stress`, `fuzz`, `docs`, `bench`, and
`bench-<area>` for render, portal, weather, physics, script, engine, network
and UI benchmarks. `just --groups` prints the group names.

For a specific product, use `just client`, `just server`, `just cdn`,
`just studio`, or `just launcher`. The executables are staged at:

| Program | Path |
|---|---|
| Client | `.cache/build/<preset>/client/client` |
| Server | `.cache/build/<preset>/server/server` |
| CDN | `.cache/build/<preset>/cdn/cdn` |
| Studio | `.cache/build/<preset>/studio/studio` |
| Launcher | `.cache/build/<preset>/launcher/launcher` |

## Presets

| Preset | Use |
|---|---|
| `dev` | Default development build. |
| `release` | Optimized shipping-cost build. |
| `profile` | Instrumented profiling build. |
| `server` | Headless server-only build. |
| `cdn` | Content-origin build. |
| `ci` | Strict CI build. |
| `bench` | Optimized benchmark build. |
| `sims` | Physics, deform and the modules they link, with their suites. Optimized, with asserts and test hooks, and no program. |
| `sims-bench` | The same modules with the `bench` flags and the benchmark binaries. |
| `bench-o0`, `bench-o1`, `bench-o2`, `bench-o3` | Benchmark compiler-optimization comparisons. |
| `dist-dev` | Development distribution build. |
| `windows-cross` | Windows cross-build. |

Configure or build a preset directly:

```sh
just preset=release configure
just preset=release build
just preset=server test
```

For `windows-cross` from Linux, install MinGW and Wine with
`sudo apt install mingw-w64 wine`, then add the Rust target with
`rustup target add x86_64-pc-windows-gnu`. The preset uses native `glslc` at
`.cache/build/release/mono.vendor/shaderc/glslc/glslc`; prepare it with
`just preset=release configure` and `just preset=release build glslc_exe`.
Then run `just preset=windows-cross configure` and
`just preset=windows-cross build`.

## Setup and build

| Recipe | Purpose |
|---|---|
| `setup` | Initialize submodules, shader dependencies, and hooks. |
| `install-hooks` | Install the repository hooks: `pre-commit` (em dashes, unity names, generated bindings and components, for the staged paths) and `pre-push` (`check-pr`). |
| `luau-bump [ref]` | Pin Luau and luau-lsp to one revision, then run `check-pr`. Takes a luau-lsp tag, branch or commit. Default: its newest release. |
| `luau-bump-status [ref]` | Say whether the Luau pins can move, without changing them. Default: the newest luau-lsp release. |
| `ccache [size]` | Show compiler-cache status, or set its size. |
| `configure` | Configure the selected preset. |
| `build [target]` | Build the selected preset, optionally one target. |
| `build-profile [target]` | Build and report current-invocation edge, compiler-cache, and wall-clock timing. |
| `build-profile-check` | Test the build-profile tool. |
| `linker-check` | Check linker selection, archive formats and object rebuilds in a standalone CMake fixture. |
| `compiler-cache-check` | Verify GCC PCH regeneration and compiler-cache hits. |
| `header-batching-check` | Compile small, PCH and unity targets through the shared batching helper. |
| `demo-assets-check` | Check that `DemoAssets` bakes only what changed and removes only its own files. |
| `shader-cache-check` | Verify shader-cache reuse, invalidation, corruption recovery and parallel publication. |
| `build-overlap [args...]` | Find sources compiled more than once, within or across build trees, without building. |
| `cachemiss [args...]` | Name the hashed input behind repeated ccache misses. |
| `clean-build-check` | Check clean-build preview and removal rules. |
| `client-only-configuration-check` | Configure the client-only product and verify its publishing-tool dependencies. |
| `luau-bump-check` | Check that a Luau bump moves both pins or neither. |
| `device-feed-check` | Check the Python producer for virtual devices and its recorded hands. |
| `patched-imgui-check` | Check patched ImGui cache publication, versioning and failure handling. |
| `client` | Build the client. |
| `server` | Build the server. |
| `cdn` | Build the content origin. |
| `studio` | Build Studio. |
| `launcher` | Build the launcher. |
| `build-prune [apply]` | Preview reclaimable preset build trees, or delete them with `yes`. Default: `no`. |
| `clean-build <preset> [apply]` | Preview the size of one preset build tree, or delete it with `yes`. Default: `no`. |
| `clean` | Remove build directories. |
| `clean-all` | Remove all derived files, including test caches. |

Examples: `just build engine_ecs`, `just ccache 20G`, and
`just preset=ci build`.

## Test and check

| Recipe | Purpose |
|---|---|
| `test [args...]` | Run suites affected by the current change. |
| `test-fast [args...]` | Run the `TEST_TIER("fast")` smoke suites, without GPU cases. Use while writing a feature. |
| `test-e2e [args...]` | Run the `TEST_TIER("e2e")` end-to-end suites, GPU and `[slow]` cases included. |
| `test-pre-commit [args...]` | Run every suite without GPU or `[slow]` cases. Use before each commit. |
| `test-pr [args...]` | Run every suite with headless GPU cases, without `[slow]` cases. |
| `test-slow [args...]` | Run only the `[slow]` cases, GPU included. |
| `test-all [args...]` | Run every test suite. |
| `sims-test [suites] [filter]` | Build only physics, deform and what they link, then run their suites from `mono.complexsims/suites`. Defaults: `physics deform`, `~[slow]`. |
| `test-list` | Show selected test suites without running them. |
| `render-check [filter] [backend]` | Run GPU render tests. Defaults: `[render][gpu]`, `vulkan`. |
| `weather-neon [args...]` | Cross-compile the weather suite for aarch64 and run its NEON branch under qemu. Needs `uv` and `qemu-aarch64`; says so and stops when one is missing. |
| `weather-metal` | On a Mac with Xcode: compile the generated MSL with Apple's compiler, run the weather suite, and run the GPU weather cases on the Metal device. Logs and captures go to `.cache/build/release-tests/weather-metal/`. |
| `check-pr` | Run the pull-request gate: static checks and `test-pr`. The pre-push hook runs it. |
| `check` | Run `check-pr`, then `test-slow`. Use before a release. |
| `test-architecture` | Check declared dependency layers. |
| `source-check` | Check source-level architecture rules. |
| `deps-check` | Check dependency records. |
| `orphan-check` | Find generated files with no owner. |
| `orphan-clean` | Remove generated orphan files. |
| `shader-check` | Check shader resource bindings. |
| `components` | Generate component documentation. |
| `components-check` | Check component documentation. |
| `component-descriptions` | List components and class properties without a description. |
| `bindings` | Generate script-binding documentation. |
| `bindings-check` | Check script-binding documentation. |
| `typecheck` | Type-check staged scripts. |
| `typecheck-editor` | Type-check scripts through the Luau language server. |
| `scriptcheck <path> [args...]` | Type-check a plugin folder, project folder or file. See [SCRIPTCHECK.md](docs/engine/SCRIPTCHECK.md). |
| `check-server-is-headless` | Confirm the server stages no presentation assets. |
| `check-cdn-is-bare` | Confirm the CDN build has no unwanted runtime payload. |
| `check-one-node-graph` | Check the node-graph boundary. |
| `format` | Format first-party C++ sources. |
| `format-check` | Check formatting without modifying files. |
| `em-dash-check` | Check first-party prose for em dashes. |

Examples: `just test-fast`, `just test-pre-commit`, and
`just preset=ci check-pr`.

### Test tier cost

Measured on 2026-10-21 on the `dev` preset with 8 runner workers and 777
suites, after a warm build, with other desktop work active. These are wall
times for one run each. Use them to choose a tier, not as benchmarks.

| Tier | Suites | Wall time |
|---|--:|--:|
| `test-fast` | 71 | 8 s |
| `test-pre-commit` | 777 | 73 s |
| `test-pr` | 777 | 91 s |
| `test-all --gpu-tests`, slow cases included | 777 | 22 min |

A case is tagged `[slow]` when it takes ten seconds or more on `dev`. The 41
tagged cases took 2,067 of the 2,519 case-seconds in the full run.

## Run products and tools

| Recipe | Purpose |
|---|---|
| `launch [args...]` | Run the launcher. |
| `run [args...]` | Run the client. |
| `demo` | Run the client with statistics and frame graph enabled. |
| `edit [args...]` | Run Studio. |
| `host [args...]` | Run the headless server. |
| `serve [args...]` | Run the content origin. |
| `materials [count]` | Fetch and publish PBR materials. Default: `100`. |
| `demo-check [frames]` | Run staged scripts and worlds headlessly, then validate BMP captures. Default: `120`. |
| `demo-profile [seconds] [interval] [only]` | Profile every staged demo on the release build with one frame-graph snapshot per interval, then rank the top spans per demo and across demos. Defaults: `10`, `1`, all demos. Output: `.cache/build/release/demo-profile/`. |
| `demo-frame-rates [demo] [options]` | Report the frame rate of each demo in the release client at 2560x1440 and a cap of 240, with the costliest passes and CPU parts of every demo below 238. A report and never a gate. Goes on where it was stopped. Options: `--minutes N`, `--heavy`, `--again`, `--report-only`, `--instruments`. Output: `.cache/demo-frame-rates/`. |
| `demo-frame-rates-check` | Check how that report reads and judges its files. Needs no GPU. |
| `mcp [port] [args...]` | Run Studio's MCP bridge. Defaults: `8738`, `--width 1600`. |
| `luau-lsp` | Build the vendored Luau language server. |
| `unified [args...]` | Run unified client/server arrangements. |
| `ui-lab [args...]` | Open the UI lab in the client. |

Examples: `just run --stats`, `just host --ticks 300`,
`just serve --root ./content`, and `just mcp 8738 --width 1600`.

### Run one game on several machines

One machine is the driver. It runs the main world and gives the worlds named by
`--remote-world` to hosts that join it. Players connect to the driver and are sent
on when they teleport.

Make a key once and put it in `server.ini` on every machine, readable only by the
account that runs the server. `--host-key` works too, but a command line is visible
to other users of the machine.

```sh
printf '[server]\nhost-key = %s\n' "$(openssl rand -hex 32)" > server.ini
```

```sh
# The driver, at 10.0.0.1.
server --config server.ini --game game.agame --listen 7000 \
  --accept-hosts 7100 --remote-world Arena --checkpoint-seconds 10

# Each other machine, with its own name.
server --config server.ini --game game.agame --listen 7000 \
  --join 10.0.0.1:7100 --host alpha
```

| Flag | Where | Purpose |
|---|---|---|
| `--accept-hosts PORT` | driver | TCP port the hosts join on. |
| `--remote-world NAME` | driver | A world to place on a host. Repeat it for more. |
| `--checkpoint-seconds N` | driver | Keep a copy of each hosted world this often. Without it, a world whose host dies starts again from the game. |
| `--gather-hosts N` | driver | Wait for this many hosts before the first world is placed. Default: `1`. |
| `--spawn-hosts-after N` | driver | Start a host on the driver's machine for a world nobody took in this many seconds. Default: never. |
| `--join HOST:PORT` | host | The driver to join. |
| `--host NAME` | host | What this host is called. It must be unique. |
| `--host-address IP` | host | Where players reach this host, when that is not the address the driver sees. |

- When the driver accepts players, each host holds one world. Run one more host
  than there are worlds to have a spare. Hosts that do not listen hold
  `--worlds-per-host` worlds each.
- When a host dies, its worlds start on another host from their last copy. Players
  who were on it go back to the driver, which takes the client about 30 seconds to
  decide when the machine vanished without closing the connection.
- A world that loses three hosts in a row within a minute of starting is held down,
  and the driver's log says so.
- Every machine needs the same engine version, the same game and the same content
  store. The first two are checked when a host joins.
- Keep the machines on one local network. The driver and its hosts exchange
  messages several times a tick, and a slow link slows every world.
- A host exits when its driver goes away. Run it under a service manager that
  starts it again. It looks for the driver for 30 seconds before it gives up.
- The driver itself is not replaced. When it dies, the game is down until it is
  started again.
- `engine_info` on the driver's MCP port lists the hosts and where each world is.

Scripts start from their first line when a world comes back, so a script that builds
the world must look for what is already there.

### Let game scripts reach other machines

Only server scripts can send HTTP requests and use WebSockets, and they reach
nothing until the person running the program allows it. The server takes these
options, and so does Studio for the server side of Run and Play. The client has
none:

| Flag | Setting | Purpose |
|---|---|---|
| `--http-request HOST[:PORT]` | `script.http-request` | A place scripts may send HTTP and HTTPS requests to. `HOST` alone is ports 80 and 443, and `HOST:*` or `localhost` is any port. Repeat it for more. Default: none. |
| `--websocket-connect HOST[:PORT]` | `script.websocket-connect` | A place scripts may open a WebSocket to, `ws` or `wss`. `HOST` alone is ports 80 and 443, and `HOST:*` or `localhost` is any port. Repeat it for more. Default: none. |
| `--websocket-listen PORT` | `script.websocket-listen` | A port scripts may listen on, on `127.0.0.1`. `ADDRESS:PORT` listens there instead, and `0` is any free port. Repeat it for more. Default: none. |
| `--websocket-origin ORIGIN` | `script.websocket-origins` | A web origin whose pages may connect to a script's server, or `*`. Repeat it for more. Default: none. |
| `--tls-ca FILE` | `script.tls-ca` | A certificate authority to believe for `https` and `wss` as well as the operating system's, in PEM or DER. It is for a private service. Repeat it for more. Default: none. |

```sh
server --game game.agame --listen 7000 --http-request api.example.com \
  --websocket-connect bots.example.com:9001 --websocket-listen 0.0.0.0:8080
```

An option replaces what a settings file says for the same list. The driver passes
its list to the host processes it starts; a host that joins from another machine
uses its own. [SCRIPT_HTTP.md](docs/engine/SCRIPT_HTTP.md) and
[SCRIPT_WEBSOCKETS.md](docs/engine/SCRIPT_WEBSOCKETS.md) have the script side and the
limits.

## Documentation and schemas

| Recipe | Purpose |
|---|---|
| `docs` | Generate the API and project documentation site. |
| `docs-serve [port]` | Generate and serve the site. Default port: `8000`. |
| `docs-check` | Check generated documentation and public API coverage. |
| `docs-pages` | Generate module pages. |
| `docs-pages-check` | Check generated module pages. |
| `schema-dump` | Write `docs/schema.toml` and `docs/schema-data.toml`. |
| `hooks` | Write `docs/engine/HOOKS.md` from `docs/hooks.toml`. |
| `hooks-check` | Check the hook registry, its page and the presets that ship without test hooks. |
| `hooks-release-check [preset]` | Fail when a built `release` program contains a test hook name. |
| `smellscan [args...]` | Scan C++ for string-comparison chains and unnamed integer dispatch. |
| `linecount [args...]` | Run the source line-count tool. |
| `dead-code [args...]` | Report functions no program can reach (`--list`, `--tests`, `--filter TEXT`, `--skip-destructors`). |

Documentation is written to `.cache/build/<preset>/docs/`; use
`just docs-serve` to browse it locally.

## Benchmarks and profiling

Benchmark output is printed to the terminal unless a recipe names an output
directory. Use the `bench` preset for comparable measurements.

Select one benchmark by its exact original name with `--benchmark`; it combines
with `--suite`, and missing, empty or unmatched selections fail before any
benchmark runs or report is printed. So does an option or a suite the binary
does not know. `--list` names the benchmarks and runs none. For example:

```sh
.cache/build/bench/bench/bench_client --suite client.bench.update-cadence.native --benchmark 'Native complex authored cadence, whole harness' --samples 1 --warmup-samples 0
```

CPU FrameGraph's `250 ms` setting is the aggregation window, not a frame
duration. Structural averages can place CPU spans at overlapping mean positions;
separate rows preserve those values without claiming parallel execution. GPU time
is in the GPU FrameGraph panel (Studio) and F9 tab (client), because query
results arrive several frames late and have no correlated CPU start. Its device
ranges keep their own start offsets. Off, its `precise breakdown` records one
range per frame; on, one range per shader pass. Both frame graphs and both heap
panels record only while they are drawn and enabled. `submit.scene SDL handoff` identifies time in
the backend submission call separately from engine submission bookkeeping.

| Recipe | Purpose |
|---|---|
| `bench [args...]` | Run selected affected benchmarks. |
| `bench-all [args...]` | Run every benchmark. |
| `bench-accept [args...]` | Accept benchmark baselines. |
| `domain-runtime-memory-bench [build_preset]` | Measure prepared image evaluation and audio mixing heap payload, per-call peaks, and full output checks. Default: `bench`, with heap hooks required. Diagnostic timings are invalid; output stays on stdout. |
| `domain-render-memory-bench [build_preset]` | Run eight GPU imagegraph cases, eight populated-grid cases, and four blank-grid cases with tracked C++ heap diagnostics and logical GPU counters. Default: `bench`; timings are invalid and GPU driver commitments are excluded. |
| `domain-runtime-latency-bench [trials] [warmups] [build_preset]` | Measure prepared audio mixing, image evaluation, and two offscreen Vulkan renderer suites. Defaults: `101`, `8`, `bench`; heap profiling is disabled. |
| `domain-runtime-verify [build_preset]` | Build and verify image/audio heap probes and cold/warm procedural delivery against their full output checks. Default: `bench`. The manual build workflow runs the same checks on Linux, Windows and macOS when `domain_benchmarks=true`; output stays on stdout and timings remain invalid. |
| `procedural-delivery-bench [build_preset] [memory]` | Check cold and warm signed directory delivery for four procedural scenes, with full cache-byte and installed-scene parity. Defaults: `bench`, `0`; use `1` for heap counters, which invalidate timing. This is a diagnostic workload, not a performance measurement. Source bundle bytes exclude manifests and network traffic; output stays on stdout. |
| `vegetation-bench [samples] [build_preset]` | Measure growing a plant, placing and meshing a chunk, and the tick of a settled layer, without graphics. Defaults: `5`, `bench`. |
| `weather-bench [samples] [build_preset]` | Measure seeded weather, packing, clocks, assemblies, sparse residency, events and the stateful solver without graphics. Defaults: `5`, `bench`; use `bench-o0` for unoptimized costs. |
| `weather-descriptor-bench [samples] [build_preset]` | Measure device-free weather GPU descriptor preparation. Defaults: `5`, `bench`. |
| `weather-residency-bench [samples] [build_preset]` | Measure actual sparse cloud page selection, retained maintenance and teleports without graphics. Defaults: `5`, `bench`. |
| `weather-temporal-bench [samples] [build_preset]` | Measure temporal invalidation, periodic displacement and cloud composition without graphics. Defaults: `5`, `bench`. |
| `weather-shadow-bench [samples] [build_preset]` | Measure shadow caster bounds, cascades, low-sun fades and retained revisions without graphics. Defaults: `5`, `bench`. |
| `weather-effects-bench [samples] [build_preset]` | Measure weather emission and roof/ground visibility against published geometry without graphics. Defaults: `5`, `bench`. |
| `weather-gpu-bench [samples] [build_preset] [width] [height] [shadow_resolution] [scene] [frames] [profile]` | Open a GPU device and measure sparse weather generation, reuse, integration and tracked memory. Scenes: `inactive`, `empty`, `simple`, `busy`, `complex`. Profiles: `cumulus`, `stratus`, `storm`, `voxel`. Defaults: `3`, `bench`, `1920`, `1080`, `256`, `simple`, `512`, `cumulus`. Shadow resolution must be a power of two in `32..2048`. |
| `ray-gpu-bench [samples] [build_preset] [width] [height] [family] [scene] [frames] [projection] [boundaries]` | Measure real renderer ray consumers. Families: `all`, `trace`, `volume`, `environment`, `fallback`, `god-rays`, `lens`, `capture`, `mirror`, `refraction`. Scenes: `all`, `inactive`, `empty`, `simple`, `busy`, `complex`. Projections: `perspective`, `orthographic`, `oblique`, one per invocation. Defaults: `1`, `bench`, `1920`, `1080`, `all`, `all`, `512`, `perspective`, `0`. Set `boundaries=1` for the untimed volume-complex boundary proof. |
| `ray-volume-noise-bench [samples] [build_preset] [width] [height] [frames] [projection]` | Time the complex local-volume scene with `NoiseScale=4`, keeping 16 volumes, 64 view steps and 32 shadow steps. This higher-frequency control does not prove every cache lookup misses. Defaults: `1`, `bench`, `1920`, `1080`, `512`, `perspective`; untimed boundary subcases are off. |
| `physics-raycast-bench [trials] [warmups] [build_preset] [memory]` | Measure public physics raycasts against mixed shapes and mesh geometry. Defaults: `101`, `3`, `bench`, `0`; set `memory=1` for heap counters, which invalidate timing. |
| `weather-ground-bench [trials] [warmups] [build_preset] [memory]` | Measure weather ground-height physics-ray callers. Defaults: `101`, `3`, `bench`, `0`; set `memory=1` for heap counters, which invalidate timing. |
| `character-queries-bench [trials] [warmups] [build_preset] [memory]` | Measure character portal-query callers without graphics. Defaults: `101`, `3`, `bench`, `0`; set `memory=1` for heap counters, which invalidate timing. |
| `viewport-queries-bench [trials] [warmups] [build_preset] [memory]` | Measure Studio viewport ray callers through the headless Studio ImGui benchmark; no GPU is needed. Defaults: `101`, `3`, `bench`, `0`; set `memory=1` for heap counters, which invalidate timing. |
| `input-fuzz [runs] [compiler]` | Fuzz the input map and profile readers and the action evaluator with AddressSanitizer and UBSan. Defaults: `10000`, `clang++-21`. |
| `device-feed-fuzz [runs] [compiler]` | Fuzz the device bridge's message reader and its queue with AddressSanitizer and UBSan. Defaults: `10000`, `clang++-21`. |
| `weather-fuzz [runs] [compiler]` | Fuzz complete weather checkpoint decoding with AddressSanitizer and UBSan. Defaults: `10000`, `clang++-21`. |
| `vegetation-fuzz [runs] [compiler]` | Fuzz the vegetation species recipe reader with libFuzzer, AddressSanitizer and UBSan. Defaults: `20000`, `clang++-21`. |
| `procedural-fuzz [runs] [compiler]` | Fuzz portable procedural inputs, PRD1 descriptions, and script state snapshots with libFuzzer, AddressSanitizer, and UBSan. Defaults: `10000`, `clang++-21`. |
| `water-fuzz [runs] [compiler]` | Fuzz the saved water region reader with AddressSanitizer and UBSan. Defaults: `20000`, `clang++-21`. |
| `peer-fuzz [runs] [compiler]` | Fuzz the readers of what scripts' WebSocket peers and HTTP servers send, with AddressSanitizer and UBSan. Defaults: `1000000`, `clang++-21`. |
| `cell-fuzz [runs] [compiler]` | Fuzz the streaming cell bundle parser with AddressSanitizer and UBSan. Defaults: `20000`, `clang++-21`. |
| `content-fuzz [runs] [compiler]` | Fuzz the FBX, Blender and Photoshop importers and the clip, pose, mesh and texture readers with AddressSanitizer and UBSan. Defaults: `20000`, `clang++-21`. |
| `video-fuzz [runs] [compiler]` | Fuzz the MPEG-1 container walk and picture decoder with AddressSanitizer and UBSan. Defaults: `20000`, `clang++-21`. |
| `imagecodec-bench [samples]` | Measure CPU image imports at 1080p and print results to stdout. Default: `5`. |
| `ui-headless-bench [samples]` | Measure ImGui layout and frozen draw signatures without a GPU. Default: `5`. |
| `node-canvas-bench [samples]` | Measure a 1,000-node, 2,000-wire NodeCanvas: idle, pan, hover, press, drag and wire-pull frames, with real fonts and no GPU. Default: `7`. |
| `studio-interface-bench [samples] [build_preset]` | Measure toolbar, Preferences, retained 250 ms CPU FrameGraph, and idle content scans without a window or GPU. Defaults: `5`, `bench`; use `bench-o0` for unoptimized engine costs. |
| `studio-replication-stress-bench [samples] [build_preset]` | Measure the actual Studio link with 20,000 moving Parts, replica delivery, and acknowledgements. Defaults: `3`, `bench`. |
| `client-frame-bench [samples] [build_preset]` | Measure idle content demand, visibility and actual PreRender systems. Defaults: `5`, `bench`; use `bench-o0` for unoptimized costs. |
| `view-graph-lookup-bench [samples] [build_preset]` | Compare pipeline node scans and indexed lookup. Defaults: `5`, `bench`; use `bench-o0` for unoptimized costs. |
| `instance-packing-bench [samples] [build_preset]` | Measure instance conversion and residency with centered and off-center meshes. Defaults: `5`, `bench`; inline conversion is optimized in the benchmark translation unit. |
| `surface-capture-plan-bench [samples] [build_preset]` | Measure CPU planning for 320 visible mirror roots with one bounce and retained buffers. Defaults: `3`, `bench`; no GPU work is included. |
| `frame-plan-bench [samples]` | Measure CPU frame planning, including the default PBR pipeline. Default: `5`. |
| `frame-plan-cache-bench [samples]` | Compare installed-pipeline diagnostic cache misses and hits. Default: `5`. |
| `render-preparation-bench [samples]` | Measure render-preparation work. Default: `5`. |
| `render-recording-bench [samples]` | Measure moving 128x128 views with zero or 1,024 resident meshes. Default: `3`. The zero-mesh row always has no authored compute, even with `MONO_RENDER_RECORDING_COMPUTE=1`; that option applies to the 1,024-mesh rows. |
| `keep-loaded-filter-bench [samples]` | Compare copying 100,000 default Parts with retaining their draw span, plus resident and missing named meshes. Default: `5`. |
| `ordinary-particle-bench [samples]` | Measure ordinary emitter preparation, actual upload bytes, dispatch lanes, and delayed Vulkan pass timings. Default: `1`; waits are outside CPU recording spans. |
| `volume-light-stress [frames]` | Check lighting stress scene, selection costs, and Vulkan fog stress. Default: `120`. |
| `lighting-stress-scene [frames]` | Run the 256 point, 256 spot, 256 fog volume scene. Default: `720`. |
| `data-capture-hook-bench [samples]` | Measure renderer data-capture hooks. Default: `5`. |
| `gpu-texture-atlas-bench [samples]` | Measure GPU texture-atlas work. Default: `1`. |
| `gpu-particle-field-bench [samples]` | Measure GPU particle-field presets. Default: `1`. |
| `ray-trace-bench [samples]` | Measure geometry trees, 65,536-ray batches and the reference path tracer. Needs a GPU. Default: `5`. |
| `upscale-bench [samples]` | Measure the search for moved rows and each upscaling method from half size. Needs a GPU. Default: `5`. |
| `ray-build-bench [samples]` | Measure building the trees and posing the meshes that rays meet, each beside a plain loop. No GPU. Default: `20`. |
| `ray-arrival-bench [samples]` | Measure how long the scene that rays meet holds a frame up while a world streams in. Needs a GPU. Default: `1`. |
| `ray-lighting-bench [samples]` | Measure each ray traced frame, pass by pass, beside the raster one it is built on. Needs a GPU. Default: `5`. |
| `check-bench-render-shaders` | Confirm benchmark shader staging. |
| `medium-render-profile [seconds]` | Capture a medium render profile. Default: `15`. |
| `scene-fuzz [runs] [compiler]` | Fuzz the readers of component rows, pipeline and material graphs, and baked shader programs. Defaults: `20000`, `clang++-21`. |
| `shader-fuzz [runs] [compiler]` | Fuzz cooked shader parsing. Defaults: `10000`, `clang++-21`. |
| `presentation-fuzz [runs] [compiler]` | Fuzz presentation-message parsing. Defaults: `10000`, `clang++-21`. |
| `fuzz-ui [runs] [compiler]` | Fuzz GUI documents, text, bindings, and bake SVGs. Defaults: `1000`, `clang++-21`. |
| `bakegraph-pipeline-set-bench [samples]` | Measure lookup across a large pipeline set. Default: `5`. |
| `portal-exchange-bench [samples]` | Measure portal exchange. Default: `5`. |
| `portal-ambient-bench [samples]` | Measure portal ambient codec work. Default: `5`. |
| `portal-directional-bench [samples]` | Measure portal directional codec work. Default: `5`. |
| `portal-ambient-profile [samples]` | Capture portal ambient profiling. Default: `5`. |
| `script-binding-bench [samples]` | Measure Luau script bindings. Default: `5`. |
| `spatial-hashgrid-bench [samples]` | Measure spatial hash-grid work. Default: `5`. |
| `parallel-grid-bench [samples]` | Measure parallel grid work. Default: `5`. |
| `kinematic-broadphase-bench [samples]` | Measure kinematic broad-phase work. Default: `5`. |
| `persistent-island-bench [samples]` | Measure persistent physics islands. Default: `5`. |
| `persistent-manifold-bench [samples]` | Measure persistent contact manifolds. Default: `5`. |
| `speculative-contact-bench [samples]` | Measure speculative contacts. Default: `5`. |
| `triangle-bvh-bench [samples]` | Measure triangle BVH work. Default: `5`. |
| `terrain-collision-build-bench [samples]` | Measure terrain collision rebuilding. Default: `5`. |
| `continuous-collision-bench [samples]` | Measure continuous collision. Default: `5`. |
| `dynamic-bvh-bench [samples]` | Measure dynamic BVH work. Default: `5`. |
| `simulation-sweep [samples]` | Measure simulation configurations. Default: `5`. |
| `simulation-publish-sweep [samples]` | Measure simulation publication. Default: `3`. |
| `priority-refinement-bench [samples]` | Measure refined multi-row replication publishing. Default: `5`. |
| `changed-rows-bench [samples]` | Measure publish cost against changed rows. Default: `5`. |
| `recovery-rows-bench [samples]` | Measure recovery-row re-offer work. Default: `5`. |
| `bench-mesh-lod [samples]` | Measure mesh LOD generation. Default: `5`. |
| `ab-bench --a CMD [--b CMD] [--pairs N] [--skip TICKS]` | Run two commands in interleaved pairs and report the paired change in wall time, user-mode instructions, cycles, cache misses and every span of a `{out}` capture. `--equal REGEX` fails on a differing hash. Without `--b` it reports on one. |
| `ang-bench [samples] [build_preset]` | Measure node graph runner hooks and the size where `Parallel` waves pay off. Defaults: `51`, `bench`. |
| `sims-bench <suite> [args...]` | Build only `bench_physics` or `bench_deform` with the `bench` flags and run it with the arguments given, for example `just sims-bench deform --suite engine.deform.bench.cloth-solvers`. |
| `cloth-solver-bench [samples]` | Measure cloth steps under XPBD and VBD. Default: `5`. |
| `cloth-capture [directory] [ticks] [every]` | Play ClothBench and Cloth on a headless server and write what each solver step was given. Compare two captures with `diff -r` to check two builds simulate both demos to the bit. Defaults: `.cache/cloth-steps`, `600`, `100`. |
| `cloth-replay-bench [demo] [repeats] [only] [solver] [directory]` | Run captured steps again: CPU time, stretch, depth and a hash of the answer for each cloth, then time and counts by solver phase. `only` keeps files whose name holds it; `solver` is `vbd` or `xpbd`. Defaults: `ClothBench`, `20`, empty, empty, `.cache/cloth-steps`. |
| `device-cloth-bench [samples]` | Measure sheets of cloth solved on the CPU against the same ones on a headless device. Needs a GPU. Default: `1`. |
| `demo-bench [label]` | Capture the fixed demo set in three separate fifteen-second processes each, on the `profile` preset. Default: `current`. |
| `version-impact [baseline]` | Build this version and a baseline, run every demo on both, and write the comparison to `docs/version-impacts/<timestamp>-<version>-version-impact.md`, which git ignores. A demo that costs more is reported and does not fail the run. Default: the newest release tag before `VERSION`. |
| `engine-stress-bench [samples] [gpu]` | Run every module's stress target and print one table. Set `gpu` to `1` to add the GPU suites. Defaults: `5`, `0`. |
| `datastore-sqlite-bench [samples]` | Measure saving a complete DataStore snapshot to a disposable SQLite file. Default: `5`. |
| `ecs-removal-bench [build_tree]` | Compare synchronous descendant-removal fan-out at several hierarchy depths. Default: `bench`. |
| `examples-motion-bench [samples]` | Measure the example orbit and spin systems. Default: `5`. |
| `mcp-control-profile` | Measure MCP discovery, capture dispatch and provider lifecycle on the `release` preset. |
| `metrics-lookup-bench` | Measure tagged Metrics lookup. |
| `procedural-delivery-latency-bench [trials] [warmup_trials] [build_preset]` | Measure repeated generation, signed publication and scene installation. Defaults: `101`, `2`, `bench`. |
| `procedural-pipeline-bench [samples] [trials] [build_preset]` | Measure regional generation, scene activation and ordinary cooked assets. Defaults: `1`, `128`, `bench`. |
| `procedural-pipeline-bench-o0 [samples] [trials]` | Run the same measurement with unoptimized engine libraries. Defaults: `1`, `1`. |
| `scheduler-timing-bench [samples]` | Time the scheduler fixtures, each with a fresh heap-profile tree. Default: `5`. |
| `computegraph-bench [samples] [build_preset]` | Measure GPU buffer compute plans and stable compaction, checked against CPU bytes. Defaults: `1`, `bench`. |
| `data-capture-gpu-profile [captures]` | Repeat a fixed headless Vulkan data-capture workload on the `release` preset. Default: `30`. |
| `enginegraph-bench [samples] [build_preset]` | Measure engine graph compilation and prepared traversal without a device. Defaults: `101`, `bench`. |
| `gpu-imagegraph-bench [samples]` | Measure cold, edit and cache-hit image graph work on Vulkan. Default: `1`. |
| `graph-pipeline-bench [samples] [build_preset]` | Measure shared graph compilation and domain execution. Defaults: `101`, `bench`. |
| `grid-composite-bench [frames] [build_preset]` | Measure the blank Studio grid: GPU samples, CPU recording and tracked memory. Defaults: `120`, `bench`. |
| `imagegraph-anatomy-bench [samples] [build_preset]` | Measure a 2048 tile, 20-node image graph cook on Vulkan. Defaults: `5`, `bench`. |
| `imagegraph-bench [samples]` | Measure static 2D image composition, its allocations and budget checks. Default: `5`. |
| `msl-translation-bench [samples]` | Measure runtime SPIR-V to MSL translation. Default: `5`. |
| `pipeline-admission-bench [samples] [memory]` | Measure renderer admission of authored pipeline documents without a device. Defaults: `101`, `0`. |
| `ray-environment-tornado-bench [samples] [build_preset] [width] [height] [frames] [projection]` | Measure TornadoSim's Storm cloud deck with 32 steps and exact HDR repeatability checks. Defaults: `1`, `bench`, `1920`, `1080`, `512`, `perspective`. |
| `render-catalogue-bench [samples] [startup_samples] [build_preset]` | Measure render schemas, startup registration and one-operation CPU planning. Defaults: `101`, `101`, `bench`. |
| `render-node-dispatch-bench [samples] [build_preset]` | Compare backend node table construction and current-recording binding. Defaults: `5`, `bench`. |
| `scene-skinning-bench [samples]` | Measure whole-rig pose resolution without a device. Default: `5`. |
| `wormhole-gpu-bench [build_preset] [width] [height] [frames] [fps] [jobs]` | Measure wormhole march steps per lensed pixel, lens pass and cube update GPU time at 4K with four mouths of mixed shape. Defaults: `bench`, `3840`, `2160`, `120`, `30`, `4`. |
| `convex-hull-bench [samples]` | Measure convex-hull build phases and the memory the result keeps. Default: `5`. |
| `editable-mesh-stream-bench [samples]` | Compare EditableMesh stream edits with replacing the whole mesh. Default: `5`. |
| `physics-cell-size-counterbalance [samples]` | Repeat pile, stack, scattered and mixed-scale cell orders in fresh processes. Default: `5`. |
| `physics-cell-size-sweep [samples]` | Compare grid cells on the dense pile and stacked/scattered controls. Default: `5`. |
| `physics-contact-policy-bench [samples]` | Measure what contact reports and contact rules cost a tick of 4,000 awake boxes. Default: `20`. |
| `physics-destruction-soak` | Shoot down twelve rounds of walls with refused groups, limits that are not numbers and welds to removed parts, and check each destruction limit holds and memory comes back. |
| `physics-destruction-bench [samples]` | Measure breakable structures of 512 and 4,096 pieces standing, struck and coming down. Default: `20`. |
| `physics-pile-cell-bench [samples]` | Compare candidate counts and stage costs for the deterministic 4,000-body pile. Default: `1`. |
| `physics-rigid-quality [only] [large] [ticks] [replay]` | Measure rigid solver time and stack quality. Defaults: empty, `0`, `60`, `240`. |
| `physics-stress-replay [only] [repeats] [work] [workers] [directory]` | Replay the `falling`, `landing` and `churn` moments of the StressPhysics demo's 100,000 blocks: time by span, worker occupancy, contact facts and a hash that tells whether two builds answer alike. The first run plays the scene to write the moments. `work` raises the tick's work limit, in millions of units. Defaults: empty, `5`, `0`, `0`, `.cache/stress-moments`. |
| `gui-pointer-bench [samples] [memory]` | Measure screen and spatial pointer routing without a device. Defaults: `101`, `0`. |
| `playergui-projection-bench [samples]` | Measure ordinary GUI copy refresh with a real 1080p EditableImage payload. Default: `5`. |
| `studio-delete-bench [build_tree] [memory]` | Measure deleting and undoing real Studio selections. Defaults: `bench`, `0`. |
| `publication-proof-bench [samples] [build_preset] [memory]` | Measure quiet and active publishing. Set `memory` to `1` for allocations, which invalidates timing. Defaults: `5`, `bench`, `0`. |
| `replication-attributes-bench [samples] [build_preset]` | Measure attribute exports and writes across 20,000 rows. Defaults: `5`, `bench`. |
| `studio-playlink-bench [samples] [build_preset] [memory]` | Measure quiet and active Studio Play frames. Set `memory` to `1` for heap counters. Defaults: `5`, `bench`, `0`. |
| `script-compute-bridge-bench [trials] [warmups] [build_preset] [memory]` | Measure Luau and JavaScript compute submission through GPU completion and release. Defaults: `101`, `3`, `bench`, `0`. |
| `script-input-dispatch-bench [samples]` | Measure input dispatch through both VMs. Default: `5`. |
| `virtual-device-bench [samples]` | Measure the virtual device pump under a full burst through both VMs, with and without callbacks. Default: `5`. |
| `script-source-mirror-bench [samples]` | Measure script source mirroring for cached LocalScripts. Default: `5`. |
| `scriptjs-property-access-bench [samples]` | Measure QuickJS property reads and writes. Default: `5`. |
| `update-cadence-native-bench [samples] [build_preset] [memory]` | Measure native cadence users: physics, animation and curved beams. Defaults: `1`, `bench`, `0`. |
| `update-cadence-native-promotion-bench [samples] [build_preset] [memory]` | Measure repeated native cadence promotion. Defaults: `1`, `bench`, `0`. |
| `update-cadence-town-bench [samples] [build_preset] [memory]` | Measure the paired town scripts in Luau and JavaScript. Defaults: `1`, `bench`, `0`. |
| `update-cadence-town-promotion-bench [samples] [build_preset] [memory]` | Measure repeated town cadence promotion in both VMs. Defaults: `1`, `bench`, `0`. |

Set `MONO_GPU_BUDGET_PERCENT` to an integer from `1` through `100` to pace a
supported GPU benchmark; unset keeps the legacy unpaced behavior. Seven exact
suites currently support it: `engine.render.bench.ray-consumers`,
`engine.render.bench.recording-batch`, `engine.render.bench.weather-gpu`,
`engine.render.bench.imagegraph_gpu`, `engine.render.bench.grid-composite`,
`engine.render.bench.computegraph`, and
`engine.render.bench.scriptcomputebridge`. Unsupported quota settings,
unsupported suites, missing suite selection, and malformed requests are
refused before device initialization. For example, run the existing recipe as
`MONO_GPU_BUDGET_PERCENT=25 just ray-volume-noise-bench`.

At 25 percent, each completed frame or job starts from idle with native queues
drained, charges a conservative host-active envelope A, then enforces 3A idle
before starting the next job. Idle time earns no credit. A frame or job already
in flight can burst: this cooperative budget does not preempt GPU work or cap
SM use, instantaneous power, or VRAM. CPU and RAM limits are separate. Outer
`BENCH` latency includes the enforced rests and must be labeled accordingly;
existing internal work timings exclude rests. Report budget metadata separately.
The percentage describes the pacing policy, not observed GPU telemetry or a
universal guarantee. Monitor the printed budget counters to check the charged
envelope and enforced wait for each invocation.
Run GPU benchmark processes serially; the percentage is per process and does not
aggregate across concurrent jobs or desktop applications.
Internal latency clocks exclude enforced rests. Whole-loop heap windows retain
their start and end endpoints, so rests inside a window lengthen its elapsed
time; do not attribute that added wall time to allocations. GPU unit tests do
not read or enforce this setting.

The ray and weather benchmarks sample GPU pass timestamps one frame in four.
With 512 configured frames, passes running on every sampled frame yield 128
observations. Conditional or inactive passes can yield fewer or zero. Each
timing vector reports `<name>_tail_insufficient=1` below 100 samples, including
the shorter cold and maintenance phases. CPU vectors count their own samples.

The prototype's 12 ms combined weather GPU budget was met by this one-layer,
1920x1080 Vulkan fixture on an RTX 4090 with one 256x256 shadow cascade.
Concurrent GPU residency affected timing variance; this measurement does not
establish a universal frame guarantee or a quality ranking. The default matches
authored shadow resolution. Compare lower-quality maps with
`just weather-gpu-bench 3 bench 1920 1080 64` and
`just weather-gpu-bench 3 bench 1920 1080 128`.
`MONO_WEATHER_GPU_BENCH_SHADOW_RESOLUTION` sets the same value when running the
benchmark executable directly; invalid values are refused before SDL
initialization. Set `MONO_WEATHER_GPU_BENCH_VIEWS=2` to draw a second view whose
cloud shadows are half as strong, so that it needs its own map. Set
`MONO_WEATHER_GPU_BENCH_TICK` to choose its initial
canonical tick, for example `MONO_WEATHER_GPU_BENCH_TICK=128`; the benchmark
prints `initial_tick` and refuses values that leave its eight-tick phase open to
overflow. Its default is `0`.

Profile and soak outputs are retained under `.cache/`, including
`.cache/medium-render-profile/`, `.cache/heap-*.txt`, and
`.cache/build/<preset>/`.

## Runtime and integration checks

| Recipe | Purpose |
|---|---|
| `studio-smoke [game] [out] [meshes]` | Headlessly run Studio and capture images. Defaults: empty game, `.cache/studio-smoke.bmp`, `.cache/studio-meshes.bmp`. |
| `client-smoke` | Headlessly exercise a client UI interaction. |
| `packaged-tornado-audio` | Check that TornadoSim finds its shipped sounds without a content store. |
| `ui-check` | Capture and compare client UI output. |
| `studio-virtual-camera-capture` | Capture the View-menu virtual-camera lock, inspection view and unlock. |
| `ui-live-check [args...]` | Exercise the UI lab through the native desktop input path. |
| `ui-test` | Rerun the UI lab contract suite, including after script-only edits. |
| `client-exit` | Check headless and windowed client shutdown. |
| `heap-soak [seconds] [limit] [warmup] [scenes]` | Detect client heap growth. Defaults: `60`, `8192`, `15`, `Rings Particles Meshes Interface StressPhysics`. |
| `studio-resize` | Check Studio window resizing. |
| `unified-soak [seconds] [limit] [warmup] [entities]` | Detect unified-arrangement heap growth. Defaults: `25`, `8192`, `8`, `64`. |
| `determinism [entities] [ticks]` | Check deterministic server simulation. Defaults: `512`, `200`. |
| `replay-check [entities] [ticks]` | Replay a recording of the default scene, then one of a `--game` script with joints. Both must match byte for byte. Defaults: `256`, `120`. |
| `stress [label] [clients] [seconds] [port]` | Run a server load test. Defaults: `baseline`, `200`, `45`, `45100`. |
| `stress-motion [label] [clients] [seconds] [port] [window]` | Run motion load testing. Defaults: `motion-baseline`, `1`, `20`, `45200`, `30`. |
| `stress-random-motion [label] [clients] [seconds] [port] [window] [seed] [every]` | Run fixed-seed random-motion load testing. Defaults: `random-motion`, `200`, `45`, `45300`, `30`, `1`, `30`. |
| `character-step-cost` | Measure the character controller step per character with 300 walkers. |
| `crowd-stress [frames]` | Run the 300 character crowd with simulation and animation LOD. Default: `600`. |
| `crowd-tick-cost` | Measure the 300 character crowd tick with and without simulation LOD. |
| `integrated-stress [seconds] [port]` | Run eight remote worlds, 200 moving clients and a signed CDN cohort. Use the release preset. Defaults: `45`, `45100`. |
| `portal-crowd [clients] [crossings] [seconds]` | Walk clients through the doors between four worlds, then four times round a loop of two, and check that every body arrives once, by the right door. Defaults: `64`, `6`, `300`. |
| `joint-chain-stress [frames]` | Run the joint and weld chains past the 4,096 joint cap. Default: `600`. |
| `mcp-capture-hook-soak [cycles]` | Soak the capture tool provider and report live-byte slope and ownership. Default: `128`. |

Use positional arguments for recipe parameters: `just heap-soak 300 8192 15
"StressPhysics"` and `just determinism 1024 400`.
