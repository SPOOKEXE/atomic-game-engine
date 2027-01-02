# Build and run

This is the command index for this checkout: use `just` from the repository root, and use each program's `--help` for its runtime options.

`just` defaults to `preset=dev`. Override it before the recipe, for example
`just preset=release build` or `just preset=server test`. Build products live in
`.cache/build/<preset>/`. Build and test outputs live under `.cache/`;
documentation generators can update checked-in reference files.

`dev` builds first-party code at `-O0`, so Studio from it is several times slower than
from an optimised build. Judge speed in `just preset=release edit`, or in the client
and server of the same preset.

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

The programs do not read that cache. They carry the GLSL, compile a shader when it is
first needed and keep the result in `~/Documents/atomic-game-engine/shaders-compiled/`.
A program that ships as one file (`MONO_SINGLE_FILE`) also unpacks its small files into
`~/Documents/atomic-game-engine/program-files/`. Both folders are safe to delete.

What the NVIDIA driver makes of those shaders on Linux is kept in
`~/.cache/atomic-game-engine/driver-shaders`, up to 4 GiB. The first start of a
world after it is deleted, or after a driver update, compiles every pipeline again.
Set `__GL_SHADER_DISK_CACHE_PATH` to keep it elsewhere.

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
`test`, `check`, `run`, `integration`, `stress`, `fuzz`, `docs` and `bench`.
`just --groups` prints the group names.

For a specific product, use `just client`, `just server`, `just cdn`,
`just studio`, or `just launcher`. The executables are staged at:

| Program | Path |
|---|---|
| Client | `.cache/build/<preset>/client/client` |
| Server | `.cache/build/<preset>/server/server` |
| CDN | `.cache/build/<preset>/cdn/cdn` |
| Studio | `.cache/build/<preset>/studio/studio` |
| Launcher | `.cache/build/<preset>/launcher/launcher` |
| Browser client | `.cache/build/browser/page/`, built by `just browser-page` |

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
| `bench-o0`, `bench-o1`, `bench-o2`, `bench-o3` | Benchmark compiler-optimization comparisons. |
| `dist-dev` | Development distribution build. |
| `windows-cross` | Windows cross-build with MinGW. |
| `windows-msvc` | Windows build with Microsoft's compiler under Wine. Build it through `scripts/toolchain/msvc-wine.sh`. |
| `browser` | The client as WebAssembly. Use `just browser-page`, which builds what it needs first. |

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

MinGW takes code that MSVC, the supported Windows compiler, refuses. To ask MSVC
itself on Linux, unpack it as `mono.build/Toolchain-msvc-wine.cmake` says, then:

```sh
scripts/toolchain/msvc-wine.sh configure
scripts/toolchain/msvc-wine.sh --target client studio server cdn launcher installer -- -k 0
```

On Windows, build on a Dev Drive, or exclude the checkout and the compiler cache from
Defender's real-time scan: it reads every object and header a build touches.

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
| `demo-assets-check` | Check that the bake of the demos' assets bakes only what changed and removes only its own files. |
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
| `skills-check [args...]` | Check the agent skills against the engine they describe. Names check those alone, `--run` plays their examples. |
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

### A player's own settings

The client keeps what a person chose in `settings.json` beside the content store. Who wins: the command
line, then the person, then the game. What is given for a run is grey in the menu and is not saved.

