# Engine architecture

This page gives the programs, the module stack, the rules that hold it together, and where to start reading.

## Programs

| Program | Folder | What it is for |
|---|---|---|
| Client | [`mono.client`](../../mono.client/AGENTS.md) | Opens a window, runs or joins worlds, draws them and plays sound |
| Server | [`mono.server`](../../mono.server/AGENTS.md) | Hosts worlds with no renderer, sends them to clients, serves their content, answers MCP |
| Studio | [`mono.studio`](../../mono.studio/AGENTS.md) | The editor. It links the client code and can run a server for Play |
| Launcher | [`mono.launcher`](../../mono.launcher/AGENTS.md) | A window that picks a mode, builds a command line and starts that program |
| CDN | [`mono.cdn`](../../mono.cdn/AGENTS.md) | The content origin. It moves bytes that it does not interpret |
| Installer | [`mono.installer`](../../mono.installer/AGENTS.md) | Downloads release archives, verifies them and installs the programs |
| Browser client | [`mono.browserclient`](../../mono.browserclient/AGENTS.md) | The same client code compiled to WebAssembly, in a web page |

The launcher links none of the programs that it starts. For command lines, see [RUNNING.md](../../RUNNING.md).

## The layer stack

A module sees every layer below it and none above it. Engine libraries are in `mono.engine`.
The list of record is [`expected_graph.json`](../../mono.tools/architecture/expected_graph.json).

