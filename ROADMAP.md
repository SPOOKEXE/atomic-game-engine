
# ROADMAP

## Editing

Deferred items are for items that need significant systems we cannot do now.
If you can do the item now, do NOT add to the deferred list.

Do NOT add new deferred work as a roadmap item. Place it in
`docs/DEFERRED.md`. If a TODO item is not FULLY completed, split the
TODO item, keeping the concise short dash point list with block infront and
split it as another item under the same version.

For example, if we complete A and B but not C and D:
```
### v0.5
- [x] do: A1, A3, A5
- [_] do: A, B, C, D
- [x] do: G, H, I
- [x] do: K, K2, K3
```

becomes:
```
### v0.5
- [x] do: A1, A3, A5
- [x] do: A, B
- [x] do: G, H, I
- [x] do: K, K2, K3
- [_] do: C, D
- [_] deferred `D0001` for later.
```

or defer to another version.

## Rules

Each version remains active until its outstanding validation and optimization gates are (fully) complete or with user's permission to defer only when it cannot be completed by means.
1. Must plan the generalisation of these systems so they're adaptable for any purpose (i.e. why we're making a lot of things graphs and have luau APIs, so they're accessible).
2. Prune (document) upon completion.
3. Three rounds of optimisations to improve clock time, latency, memory, compute, etc.
4. Plan first, present to user, user says any changes, tweak, repeat until user happy, then implement once told (usually a goal will be set). Include key factors in your documents and whatnot so we know what we're doing.

## VERSIONS

### v0.27