| Option | Setting | Row in the file |
|---|---|---|
| `--settings FILE` | | Another file, or `none`. With `--headless`, `--frames` or `--profile-seconds` there is none without it |
| `--ray-tracing NAME` | `client.ray-tracing` | `ray-tracing`: `Game`, `Off`, `Performance`, `Quality` or `PathTraced`. Also fixed by `--rendering-profile` and `--render-pipeline` |
| `--upscaler`, `--render-scale`, `--upscale-target` | [Upscaling](mono.client/docs/Upscaling.md) | `upscaler`, `drawn-size`, `shown-size` |
| `--quality NAME` | `client.quality` | `quality`: `Game`, `Low`, `Medium` or `High` |
| `--disable-particles` | `client.particles` | `particles`: `true` or `false` |
| `--disable-post-processing` | `client.post-processing` | `post-processing`: `true` or `false` |
| `--texture-streaming-mib N` | | `texture-memory`: 128 to 4096 in steps of 128, seen at the next start |
| `--texture-anisotropy N` | | `texture-sharpness`: 1 to 16, seen at the next start |
| `--vsync`, `--uncapped` | `client.uncapped` | `vertical-sync`: `true` or `false` |
| `--max-fps N` | `client.max-fps` | `frame-limit`: 30 to 1000, or `no-limit` |
| `--interface-scale FACTOR` | `client.interface-scale` | `interface-size`: 50 to 200 percent |
| `--text-scale FACTOR` | `client.text-scale` | `text-size`: 50 to 200 percent |
| `--fullscreen` | `client.fullscreen` | `fullscreen`: `true` or `false` |
| `--locale TAG` | `client.locale` | `language`: a locale tag, or `system` |
| `--master-volume PERCENT` | `client.master-volume` | `master-volume`: 0 to 100 percent, on top of the game's own |

- The `client.*` settings of a config file are where a person starts. `--flag` and the environment fix them for
  the run.
- A graphics change is on trial until its picture was shown for 10 seconds, or the person left the client after
  seeing it. A client that hangs or ends before that starts with the value from before, and says so in the log.
- A value that is not one gives the start value. Names this version does not know stay in the file.
- A damaged file gives start values. The next change moves it to `settings.json.damaged` and writes a new one.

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

### The browser client

The client as a web page, in desktop Chrome or Edge 137 and later. It is early: demos play and servers can be joined.
Each release has it ready to serve, as `atomic-browser-<version>.zip` with a README inside.

```sh
just browser-setup          # once: Emscripten and the rest, 1.8 GB in .cache/vendor
just browser                # builds, then serves http://localhost:8080
just browser-check          # plays demos in a headless Chrome (browser-setup --chrome fetches it)
just browser-check "Lighting" 8126 --card   # the same on the graphics card, on Linux
```

| Address | What it does |
|---|---|
| `/` | Asks for a server or a demo |
| `/?demo=Playground` | A built-in demo. `MONO_BROWSER_DEMOS` packs only some |
| `/?server=127.0.0.1:27015` | Joins that server. `&key=HEX` pins its identity |
| `&cert=HEX` | Joins over WebTransport. Repeat it for the certificate that follows |
| `/?server=wss://play.example.com/` | Joins through a proxy that has TLS |
| `&arg=--stats` | One more option of the client. Repeat it for more |

A server takes pages only when it is told whose, and then also listens on TCP at its game port:

```sh
just host --listen 27015 --page-origin http://localhost:8080 --page-webtransport
```

`--page-webtransport` lets them use WebTransport on the UDP port too, where a lost packet holds up nothing. It is off by
default. The server logs the rest of the page's address, `?server=ADDRESS:PORT&key=HEX&cert=HEX&cert=HEX`. The two
certificates last for at least a week, and a server with an `--identity-key` shows the same ones after a restart. A page
that cannot use WebTransport takes the WebSocket.

A page on another machine needs HTTPS and the two headers in `mono.browserclient/serve.py`. With `&cert=` it then joins any
server directly. Without, the server's TCP port needs a proxy with TLS in front of it: a browser refuses `ws://` from an
`https://` page.

## Documentation and schemas

| Recipe | Purpose |
|---|---|
| `docs` | Generate the documentation site with the C++ API. Needs `uv` and Doxygen. |
| `docs-site` | Generate the site without the C++ API. Needs only `uv` and takes seconds. |
| `docs-serve [port]` | Run `docs-site` and serve the result. Default port: `8000`. |
| `docs-pages-check` | Fail on a name with no text, a dead link, a page with no place in the sidebar, or an example with a type error. |
| `docs-check` | `docs-pages-check`, then the C++ comments and public API coverage. |
| `schema-dump` | Write `docs/schema.toml` and `docs/schema-data.toml`. |
| `hooks` | Write `docs/engine/HOOKS.md` from `docs/hooks.toml`. |
| `hooks-check` | Check the hook registry, its page and the presets that ship without test hooks. |
| `hooks-release-check [preset]` | Fail when a built `release` program contains a test hook name. |
| `smellscan [args...]` | Scan C++ for string-comparison chains and unnamed integer dispatch. |
| `linecount [args...]` | Run the source line-count tool. |
| `dead-code [args...]` | Report functions no program can reach (`--list`, `--tests`, `--filter TEXT`, `--skip-destructors`). |