| Layer | Module | What it holds |
|---|---|---|
| 1 | [`core`](../../mono.engine/core/AGENTS.md) | Platform code and value types. Everything links it |
| 2 | [`graphcore`](../../mono.engine/graphcore/AGENTS.md) | Graph declarations and compilation: order, waves, cycles, limits |
| 2 | [`parallel`](../../mono.engine/parallel/AGENTS.md) | Jobs, tasks, processes and the channel between them |
| 2 | [`wormhole`](../../mono.engine/wormhole/AGENTS.md) | The reference math for wormhole light and riders |
| 3 | [`ang`](../../mono.engine/ang/AGENTS.md) | General node graphs: model, compiler and runner |
| 3 | [`computegraph`](../../mono.engine/computegraph/AGENTS.md) | Typed compute graphs |
| 3 | [`ecs`](../../mono.engine/ecs/AGENTS.md) | Entity storage and the Roblox object model on the same storage |
| 3 | [`procedural`](../../mono.engine/procedural/AGENTS.md) | Pure, bounded generation from recipe graphs |
| 3 | [`testing`](../../mono.engine/testing/AGENTS.md) | Scenario observations and checks for tests |
| 4 | [`angview`](../../mono.engine/angview/AGENTS.md) | Interaction state of a node graph editor, with no UI toolkit |
| 4 | [`world`](../../mono.engine/world/AGENTS.md) | Universe, worlds, the buses between them, hosts and streaming cells |
| 5 | [`collision`](../../mono.engine/collision/AGENTS.md) | Hulls, compounds, triangle meshes and narrow phase queries |
| 6 | [`spatial`](../../mono.engine/spatial/AGENTS.md) | Indexes over boxes and the queries that read them |
| 7 | [`gui`](../../mono.engine/gui/AGENTS.md) | The game's 2D interface tree, layout and input routing |
| 7 | [`scene`](../../mono.engine/scene/AGENTS.md) | What a thing in a world is: components and the class tree |
| 8 | [`assets`](../../mono.engine/assets/AGENTS.md) | Content addressing, chunks, the signed manifest, runtime asset formats |
| 8 | [`audiocodec`](../../mono.engine/audiocodec/AGENTS.md) | Sample buffers and bounded audio decoding |
| 8 | [`effects`](../../mono.engine/effects/AGENTS.md) | Particles, beams, trails and projected decals |
| 8 | `imagecodec` | PNG and JPEG images to owned pixels |
| 8 | [`inputactions`](../../mono.engine/inputactions/AGENTS.md) | Named game actions, contexts, rebinding, virtual controls |
| 8 | [`physics`](../../mono.engine/physics/AGENTS.md) | The engine's own solver, contacts, continuous collision, queries |
| 8 | [`vegetation`](../../mono.engine/vegetation/AGENTS.md) | Plant species, grown plants and where they stand |
| 8 | [`videocodec`](../../mono.engine/videocodec/AGENTS.md) | Checks and decodes video bytes |
| 8 | [`weather`](../../mono.engine/weather/AGENTS.md) | Weather definitions and deterministic evaluation |
| 9 | [`bake`](../../mono.engine/bake/AGENTS.md) | Turns foreign files into engine asset types |
| 9 | [`bakegraph`](../../mono.engine/bakegraph/AGENTS.md) | The description of a bake pipeline, with no decoders |
| 9 | [`deform`](../../mono.engine/deform/AGENTS.md) | Cloth, soft bodies and strands |
| 9 | [`graph`](../../mono.engine/graph/AGENTS.md) | Render graph data: what is drawn, in what order, through what passes |
| 9 | [`imagegraph`](../../mono.engine/imagegraph/AGENTS.md) | Authored image graphs and their CPU evaluator |
| 9 | [`script`](../../mono.engine/script/AGENTS.md) | What a script can name, with no VM in it |
| 9 | [`water`](../../mono.engine/water/AGENTS.md) | Waves, bodies of water, buoyancy, shallow water |
| 10 | [`scriptjs`](../../mono.engine/scriptjs/AGENTS.md) | The QuickJS (JavaScript) adapter |
| 10 | [`scriptluau`](../../mono.engine/scriptluau/AGENTS.md) | The Luau adapter |
| 11 | [`delivery`](../../mono.engine/delivery/AGENTS.md) | Source list, cache, fetch path, relay and upload of content |
| 11 | [`discord`](../../mono.discord/AGENTS.md) | Discord activity status (in `mono.discord`) |
| 11 | [`msl`](../../mono.engine/msl/AGENTS.md) | SPIR-V to Metal Shading Language |
| 11 | [`net`](../../mono.engine/net/AGENTS.md) | Connections, framing, encryption, congestion, HTTP, WebSocket, TLS |
| 11 | [`resources`](../../mono.engine/resources/AGENTS.md) | Built-in shaders and where the build stages them |
| 11 | [`scripthost`](../../mono.engine/scripthost/AGENTS.md) | Picks the VM for a script language |
| 12 | [`audio`](../../mono.engine/audio/AGENTS.md) | Mixer, spatial sound and the audio device |
| 12 | [`dashboard`](../../mono.engine/dashboard/AGENTS.md) | The profilers of a running program as a page in a browser |
| 12 | [`datastore`](../../mono.engine/datastore/AGENTS.md) | Persistence providers for data stores |
| 12 | `examples` | Loads demo and example scenes for all programs |
| 12 | [`game`](../../mono.engine/game/AGENTS.md) | The game file format and the play messages of client and server |
| 12 | [`input`](../../mono.engine/input/AGENTS.md) | Turns SDL events into input state |
| 12 | [`network`](../../mono.network/AGENTS.md) | Finds peers and makes a server findable (in `mono.network`) |
| 12 | [`orchestration`](../../mono.engine/orchestration/AGENTS.md) | Joins a server process on another machine to a driver |
| 12 | [`render`](../../mono.engine/render/AGENTS.md) | Owns the GPU device and draws what `graph` decides |
| 12 | [`replication`](../../mono.engine/replication/AGENTS.md) | What the server tells a client, and what the client does with it |
| 12 | [`ui`](../../mono.engine/ui/AGENTS.md) | Dear ImGui integration, the editor's toolkit |
| 13 | [`control`](../../mono.engine/control/AGENTS.md) | The MCP surface: ask a running program, and tell it what to do |

### Modules with no layer

Nothing that has a layer can link these.

| Module | What it is |
|---|---|
| `client`, `server`, `studio`, `launcher`, `installer`, `cdn` | The program libraries |
| `unified_tests` | Tests that run client and server together |
| `assetc` | Bakes and publishes asset files |
| `apidump` | Writes the script API dump |
| `scriptcheck` | Type checks Luau scripts |
| `shadercheck` | Checks compiled SPIR-V against the SDL GPU contract |
| `testrunner` | Runs the test suites that a change affects |
| `loadtest` | Many replication clients in one process |
| `sourcecheck` | Source text rules |
| `smellscan` | Finds string comparison chains and unnamed integer dispatch |
| `deadcode` | Finds unreachable code from ELF object files |
| [`docgen`](../../mono.tools/docgen/AGENTS.md) | Documentation generation |
| `linecount` | Counts source lines |
| `buildoverlap` | Lists sources that compile twice |
| `cachemiss` | Finds causes of compiler cache misses |