PHYSICS:
- [x] P02 contact policies and physical events: collision groups, surfaces and contact rules from scripts, the world document or Studio Physics Settings, with bounded contact reports. See `ContactRules` and [the physics plan](docs/system-plans/physics-expansion.md).
- [x] P03 fast bodies and batched world queries: parts choose `Discrete`, `Swept` or `Continuous` collision, continuous hits are solved inside the step in time order, and batches of rays, casts and overlaps answer what single calls answer. See `CollisionModes` and [the physics plan](docs/system-plans/physics-expansion.md).
- [x] R08 (real geometry ray queries and reference path tracing), in compute shaders: SDL_GPU has no hardware ray tracing. [What it does, costs and leaves out](docs/future-work/MISSING_ENGINE_FTRES.md#r08-real-geometry-ray-queries-and-reference-path-tracing)
- [x] Physics expansion: joints, motors, breaks, islands, contact rules, continuous collision, vehicles, ragdolls, destruction and the Studio physics tools. [What it does, costs and leaves out](docs/system-plans/physics-expansion.md).
- [x] Physics, spatial casts and raycasts to extreme: 100,000 to a million device bodies that rest on the world, batched GPU casts, a world of a million parts with 10,000 awake, convex pieces, simulation rings and a world origin that follows its players. [What each costs and its limits](docs/system-plans/extreme-physics-streaming-spatial.md).
- [x] World and scene management: worlds cut into cells that load, rest and leave near their players, regions that stay loaded, boxes such as dungeons that load for who goes in, travel between worlds, and the World Streaming panel. A world starts afresh; games keep what must last in a DataStore. [How it works, costs and limits](docs/system-plans/world-streaming.md).
- [x] Distributed world, first slice: one world runs as two halves on two threads or two hosts, with closed borders and no players, when the operator passes `--split-world`. [What it costs and what comes next](docs/system-plans/distributed-world-sim.md).
- [x] [Augmented Vertex Block Descent](https://graphics.cs.utah.edu/research/projects/avbd/) is the physics solver: contacts, joints, motors, breaks and welded assemblies are solved together, and islands sleep whole. Measurements against the old solver are in the [physics plan](docs/system-plans/physics-expansion.md#solver-decision).
- [x] Cloth trampoline: no brick fired at a sheet held on all four sides passes through it, the largest link stretch stays under 5% and a heap comes to rest on it, under XPBD and VBD (`bricks fired at a trampoline from all sides never pass through it` in `mono.complexsims/suites/deform/tests/ClothSystem.cpp`, in the `[slow]` tier).
- [x] Torn cloth faces are holes and no longer throw particles: a contact on a nearly pinned edge could push a corner about 419k studs, and fast anchored parts are now swept against the sheet.
- [x] Joint scene replay: a recording is taken before the scene's scripts run, so JointChainStress replays byte-identical. `just replay-check` covers it.
- [x] ClothBench table edge pass: links are searched several at once and far or level ones are skipped, from about 4 ms to 1.5 ms a tick, bit-identical (`links searched together against a box answer as each does alone, to the bit`).
- [x] Cloth on the GPU: a client solves cloth only the picture depends on there by itself, from 1,024 particles in a world, and on the CPU otherwise (`just bench suite.engine.render.bench.device-cloth`).
- [x] StressPhysics speed: the server tick fell from 105.5 to 41.6 ms, and bodies the work budget parks no longer blow a heap apart. `Cube.luau` now falls into a real heap and costs about 18 ms a tick, up from 1 to 3 ms. [What was kept, rejected and what limits it](docs/system-plans/physics-performance.md).
- [x] Cloth speed: the server tick fell from 98.9 to 32.3 ms in ClothBench and from 30.9 to 9.6 ms in Cloth, with the same substeps and iterations. [What was kept, rejected and what limits it](docs/system-plans/cloth-performance.md).

WEATHER (docs/system-plans/weather-system.md):
- [x] Native tornado field source (analytical vortex publishing wind, pressure and condensation) so the Tornado demo combines `CloudCompute`, `Volume`, `GpuParticleField` and `PhysicalParticleField` instead of its scripted `StormField`.
- [x] Size-aware hail melt in `mono.engine/weather/src/Consumers.cpp`; hail now melts out over warm columns.
- [x] Precipitation channel in the GPU field (`weather-field.glsl`) so particle consumers stop depending on the CPU sampler.
- [x] Storm dynamics: sounding, multi-layer wind profile, cloud deformation by shear and updrafts, storm cells, cold pools, fronts, rain evaporative cooling, hail growth and transport, water and energy accounting.
- [x] Engine dims ambient light from cloud cover automatically (today only scripts do it).
- [x] Run the NEON evaluation branch.
- [x] Run weather on Metal.

RENDER (docs/hooks.toml, planned cleanup):
- [x] Split `ViewRecording` into `ViewInput`, `PreparedView` and `RecordingState`.
- [x] One bounded surface frontier for mirrors and portals, then delete the recursive recorders.
- [x] Separate each main rendering system into subgraphs, then hook those subgraphs as a `composite` node then connect them together in the main rendering graph. This way users can modify each subsystem.
- [x] Review and polish the render graph. Should be super easy to edit and setup. I want far more configuration like changing the precision of each node (int8, int16, float8, float16, etc), further granularity of nodes that can share with each other, etc.
- [x] Check lights emit onto clouds and cast shadows or brighten.
- [x] Check clouds emit sunlight shadows to the ground when sunlight.
- [x] Doorways between worlds show the world beyond: a flat `Wormhole` to another world or server draws the 128 studs round its far side with fog past that, doorways inside that picture show their last picture, and the camera goes through on its own, before or after its player ([plan and limits](docs/system-plans/wormhole-far-view.md)). `just portal-crowd` walks 64 clients through four worlds and 16 round a loop of two.
- [x] Cameras a script makes and draws: `RenderCamera` renders the world into a texture at a set FPS or on `Render()`, with its own shader passes over the picture ([guide](docs/engine/RENDER_CAMERAS.md)).

ENGINE:
- [x] `just luau-bump` moves Luau and luau-lsp to one revision and runs `check-pr`; `just luau-bump-status` says when upstream has moved. Pins are at Luau 0.740 and luau-lsp 1.70.1, which closes D00019.
- [x] Engine hooks: one registry that `just hooks-check` compares with the code, a switch per family, test hooks compiled out of `release`, and records for every render and physics stage, which the benchmarks and tests now read ([plan and measurements](docs/system-plans/engine-hooks.md)).
- [x] Localization: labels translate by key or by what they say, with locale number, date and plural formats, a live language switch, `LocalizationService` and `Translator` in both script languages, and a table grid in Studio ([guide](docs/engine/LOCALIZATION.md)). The shipped fonts have no Arabic or Chinese glyphs.
- [x] Client-requested teleports with a policy the game writes, for one player and for a party, with Roblox's `TeleportService` members and the server telling each client its destination ([session-and-social](docs/system-plans/session-and-social.md)), which closes D00116.
- [x] Worlds placed on hosts across machines: hosts join a driver with a shared key (`--accept-hosts`, `--join`), and a world whose host dies comes back on another one from its last checkpoint, which closes D00017. The [running guide](RUNNING.md#run-one-game-on-several-machines) has the setup.
- [x] Plan a consolidation of services and functions to better-named locations: one home per mesh, math and material function, with ordered steps ([plan](docs/system-plans/api-consolidation.md))
- [x] Consolidation step 6: move the level of detail, skinning and material headers into `scene/lod/`, `scene/meshes/Skinning.hpp` and `scene/materials/`. Header moves only ([steps](docs/system-plans/api-consolidation.md#5-steps)).
- [x] Consolidation step 8: move PBR maps and factors from `MeshPart` to `Material`. Changes the world format, the properties panel, the importers and every demo that sets a map ([steps](docs/system-plans/api-consolidation.md#5-steps)).
- [x] One math library: `math.raycast`, `math.triangles`, `math.mesh` and the rest in C++ and both script languages, with triangle, quad and mesh types, documented buffer layouts and `isBufferCompatible` ([reference](docs/engine/MATH.md)).
- [x] Resumable tasks: work waiting for data is put aside and its worker takes other work, and idle workers help a nested `Jobs::For` ([design](docs/system-plans/resumable-tasks.md)).
- [x] Replication send ordering scales with changed rows: `Authority::Steady` on StressScripts with 3 clients went from 6.4 ms to 3.5-3.9 ms, and 10 changed rows of 10,000 from 391 us to 37 us (`just bench suite.engine.replication.bench.changed-rows`). Open measurements are in [replication](docs/system-plans/replication.md).

DATA-GEN (atomic-data-generation repository):
- [x] [data-gen](docs/system-plans/data-gen.md)

### v0.28

ENGINE:
- [x] Input actions, normalized devices, and a bounded `VirtualDeviceService`
  for custom controllers and external ingress: maps, contexts, rebinding, player
  profiles, accessibility, a controls page, rumble, settings for each model of
  pad, pens, touch layouts with a Studio editor, and input traces that play again
  ([input actions](docs/engine/INPUT_ACTIONS.md), [virtual
  devices](docs/engine/VIRTUAL_DEVICES.md)). The [input system
  plan](docs/system-plans/input-system.md) lists what is not built.
- [x] AutomationService lets a client script play the game with mouse, keyboard, gamepad and touch, with an on-screen notice and F11 to stop it ([guide](docs/engine/AUTOMATION.md))
- [x] breakpoint history list per-script: every breakpoint keeps its iterations, with changed values marked, number plots, a two-iteration diff and text or CSV export ([guide](docs/engine/BREAKPOINTS.md))
- [x] breakpoints and line spans profile each iteration: total compute, memory allocated and memory released, with time and allocation flame graphs ([guide](docs/engine/BREAKPOINTS.md))
- [x] surface masks: paint named areas such as "Vegetation" on parts and terrain, from Studio or a script, and grow from the paint, with noise maps for temperature choosing the plants and blending grass into moss ([guide](docs/engine/SURFACE_MASKS.md))
- [x] procedural vegetation: trees, shrubs, ferns, grass, flowers, moss, cacti and mushrooms from recipes, chosen by temperature, moisture and fertility, on painted masks or generated terrain ([guide](docs/engine/VEGETATION.md))
- [x] Security audit of what scripts reach outside: the parsers that untrusted peers reach (RFC 6455 in `mono.engine/net/src/websocket`, HTTP answers in `net/src/fetch`), the TLS and certificate checks on Mbed TLS (`net/src/tls`, `net/src/Stream.cpp`), the check on resolved addresses (`net/src/Dial.cpp`), and the allow lists and limits that hold scripts to what the host named (`game/ScriptNetwork.hpp`). See the guides for [WebSockets](docs/engine/SCRIPT_WEBSOCKETS.md) and [requests](docs/engine/SCRIPT_HTTP.md).
- [x] One benchmark tool behind `just bench`, in place of `version-impact`, `demo-bench`, `demo-profile`, `demo-frame-rates` and the separate bench recipes: runs of a minute, or 30 seconds for the big worlds, over demos, servers, links and functions, an id for each entry (a new demo has one by itself, a second implementation is one entry), and frame time, heap, GPU memory and CPU to GPU traffic read from the existing profilers into a kept history ([plan](docs/system-plans/benchmark-tooling.md)).

RENDERING:
- [x] 2D Particle Emitters (no physics ones)
- [x] R3 (material graphs, instances and permutation control)
- [x] R4 (projected decals and mesh-particle effect authoring)
- [x] C03 (Reusable graph assets, versioning, and live replacement)
- [x] more imagegraph implementation work (2D images, 3D mesh projection - textures/editable-image)
- [x] idea: for the LOD system, could we make support for the imagegraph with rescaled and resampled images (like normal, roughness, color, etc) maps as part of the LOD? this way far away we simplify textures used and reduce memory pressure (stream lower quality from cpu to gpu in update polls with prediction).
- [x] `New Terrain improvements are now in Early Access. Signed Distance Fields for smoother terrain, Virtual Texturing for sharper materials at far distances, and Projected Decals that follow terrain's every curve.` This Roblox update could be a really nice feature which can be used in more complex demos.
- [x] Build towards real-time raytracing features. Reduce precision on further objects or simplify their renderer down so it at least looks good. Look at farcry island? forgot what demo it was but a very luscious green island with render distance in hundreds of kilometers and you can see all the trees and all on the island.
- [x] Was thinking how we can make the render graph more convenient and conventional. Need ways to mark recursivity in renders (e.g. portals, mirrors, etc), and showing them in graph and making them editable - i.e. modular.
- [x] R5 (HLOD, imposters & foliage authoring)
- [x] Octahedral impostors for any mesh, with lighting, shadows, depth and a shared atlas ([plan](docs/system-plans/impostors.md)).
- [x] add two render graph nodes for: `path tracing` and `ray tracing` as built-in extras with mixed scales (upsampling? dlss support? amd one? etc.) and add presets to use them.
- [x] godot's render graphs (design-wise, separate into layers)
- [x] 2D & PSEUDO & ORTHOG & 3D view graph modes (also allow for orthogonal views/projections)
- [x] water ripples from wind along water (native water sim dependency)
- [x] merge the cloud effects into the cloud compute entity as new components. this way we don't waste a new 'class instance' just for these effect when they should all be under a component that render the effects from a cloud 'class' parented under lighting.
- [x] reversed depth for the scene, so far worlds sort right and keep their horizon with a near plane of 0.1 m ([plan](docs/system-plans/reversed-depth.md)).
- [x] could we try some minecraft shaders / pbr texture packs as test items? maybe upload to my cdn and then load it and ill check if it works
- [_] mesh-and-shin fur rendering (volume -> slices -> varying sized slice volumes -> hair strands, cheap shader to run)
- [_] screenspace scattering and baking static scenes
- [x] water wave refractions and lighting underwater: waves throw a net of sunlight on the bed, seen from above and from under water, and `WaterBody.Caustics` sets how strong or turns it off. A picture of your own or lines under the crests of the real waves can take its place ([guide](docs/engine/WATER.md))
- [_] WaterVolume which is a cube of water, also terrain can paint same water
- [x] TornadoSim upgrade with native C++ one from other repository: the `Tornado` demo
- [x] upgraded weather demo
- [_] imagecomposer improvements
- [_] luau global libraries caller improvements
- [_] shader compilation improvements
- [x] cloud and light diffusion, cloud edge diffusion from sunlight, and lamps that light a `Volume` from inside ([guide](docs/engine/LIGHT_SCATTERING.md))
- [x] light scattering in materials: `Sparkle` and `Scattering` for sand, snow, wax, leaves and glitter, with a map of them from a picture or an Image Composer graph that works with the other maps of a PBR material, on terrain and imported models too, and an `AuroraEffect` ([guide](docs/engine/LIGHT_SCATTERING.md))
- [x] wet surfaces: sand that waves leave shines until it is dry, and `SurfaceWetness` splashes, wipes and dries water or oil that ages on parts ([guide](docs/engine/LIGHT_SCATTERING.md))
- [_] optimise and improve new and old implementations

PIPELINES:
- [x] [asset-pipelines](docs/system-plans/asset-pipelines.md)
- [x] [network-sim-and-multiplayer](docs/system-plans/network-sim-and-multiplayer.md)
- [x] [native-water-and-fluid-sim](docs/system-plans/native-water-and-fluid-sim.md)
- [x] [distributed-world-sim](docs/system-plans/distributed-world-sim.md), every slice after 1a.
- [x] [character-addons](docs/system-plans/characters/new-addons.md)

STUDIO:
- [x] Play draws what changed: a client makes again only the draw rows that were written or move, far trees and ground are shared between the worlds of one process, and foliage tables stay on the GPU until what is in them changes
- [x] every built-in demo is one folder with its world, its player's half and its assets ([demo assets](docs/engine/DEMO_ASSETS.md))

EXPORT-GAME:
- [x] make a installer app (mono.installer) that lets you select / change what is installed whenever you want (checkbox options). one-stop shop to install all of these from the github releases. (fetch, release parsing and version list verified against the real GitHub API with ATOMIC_LIVE_GITHUB=1)
- [_] prove one full installer download, once a published release carries the per-component archives (v0.27.0 has none)
- [x] build engine runtime (RPGMV maker-style, install once run any games) (the `runtime` archive of client + launcher ships from package-components.sh and is offered by the installer; publishes with the next tag)
- [x] game world file + assets in a folder, runtime loads it on demand (i.e. we can just have a launcher in the game folder to open atomic with it)
- [x] runtime can have both server and client installed so any LAN/online games can be setup instantly without cdn (it'll load game files in folder and engine files available) (demonstrated live: a server on 127.0.0.1:51999 admitted a headless client over QUIC and replicated 2 entities, 0 ticks behind)
- [x] cdn can be installed separately so cdn servers have minimal install size
- [x] I can then publish on github server/client/cdn executables and packages separately, so only what you need can be installed (client -> connect to games, server -> host games, cdn -> remote assets if not game folder) (per-component archives and manifest)
- [x] when client is run, lets have it auto check localhost + LAN for active servers (with a refresh button), or put in own ip for remote. maybe a 'address book' where you can put your own in?
- [x] when server starts, list info in a terminal like IP, port, etc.
- [x] when cdn starts, list info in a terminal like IP, port, key, etc.

### v0.29

\[POLISH / REVISIT / PLAN\] THEN IMPLEMENT:
- [_] docs/system-plans/fireworks-particle-upgrade.md
- [_] docs/system-plans/terrain-system.md
- [_] terrain diffusion as a noise generation option
- [_] U02 (Audio effects, spatial filtering, and acoustic zones, roll-off, echoing, raytraced-audio (ask user for references)).
- [_] U03 (Streaming media, adaptive music, and voice transport)
- [_] Renderer residency program: virtual geometry, virtual texturing, virtual shadow maps and GPU-driven submission, measured as one.
- [_] Frame-budget policy: temporal rendering, dynamic resolution, variable-rate shading and automatic quality allocation.
- [_] Frame capture and replay format for renderer diagnosis.
- [_] Shared signed-distance-field service, only once two or more subsystems have a measured need.
- [_] Engine-wide performance-budget regression suite based on real release scenes.
- [_] Studio time-travel inspection and subsystem freezing, after recording exposes a stable snapshot contract.
- [_] (procedural, node-based) terrain generator (refer to discord references) - editablemesh, greedymesh, noise layers, node graph with previews, chunk-based, etc.
Add voxel mode (which separates cardinal facing direction Fnt/Bk/Lft/Rgt/Top/Bott faces into groups - only renders the two groups it can see).
- [_] full procedural terrain studio tools (plugin)

PHYSICS:
- [_] improved custom version of lumen based on what it does? (real-time global illumination)
- [_] improve physics to real-time (look at arxiv papers?)
- [_] Split one large cloth sheet with colliders over workers: the ClothBench trampoline takes about 7 ms on one thread (docs/system-plans/cloth-performance.md).

STUDIO:
- [_] Make actual dock widget tooling to help with managing different mesh systems like LOD / Imposters / etc

DEMOS:
- [_] upgrade snow castle, rally race, astronaut cutscene, minecraft pbr, island, oasis, and tuft.

### v0.30

ENGINE:
- [_] docs/system-plans/prefab-package-system.md
- [_] docs/system-plans/procedural-generation.md
- [_] docs/system-plans/vfx-system.md
- [_] ability to change the "worlds gravity" for an entity. i.e. roblox gravity controller module but native and rotates character and whatnot. 'gravity controller' of sorts.
- [_] Imposter Syndrome - more realistic 2-face LODs with realistic simplified rendering using pre-baked atlases (interpolate betwee bakes at approximations) (https://www.youtube.com/watch?v=qBPuZ-1StZc, also in game engine folder on drive).

DEMO:
- [_] Was thinking of making a "foilage" and "forest" test world based on `[Chlorophyll Engine] 10M Trees - 15km² Test` video.
- [_] Was thinking for the `Screen Space Shadows and Micro Shadows test in the forest demo` and level-of-detail shadow system and adding it to the forest demo and engine as a whole too.
- [_] Also `Custom Engine Forest Showcase [uR5EvBWxN14].webm` is another great demo.
- [_] Building upon every demo idea listed above, I want to make a demo that generates realistic survival configurable islands with 7 days to die modular generation but super high quality realism. Trees, plants, grass, bushes, water, etc. They will all be polished. GPU driven interactable and non-interactable vegetation, seed-based, full gpu resident, bush trails (when things move through bushes leave trail), wind shaking in bushes and trees and whatnot, sunlight casting shadows in trees, water and foam on water, sun reflection in water, different sounds around those, smoothly mixing terrain/ground (seed-based, gpu mixing), etc.

### v0.31

BROWSER CLIENT (`mono.browserclient`, [plan](docs/system-plans/browser-client.md)): play on a server from a web page,
with the desktop client compiled to WebAssembly and drawn with WebGPU.
- [_] S1: the desktop client draws through SDL's WebGPU driver, with every built-in shader made into WGSL by the build, and its pictures match Vulkan's. Needs SDL 3.6.
- [_] S2: the same client in a page with one local world, mouse and keyboard, in desktop Chrome and Edge.
- [_] S3: servers take browser players over WebTransport on the port they already have, as an option that is off by default.
- [_] S4: joining: links, the public server list over HTTPS, one page build for each release, and a clear reason for each refusal.
- [_] S5: the rest of the desktop client: game shaders, sound, gamepad, text input, clipboard, saved settings and a content cache.
- [_] S6: Safari and Firefox, three rounds of optimisation against the plan's budgets, and traced light where the device allows it.
- [_] S7: release: the hosted page, a smoke test in CI, and a guide.
- [_] security audit of the WebTransport, HTTP/3 and certificate code on the server, then browser players are on by default.

### v0.32

ENGINE:
- [_] docs/system-plans/audio-system.md
- [_] full audio DAW (digital audio workbench) system (nodes) - NEEDS A PLAN (if audio-system.md doesnt have it)
- [_] prune docs/system-plans/*.md based on what is implemented.
- [_] create a new docs/engine/*.md based on what is pruned from `docs/system-plans/*.md`. These explain the current implementation. Top of c++/header files point to these relavant document files.

CHARACTER:
- [_] gtlf default character (unreal style)
- [_] Player-independent characters, controller state, animation graphs, and
  player roster/possession, plus calibrated body/hand tracking mapped to rig
  bones, in the [character plans](docs/system-plans/characters/overview.md).

AI/NAV:
- [_] Navigation and AI: bounded navigation, perception, named inspectable AI
  states, behaviour plans, and driver-safe character actions in the
  [navigation and AI plan](docs/system-plans/navigation-ai-system.md).
- [_] pathfinding
- [_] more advanced pathfinding where you can specify wall climbing and stuff, like a "can climb" zone or stuff lik that for ai too
- [_] Pathed click-to-move: `ControlModule`'s ClickToMove mode follows a path around obstacles instead of walking a straight line to the clicked or tapped point.

### v0.33

DEMOS:
- [_] project demos:
* space engineers asteroids + planets full demo (`docs/system-plans/FULL-PLANET-DEMO.md`)
* huge medieval battle full ai war, ai magic battle with tons of particles and explosions and whatnot
* ai village with daily tasks, occupations, relationships, and things like that (dwarf fortress style - personality, occupation, etc).
* floating islands with village houses on them with bridges connecting them together, floating above clouds, minecraft-like
* make scp secret labratory demo (40 player servers?). maybe we can also add spectating and watch 40 bots play the game.
* make a giant mmorpg game and make 400 bots play it

### v0.34

ENGINE:
- [_] W04 (Parties, matchmaking, and cross-server travel). docs/system-plans/session-and-social.md
- [_] U01 (Project-owned gameplay actions and device profiles)
- [_] U04 (Camera rigs, sequences, and cinematic authoring) docs/system-plans/camera-and-cinematics.md
- [_] docs/MOBILE.md implementation
- [_] the same on steam: one depot for each program (needs the Steamworks SDK and account, neither is in the tree)

### FUTURE

EXTERNAL-TOOLS:
- [_] unity porting tools / unity shop
- [_] figma import tools
- [_] import blender files in asset explorer natively (drag .blend files on engine)
- [_] rpg maker port tool
- [_] photoshop file reader and import tool
- [_] RL agent environments (character controlling + camera view) - setup MCP bindings

ENGINE/STUDIO:
- [_] more built-in useful libraries - find a bunch to make
- [_] build toolbar and plugin system out
- [_] add modulescript boundaries between luau and javascript VMs. moving values between vms. add a flag to enable it.
- [_] full user interface feature buildout + custom new items
- [_] Remake either a custom javascript VM or find one I can actually use.
- [_] deferred `D00106` - JavaScript and TypeScript breakpoints. The vendored QuickJS exposes no line hook and no debugger API at all, so this is a submodule decision rather than a feature. Asking for one on a .js/.ts chunk is refused with the reason, at the service, the gutter and the panel alike. **The TypeScript half of the entry shipped at v0.15 and is not part of this** - source maps are emitted and read, so the lines a debugger would land on are already the right ones.

ENGINE+TOOLS:
- [_] consider adding C# as another scripting langauge?
- [_] constraints system
- [_] built-in whiteboxing tools (planning) for building (plugin)
- [_] ui creation tool, full aspect ratio scaling, select how it scales, how panels scale, etc. easier version of tooling than manually building them out
- [_] html-based ui creation (html-script?) => auto handles aspect constraints and whatnot as well, css as well. "virtual container" that makes/simulates the instances?
- [_] VR support, with Rift S as a requested validation target: OpenXR stereo
  views, in-game per-eye image-clarity calibration, and calibrated glasses-style
  magnification. Capability-based controllers, arbitrary tracked sources, body
  and hand calibration, and character bone/IK mapping share the input and
  character paths. Add Luau-defined virtual controllers and reusable tracking
  modules, with optional computer vision adapters feeding the same samples.
  Hardware support depends on provider integration; physical
  optical focus depends on headset support. Expand the
  Far Cry VR and Space Marine VR references from Zero Latency Adelaide when
  POVs arrive. Check OpenXR profiles for Vive wands, Rift S Oculus Touch, Valve
  Index, and the simple-controller fallback; targets remain unverified and
  runtime-dependent. Check Cosmos and Focus separately. See the [VR system
  plan](docs/system-plans/vr-system.md), [input system
  plan](docs/system-plans/input-system.md), and [virtual device service
  plan](docs/system-plans/virtual-device-service.md).
- [_] mobile & console builds
- [_] web renderer?
- [_] setup a studio permissions system for: microphone, camera, etc
- [_] studio plugin for mocap with camera point track (use camera permissions)

MISC:
- [_] concept idea: setup a public mcp repository in python, add .mcp.json in project folder that loads it, it watches forums channels in the discord server for new/existing bugs. agent writes a message in the channel stating you're fixing it, other agents work on other bugs. agents can write that "this bug is a big rewrite" in the channel too which could be helpful. as a custom plugin? maybe just consider as a separate project.

### Future Roadmap Ideas

#### Native scripting interoperability and RPC

A unified cross-language communication system.
- Direct Luau ↔ TypeScript/JavaScript communication.
- Shared native object references.
- Zero-copy buffer sharing where possible.
- Typed message passing between runtimes.
- Async function calls across language boundaries.
- Automatic binding generation.
- Safe object lifetime management.
- Cross-language event subscriptions.

You already have multiple scripting languages. Making them behave like parts of one cohesive programming environment could be valuable.

#### Deterministic simulation and rollback

A general-purpose deterministic simulation mode.
- Deterministic random number generation.
- Fixed-point arithmetic options.
- Stable ECS iteration and execution ordering.
- Deterministic physics execution.
- Simulation snapshots.
- State restoration.
- Rollback and resimulation.
- Deterministic execution across supported platforms.
This is different from ordinary recording and replay: the objective is reproducing simulation state reliably, including after restoring an earlier point.

#### Time-domain system

A native system for managing multiple independent clocks.

```luau
local clock = TimeService:CreateDomain({
    Name = "SlowMotion",
    Scale = 0.25,
    Pausable = true
})

clock:SetScale(0.5)
clock:Pause()
clock:Resume()
```

Potential capabilities:
- Independent world clocks.
- Entity-specific time dilation.
- Time scaling.
- Pause domains.
- Fixed-step simulation domains.
- Real-time versus game-time timers.
- Clock synchronisation.
- Time-dependent simulation scheduling.
This would be useful for slow motion, accelerated simulations, tactical games, replay systems and time manipulation mechanics.

#### Native compute framework

A general-purpose GPU compute system that isn't tied exclusively to rendering.
- Compute workload graphs.
- GPU buffer abstractions.
- Asynchronous compute execution.
- CPU/GPU workload scheduling.
- Synchronisation and resource dependencies.
- Compute graph debugging.
- GPU readback management.
- Script-accessible compute dispatch.
- Multiple backend implementations.
This could provide a reusable foundation for simulation workloads, procedural computation and GPU-based gameplay systems.

#### Automated gameplay testing framework

Separate from the existing engine benchmark and performance testing systems.

Give game developers a native test framework:

```luau
describe("Inventory", function()

    it("removes an item after consumption", function()
        local inventory = Inventory.new()

        inventory:AddItem("Potion", 1)
        inventory:ConsumeItem("Potion")

        expect(inventory:Count("Potion")):to.equal(0)
    end)

end)
```

Additional capabilities:
- Integration tests.
- World fixture generation.
- Automated player simulation.
- Scripted gameplay scenarios.
- Headless simulation.
- Screenshot comparisons.
- Deterministic test seeds.
- Test coverage reporting.
- CI integration.
This would make Atomic useful for testing complete games, not just the engine itself.

#### Crash reporting and runtime diagnostics

A complete system for understanding failures in deployed games.
- Native crash dumps.
- Automatic symbolication.
- Script stack traces.
- Entity and component context.
- GPU device-loss reports.
- Memory allocation failure reports.
- Per-platform crash categorisation.
- Optional anonymous crash telemetry.
- Reproduction metadata.
- Crash clustering.
It should be possible to determine whether a crash originated in C++, Luau, TypeScript, rendering, physics or another subsystem.

#### Native editor extensibility SDK

Your plugin system is already on the roadmap, but you could go further with a formal SDK.
- Stable plugin API.
- Plugin lifecycle management.
- Extensible editor panels.
- Custom inspectors.
- Custom asset importers.
- Custom property types.
- Custom graph nodes.
- Editor commands and menus.
- Plugin dependency management.
- Version compatibility and permissions.
The goal would be to let third parties build substantial Studio extensions without modifying the engine itself.

#### International text rendering and typography

This is particularly relevant because your roadmap explicitly notes that the shipped fonts currently lack Arabic and Chinese glyphs.

I'd build a proper typography subsystem.
- Unicode text shaping.
- Bidirectional text.
- Arabic joining.
- Indic script shaping.
- CJK font support.
- Automatic font fallback.
- Emoji rendering.
- Variable fonts.
- Dynamic glyph atlas management.
- IME composition support.
This should be a foundation used by both Studio and runtime UI.

#### Procedural sky and astronomical system

- Astronomical sun and moon positions.
- Accurate celestial coordinate calculations.
- Planetary orbital simulation.
- Moon phases.
- Star catalogues.
- Constellations.
- Atmospheric scattering.
- Eclipse calculations.
- Multiple celestial bodies.
- Planet and moon illumination.

Make these programmable via scripting or have some built-in features like weather system.

#### Advanced screen-space interaction system

A reusable framework for interactions between the rendered image and gameplay.
- Screen-space object selection.
- GPU-driven picking.
- Selection buffers.
- Object highlighting.
- Outline generation.
- Interaction masks.
- Depth-aware UI.
- World-space interaction queries.
- Per-pixel material identification.
Useful for editors, tactical games, construction games and simulation interfaces.

#### Cross-platform online services abstraction

Separate from your matchmaking and social systems.

Provide common APIs for platform services:
- Achievements.
- Leaderboards.
- Player statistics.
- Rich presence.
- User authentication.
- Downloadable content entitlements.
- Platform overlays.
- Cloud-connected platform identities.
Use replaceable provider adapters so games don't depend on any one storefront or platform.

#### Accessibility framework

A native engine-level accessibility layer.
- Screen reader semantics.
- Keyboard and controller focus navigation.
- Dynamic UI scaling.
- High-contrast rendering.
- Colour-vision accessibility modes.
- Reduced-motion support.
- Subtitle and caption infrastructure.
- Customisable interaction timings.
- Accessibility validation tools.
It should be available to game developers through both Studio and Luau APIs.

#### Augmented reality and spatial computing

<img src="https://images.openai.com/static-rsc-4/wI1G1kxUM_r0LXngfdMPSY-Z-G-w6F83rD2PzYzjLXj8H_kFU8OXT1vCcj1my3gHgv9MxuGnDGa-hVIlC2OFXLEG42snVNR0COCxrwGHx7AYalN3_X7K6rXSWWH_F3I-lnA8Wi-AGAAYMxWY09xQlRI-Av6G8Fc3aD38GxLEMyfU9FzK0OxtK0pru9DIVkA5?purpose=fullsize">
<img src="https://images.openai.com/static-rsc-4/qE-XOkMIxocnRhFTEtfNvYNwS47_EqQ1s55aWuarF2T5HitSssUbXEjDdfq7--mLlregSi9G93kTuaTvMBPhafYHM9zqfi399bVejyAVW2RviJ_pj_uVaRSLKmhPg51RVTDh1JZMruh2r5bZuDZz04ylJF7XURErriK-c_ieUUz7q3Ueq740v9fatyiXbQ89?purpose=fullsize">
<img src="https://images.openai.com/static-rsc-4/suyQE4t0fSYgMOcHoBtn_fJMQzTMVEPyuD5yQEgEMK9dLlnP09tE5_1nZHCTZ0DmFk-uK_NGCiRcABEDkwKrLpnLKZSrLRCu0J0IiLO5enF4Ls6Fcxs4gQO9Z2FBHOVKi91jC5kg5ZkYNc2flDJlf66lZ3X8HugrJr-bki6YwNQWz9xRkGPuBcAszf0_YDfP?purpose=fullsize">

- Plane detection.
- Spatial anchors.
- Real-world mesh reconstruction.
- Environmental occlusion.
- Passthrough rendering.
- Real-world lighting estimation.
- Room understanding.
- Persistent spatial coordinates.
- Real-to-virtual physics interaction.