The site is in `.cache/build/<preset>/docs/site/`. It also works from the folder, with no server:
open `index.html`. `/` or Ctrl+K goes to the search, and `index.html?q=Humanoid:Move` opens with
one done.

## Benchmarks and profiling

One command measures everything, by id:

```sh
just bench                               # the ids, the tags and the last result of each
just bench demo.terrain                  # a measured minute of a demo, and all it cost
just bench 'suite.engine.physics.*'      # the function benchmarks of a module
just bench @affected                     # the function benchmarks that a change reaches
just bench @core --against v0.29.0       # in turns with a build kept by --keep v0.29.0
just bench ID --env NAME=VALUE           # with a variable that its source reads
just bench ID --preset bench-o0          # with another CMake preset
just bench --page                        # the whole history as one HTML file
```

Results are kept under `.cache/bench/`: `history.jsonl` has every run and
`last/<id>/` the files of the last one. `just bench --help` has the options and
[PROFILING.md](docs/PROFILING.md) says how to read a result.

`just updates ID [seconds]` finds what a program does again and again although nothing changed.
It runs the entry without a window and prints, as Markdown, each place that updated something: how
often, over how many rows, how many of them were new, and which are suspect.

```sh
just updates demo.terrain                # ten seconds, after ten that are left out for loading
just updates link.rings 30               # thirty seconds of a server and a client
just updates demo.oasis --preset dev --no-build --flag demo.attributes=View=NAME
```

The client and the server do the same by themselves. `--updates-report PATH` writes the report as
the program ends, as JSON when the path ends in `.json`, and `--updates-after SECONDS` leaves the
start out of it (default 5). The client's `--profile-seconds` count from there:

```sh
.cache/build/dev/client/client --headless --frames 1000000 --script SCENE.luau --profile-seconds 20 --updates-report updates.md
.cache/build/dev/server/server --game SCENE.luau --seconds 20 --updates-report updates.json
```

In a running client they are in the `Updates` tab of F9 and in the report that F1 writes, and a
running client or server answers them to the control tool `update_counts`.