## Tiers

Each module has a tier. The tier says which programs can contain it. The layer says what it can see.

| Tier | Modules | Rule |
|---|---|---|
| client | `audio`, `input`, `msl`, `render`, `resources`, `ui`, the windowed programs | Needs a device or a window |
| server | `orchestration`, `server` | Only the server side |
| shared | all the others | Runs on a machine with no graphics stack |

The server build is headless. `just check-server-is-headless` checks it, and
`just check-cdn-is-bare` checks the CDN.

## The rules that hold it together

| Rule | What it means | Reason |
|---|---|---|
| Layers | An edge goes down. A same-layer edge is listed in `lateral` | A reviewer sees each exception, and modules stay testable alone |
| The ECS owns storage | No module keeps a private copy or dirty flag of shared data | Two copies drift apart on the first update inside a branch |
| Messages between worlds | What crosses a world boundary is a copy, never a pointer | A world can then run on a thread or in another process |
| Names across boundaries | Saves and wire formats use strings, not numeric ids | `Name::Id()` depends on the order in which a process saw names |
| Parallel inside a tick only | Parallel loops finish before they return | A recorded run replays. Late results make a desync |
| The build checks rules | `just test-architecture` compares targets with the graph file | A rule that nothing checks is only documentation |

More detail: [AGENTS.md](../../AGENTS.md) and [CODE_ARCH.md](../CODE_ARCH.md).

## Vendor libraries

All third-party code is in [`mono.vendor`](../../mono.vendor/AGENTS.md) as submodules, with patches.

| Library | Used for |
|---|---|
| `sdl` | Window, events, GPU API |
| `shaderc`, `spirv-cross` | Shader compile and translation |
| `moltenvk` | Vulkan on Apple platforms |
| `luau`, `luau-lsp` | Luau VM, type analysis, language server |
| `quickjs` | JavaScript VM |
| `imgui` | Editor and tool interface |
| `freetype`, `harfbuzz`, `sheenbidi`, `libunibreak`, `utf8proc` | Text and fonts |
| `asio`, `mbedtls`, `ngtcp2` | Sockets, TLS, QUIC |
| `cryptopp`, `blake3` | Keys, signatures, content hashes |
| `zstd`, `miniz` | Compression |
| `json`, `tomlplusplus` | JSON and TOML |
| `roblox-files` | Reads Roblox files for import |
| `minimp3`, `pl_mpeg` | MP3 and MPEG video decoding |
| `glm` | Vector and matrix math |
| `accesskit-c` | Accessibility |
| `spdlog`, `tracy`, `catch2` | Logs, profiling, tests |

The engine has its own physics and uses no physics library.
Licences are in [THIRD_PARTY_NOTICES.md](../THIRD_PARTY_NOTICES.md).

## Where to start reading

| Job | Start here |
|---|---|
| Make a game | [The skill map](../../skills/atomic-engine/SKILL.md), then [data-model.md](data-model.md) |
| Write scripts | [atomic-scripting](../../skills/atomic-scripting/SKILL.md) |
| Add a class or property | [`ecs/AGENTS.md`](../../mono.engine/ecs/AGENTS.md), [`scene/AGENTS.md`](../../mono.engine/scene/AGENTS.md) |
| Change the tick or worlds | [frame-and-tick.md](frame-and-tick.md), [`world/AGENTS.md`](../../mono.engine/world/AGENTS.md) |
| Change drawing | [rendering.md](rendering.md), [`render/AGENTS.md`](../../mono.engine/render/AGENTS.md) |
| Change networking | [`replication/AGENTS.md`](../../mono.engine/replication/AGENTS.md), [atomic-multiplayer](../../skills/atomic-multiplayer/SKILL.md) |
| Write C++ against the engine | [atomic-cpp-engine](../../skills/atomic-cpp-engine/SKILL.md) |
| Build, test, profile | [atomic-build-test-profile](../../skills/atomic-build-test-profile/SKILL.md) |