`--dashboard` shows the frame graphs, the memory, the worlds and the counters of a running client,
server or Studio in a browser. In a running Studio, Windows > Engine > Web Dashboard starts and
stops it. [PROFILING.md](docs/PROFILING.md#the-dashboard-in-a-browser) has the
addresses.

```sh
.cache/build/dev/server/server --game SCENE.luau --dashboard          # http://127.0.0.1:8735
.cache/build/dev/client/client --script SCENE.luau --dashboard        # http://127.0.0.1:8737
.cache/build/dev/studio/studio --dashboard-port 9000                  # another port
```

A benchmark binary also runs by itself. Select one benchmark by its exact
original name with `--benchmark`; it combines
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
| `bench [ids, 'patterns' or @tags] [options]` | Measure demos, servers, links and functions, keep every result and compare builds. Without words it lists the ids. See below. |
| `updates ID [seconds] [options]` | Run a demo, a server or a link without a window and list what it updated for nothing. |
| `bottlenecks [ids or @tags] [options]` | Dump the CPU and the GPU frame graph of demos for five seconds and list the bars with the longest reading in each second. `--parse` reads the dumps again. |
| `bench-check` | Check the benchmark tool and its entries. Needs no GPU. |
| `domain-runtime-verify [build_preset]` | Build and verify image/audio heap probes and cold/warm procedural delivery against their full output checks. Default: `bench`. The manual build workflow runs the same checks on Linux, Windows and macOS when `domain_benchmarks=true`; output stays on stdout and timings remain invalid. |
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
| `volume-light-stress [frames]` | Check lighting stress scene, selection costs, and Vulkan fog stress. Default: `120`. |
| `lighting-stress-scene [frames]` | Run the 256 point, 256 spot, 256 fog volume scene. Default: `720`. |
| `check-bench-render-shaders` | Confirm benchmark shader staging. |
| `scene-fuzz [runs] [compiler]` | Fuzz the readers of component rows, pipeline and material graphs, and baked shader programs. Defaults: `20000`, `clang++-21`. |
| `shader-fuzz [runs] [compiler]` | Fuzz cooked shader parsing. Defaults: `10000`, `clang++-21`. |
| `presentation-fuzz [runs] [compiler]` | Fuzz presentation-message parsing. Defaults: `10000`, `clang++-21`. |
| `fuzz-ui [runs] [compiler]` | Fuzz GUI documents, text, bindings, and bake SVGs. Defaults: `1000`, `clang++-21`. |
| `cloth-capture [directory] [ticks] [every]` | Play ClothBench and Cloth on a headless server and write what each solver step was given. Compare two captures with `diff -r` to check two builds simulate both demos to the bit. Defaults: `.cache/cloth-steps`, `600`, `100`. |
| `physics-destruction-soak` | Shoot down twelve rounds of walls with refused groups, limits that are not numbers and welds to removed parts, and check each destruction limit holds and memory comes back. |

Set `MONO_GPU_BUDGET_PERCENT` to an integer from `1` through `100` to pace a
supported GPU benchmark; unset keeps the legacy unpaced behavior. Seven exact
suites currently support it: `engine.render.bench.ray-consumers`,
`engine.render.bench.recording-batch`, `engine.render.bench.weather-gpu`,
`engine.render.bench.imagegraph_gpu`, `engine.render.bench.grid-composite`,
`engine.render.bench.computegraph`, and
`engine.render.bench.scriptcomputebridge`. Unsupported quota settings,
unsupported suites, missing suite selection, and malformed requests are
refused before device initialization. For example,
`just bench suite.engine.render.bench.ray-consumers.volume-noise --env MONO_GPU_BUDGET_PERCENT=25`.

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
`just bench suite.engine.render.bench.weather-gpu.device --env MONO_WEATHER_GPU_BENCH_SHADOW_RESOLUTION=64`
and `128`; invalid values are refused before SDL initialization. Set `MONO_WEATHER_GPU_BENCH_VIEWS=2` to draw a second view whose
cloud shadows are half as strong, so that it needs its own map. Set
`MONO_WEATHER_GPU_BENCH_TICK` to choose its initial
canonical tick, for example `MONO_WEATHER_GPU_BENCH_TICK=128`; the benchmark
prints `initial_tick` and refuses values that leave its eight-tick phase open to
overflow. Its default is `0`. Set `MONO_WEATHER_GPU_BENCH_THICKNESS` to the
height of the cloud layer in metres (default 1600), and
`MONO_WEATHER_GPU_BENCH_CAMERA=sky` to fill the view with cloud.

Profile and soak outputs are retained under `.cache/`, including
`.cache/bench/`, `.cache/heap-*.txt`, and
`.cache/build/<preset>/`.

## Runtime and integration checks

| Recipe | Purpose |
|---|---|
| `studio-smoke [game] [out] [meshes]` | Headlessly run Studio and capture images. Defaults: empty game, `.cache/studio-smoke.bmp`, `.cache/studio-meshes.bmp`. |
| `client-smoke` | Headlessly exercise a client UI interaction. |
| `packaged-demo-audio` | Check that the Tornado demo finds its shipped sounds without a content store. |
| `ui-check` | Capture and compare client UI output. |
| `studio-virtual-camera-capture` | Capture the View-menu virtual-camera lock, inspection view and unlock. |
| `ui-live-check [args...]` | Exercise the UI lab through the native desktop input path. |
| `ui-test` | Rerun the UI lab contract suite, including after script-only edits. |
| `client-exit` | Check headless and windowed client shutdown. |
| `heap-soak [seconds] [limit] [warmup] [scenes]` | Detect client heap growth. Defaults: `60`, `8192`, `15`, `Rings Particles MeshGrid Interface StressPhysics`. |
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
