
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

### v0.28

ENGINE:
- [x] Input actions, normalized devices, and a bounded `VirtualDeviceService`
  for custom controllers and external ingress: maps, contexts, rebinding, player
  profiles, accessibility, a controls page, rumble, settings for each model of
  pad, pens, touch layouts with a Studio editor, and input traces that play again
  ([input actions](docs/engine/INPUT_ACTIONS.md), [virtual
  devices](docs/engine/VIRTUAL_DEVICES.md)). The [input system
  plan](docs/system-plans/input.md) lists what is not built.
- [x] AutomationService lets a client script play the game with mouse, keyboard, gamepad and touch, with an on-screen notice and F11 to stop it ([guide](docs/engine/AUTOMATION.md))
- [x] breakpoint history list per-script: every breakpoint keeps its iterations, with changed values marked, number plots, a two-iteration diff and text or CSV export ([guide](docs/engine/BREAKPOINTS.md))
- [x] breakpoints and line spans profile each iteration: total compute, memory allocated and memory released, with time and allocation flame graphs ([guide](docs/engine/BREAKPOINTS.md))
- [x] surface masks: paint named areas such as "Vegetation" on parts and terrain, from Studio or a script, and grow from the paint, with noise maps for temperature choosing the plants and blending grass into moss ([guide](docs/engine/SURFACE_MASKS.md))
- [x] procedural vegetation: trees, shrubs, ferns, grass, flowers, moss, cacti and mushrooms from recipes, chosen by temperature, moisture and fertility, on painted masks or generated terrain ([guide](docs/engine/VEGETATION.md))
- [x] Security audit of what scripts reach outside: the parsers that untrusted peers reach (RFC 6455 in `mono.engine/net/src/websocket`, HTTP answers in `net/src/fetch`), the TLS and certificate checks on Mbed TLS (`net/src/tls`, `net/src/Stream.cpp`), the check on resolved addresses (`net/src/Dial.cpp`), and the allow lists and limits that hold scripts to what the host named (`game/ScriptNetwork.hpp`). See the guides for [WebSockets](docs/engine/SCRIPT_WEBSOCKETS.md) and [requests](docs/engine/SCRIPT_HTTP.md).
- [x] One benchmark tool behind `just bench`, in place of `version-impact`, `demo-bench`, `demo-profile`, `demo-frame-rates` and the separate bench recipes: runs of a minute, or 30 seconds for the big worlds, over demos, servers, links and functions, an id for each entry (a new demo has one by itself, a second implementation is one entry), and frame time, heap, GPU memory and CPU to GPU traffic read from the existing profilers into a kept history ([plan](docs/system-plans/engine-tooling.md)).
- [x] ability to change the "worlds gravity" for an entity. i.e. roblox gravity controller module but native and rotates character and whatnot. 'gravity controller' of sorts.
- [x] procedural planets: baked plates, climate and rivers, seeded detail near the eye, gravity to the middle, sky, sea, clouds, blended biomes, only edits saved ([guide](docs/engine/PLANETS.md))
- [x] go thorugh the engine and lets build a "delta change profiler" which tracks when we 'update' something due to a change. this way we can find spots that are always-updating when it should be delta-updating only. we keep finding lag issues where its always updating every frame, or its scanning over several worlds in sequential lists instead of a full batched call across each world for vectorised. basically its the same as frame graph but its a per-frame COUNTER instead, whenever its 'hit' we increment a string id for that location, then we can track it using the string dot hierarchy for the bar chart, showing what updated that frame. ([guide](docs/PROFILING.md))
- [x] go through v0.28 additions and revisit and improve computations and code where you can. "delta change profiler" would be useful here.
- [x] add documentation and code rules/tools for the "delta change profiler" as well to identify areas if possible.
- [x] CPU and GPU Memory Graphs below the frame graphs, in Studio and the client: who holds how much memory, by system. A "precise breakdown" switch there and in the CPU FrameGraph goes between one bar for each system and all inside it.
- [x] The profilers of a running client, server or Studio as a page in a browser, behind `--dashboard`: CPU and GPU flame graphs, the memory graphs, every world with its tick rate, frames a second, threads, traffic, links and counters ([guide](docs/PROFILING.md#the-dashboard-in-a-browser))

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
- [x] Octahedral impostors for any mesh, with lighting, shadows, depth and a shared atlas ([guide](docs/engine/IMPOSTORS.md)).
- [x] add two render graph nodes for: `path tracing` and `ray tracing` as built-in extras with mixed scales (upsampling? dlss support? amd one? etc.) and add presets to use them.
- [x] godot's render graphs (design-wise, separate into layers)
- [x] 2D & PSEUDO & ORTHOG & 3D view graph modes (also allow for orthogonal views/projections)
- [x] water ripples from wind along water (native water sim dependency)
- [x] merge the cloud effects into the cloud compute entity as new components. this way we don't waste a new 'class instance' just for these effect when they should all be under a component that render the effects from a cloud 'class' parented under lighting.
- [x] reversed depth for the scene, so far worlds sort right and keep their horizon with a near plane of 0.1 m ([guide](docs/engine/RENDERING_PRESETS.md#depth-in-a-frame-of-your-own)).
- [x] could we try some minecraft shaders / pbr texture packs as test items? maybe upload to my cdn and then load it and ill check if it works
- [x] water wave refractions and lighting underwater: waves throw a net of sunlight on the bed, seen from above and from under water, and `WaterBody.Caustics` sets how strong or turns it off. A picture of your own or lines under the crests of the real waves can take its place ([guide](docs/engine/WATER.md))
- [x] TornadoSim upgrade with native C++ one from other repository: the `Tornado` demo
- [x] upgraded weather demo
- [x] cloud and light diffusion, cloud edge diffusion from sunlight, and lamps that light a `Volume` from inside ([guide](docs/engine/LIGHT_SCATTERING.md))
- [x] light scattering in materials: `Sparkle` and `Scattering` for sand, snow, wax, leaves and glitter, with a map of them from a picture or an Image Composer graph that works with the other maps of a PBR material, on terrain and imported models too, and an `AuroraEffect` ([guide](docs/engine/LIGHT_SCATTERING.md))
- [x] wet surfaces: sand that waves leave shines until it is dry, and `SurfaceWetness` splashes, wipes and dries water or oil that ages on parts ([guide](docs/engine/LIGHT_SCATTERING.md))
- [x] light through things: what you see through any stack of glass, water, fog, doorways and wormholes is the mix of all of it, in drawn and in traced frames ([guide](docs/engine/LIGHT_THROUGH_THINGS.md))
- [x] mesh-and-shin fur rendering (volume -> slices -> varying sized slice volumes -> hair strands, cheap shader to run)
- [x] a `Fur` instance for a part or a whole model: every number of the coat as a typed property, a dropdown for what it is drawn as (strands, streaks, both or fine curves), in scripts and in Studio, with the old strand styles still working ([guide](docs/engine/SHELLS.md))
- [x] imagecomposer improvements
- [x] luau global libraries caller improvements
- [x] shader compilation improvements
- [x] optimise and improve new and old implementations
- [x] particles for fireworks: trails that follow a particle, even bursts, splits, halos ([guide](docs/engine/EFFECTS.md#sparks-and-stars))
- [x] screenspace scattering and baking static scenes
- [x] light probes: `LightProbeVolume`, a box of probes baked in Studio that lights what stands and what moves with the light its room hands on ([guide](docs/engine/BOUNCED_LIGHT.md))
- [x] reflection probes: `ReflectionProbe`, a baked picture of a room for what shines in it, with the sky of the moment in its windows ([guide](docs/engine/BOUNCED_LIGHT.md#what-shines-baked-too))
- [x] probes you can see in Studio: an orb at each with the light it holds, a mirror ball for a reflection probe, and the box each covers
- [x] WaterVolume which is a cube of water, also terrain can paint same water
- [x] upscaling a player can choose: FSR 1, FSR 2, DLSS and an AI upscaler of our own, with the size drawn and the size built up to, in the client's, the server's and Studio's settings ([guide](docs/engine/RENDERING_PRESETS.md#choosing-an-upscaler))
- [x] Imposter Syndrome - more realistic 2-face LODs with realistic simplified rendering using pre-baked atlases (interpolate betwee bakes at approximations) (https://www.youtube.com/watch?v=qBPuZ-1StZc, also in game engine folder on drive). Built as octahedral impostors ([guide](docs/engine/IMPOSTORS.md)).
- [x] More than 16 impostor atlases in the same memory: a mixed forest wants up to 42, and the trees without one stay coarse meshes. Packed into BC7, 64 fit ([guide](docs/engine/IMPOSTORS.md)).
- [x] Impostors of thin trees keep their cover: some lost half of it.
- [x] ensure engine checks for tiny pixel things being rendered and does not render unnecessary items (i.e. zindex + cull).

PIPELINES:
- [x] [asset-pipelines](docs/engine/ASSET_PIPELINE.md)
- [x] [network-sim-and-multiplayer](docs/engine/NETWORK_SIMULATION.md)
- [x] [native-water-and-fluid-sim](docs/engine/WATER.md)
- [x] [distributed-world-sim](docs/engine/SPLIT_WORLDS.md), every slice after 1a.
- [x] [character-addons](docs/engine/MOTION.md)

STUDIO:
- [x] Play draws what changed: a client makes again only the draw rows that were written or move, far trees and ground are shared between the worlds of one process, and foliage tables stay on the GPU until what is in them changes
- [x] every built-in demo is one folder with its world, its player's half and its assets ([demo assets](docs/engine/DEMO_ASSETS.md))

EXPORT-GAME:
- [x] make a installer app (mono.installer) that lets you select / change what is installed whenever you want (checkbox options). one-stop shop to install all of these from the github releases. (fetch, release parsing and version list verified against the real GitHub API with ATOMIC_LIVE_GITHUB=1)
- [x] build engine runtime (RPGMV maker-style, install once run any games) (the `runtime` archive of client + launcher ships from package-components.sh and is offered by the installer; publishes with the next tag)
- [x] game world file + assets in a folder, runtime loads it on demand (i.e. we can just have a launcher in the game folder to open atomic with it)
- [x] runtime can have both server and client installed so any LAN/online games can be setup instantly without cdn (it'll load game files in folder and engine files available) (demonstrated live: a server on 127.0.0.1:51999 admitted a headless client over QUIC and replicated 2 entities, 0 ticks behind)
- [x] cdn can be installed separately so cdn servers have minimal install size
- [x] I can then publish on github server/client/cdn executables and packages separately, so only what you need can be installed (client -> connect to games, server -> host games, cdn -> remote assets if not game folder) (per-component archives and manifest)
- [x] when client is run, lets have it auto check localhost + LAN for active servers (with a refresh button), or put in own ip for remote. maybe a 'address book' where you can put your own in?
- [x] when server starts, list info in a terminal like IP, port, etc.
- [x] when cdn starts, list info in a terminal like IP, port, key, etc.

BROWSER CLIENT (`mono.browserclient`, [plan](docs/system-plans/browser-client.md)): play on a server from a web page,
with the desktop client compiled to WebAssembly and drawn with WebGPU.
- [x] S2: the same client in a page with one local world, mouse and keyboard, in desktop Chrome.
- [x] S3, first step: a server takes pages of the origins it names (`--page-origin`), over a WebSocket on the TCP port of the same number.
- [x] S3: servers take browser players over WebTransport on the port they already have, as an option that is off by default (`--page-webtransport`).

DEMO:
- [x] Was thinking of making a "foilage" and "forest" test world based on `[Chlorophyll Engine] 10M Trees - 15km² Test` video.
- [x] Was thinking for the `Screen Space Shadows and Micro Shadows test in the forest demo` and level-of-detail shadow system and adding it to the forest demo and engine as a whole too.
- [x] Also `Custom Engine Forest Showcase [uR5EvBWxN14].webm` is another great demo.
- [x] Building upon every demo idea listed above, I want to make a demo that generates realistic survival configurable islands with 7 days to die modular generation but super high quality realism. Trees, plants, grass, bushes, water, etc. They will all be polished. GPU driven interactable and non-interactable vegetation, seed-based, full gpu resident, bush trails (when things move through bushes leave trail), wind shaking in bushes and trees and whatnot, sunlight casting shadows in trees, water and foam on water, sun reflection in water, different sounds around those, smoothly mixing terrain/ground (seed-based, gpu mixing), etc.
- [x] procedural planet demo: a planet with named biomes and trees invented from its seed, a moon and asteroids in one world, flown from space to the ground and walked on ([guide](docs/engine/PLANETS.md))

### v0.29

BUGS:
- [_] oasis demo when you walk through the ruined portal - vegetation pops out the blue.
- [_] oasis demo when you go through wormhole vegetation pops out the blue.
- [_] fix the planet jittering completely (maybe we should have the client be the one who renders it?). this seems like a larger problem though because it doesn't move on the server in the first place only the character does.

BROWSER CLIENT (`mono.browserclient`, [plan](docs/system-plans/browser-client.md)): play on a server from a web page,
with the desktop client compiled to WebAssembly and drawn with WebGPU.
- [_] S1: the desktop client draws through SDL's WebGPU driver, with every built-in shader made into WGSL by the build, and its pictures match Vulkan's. Needs SDL 3.6.
- [_] S3, rest: 2 desktop and 2 page players for 10 minutes, and the age of what a page shows under loss against a desktop client's.
- [_] S4: joining: links, the public server list over HTTPS, one page build for each release, and a clear reason for each refusal.
- [_] S5: the rest of the desktop client: game shaders, sound, gamepad, text input, clipboard, saved settings and a content cache.
- [_] S6: Safari and Firefox, three rounds of optimisation against the plan's budgets, and traced light where the device allows it.
- [_] S7: release: the hosted page, a smoke test in CI, and a guide.
- [_] security audit of the `--page-origin` WebSocket listener (`PageTransport`, `websocket/Hub`) on the server.
- [_] security audit of the WebTransport, HTTP/3 and certificate code on the server, then browser players are on by default.

\[POLISH / REVISIT / PLAN\] THEN IMPLEMENT:
- [_] docs/system-plans/terrain-system.md
- [_] Frame capture and replay format for renderer diagnosis.
- [_] Studio time-travel inspection and subsystem freezing, after recording exposes a stable snapshot contract.
- [_] terrain diffusion as a noise generation option
- [_] (procedural, node-based) terrain generator (refer to discord references) - editablemesh, greedymesh, noise layers, node graph with previews, chunk-based, etc.
Add voxel mode (which separates cardinal facing direction Fnt/Bk/Lft/Rgt/Top/Bott faces into groups - only renders the two groups it can see).
- [_] full procedural terrain studio tools (plugin)

ENGINE:
- [x] prove one full installer download, once a published release carries the per-component archives (v0.27.0 has none)
- [_] replication needs to become a graph as well so we can do the more advanced logic mentioned in the "sword-art-online-inspired mmorpg game" with precision changing depending on bots and distance from player.
- [_] different type of game shaders; cartoon, outlines only, anime-aesthetic, toy-cartoon, cell-shaded, etc. these are built-in shaders which can be applied directly to the local camera (server and client and studio) that apply the effect on all rendering - works for wormholes/portals, foliage and all that.
- [_] built-in color picker, gradient builder, etc. roblox reference but nicer looking and support algorithmic generation (via scripts, scripting bindings like ColorGradient.new/fromKeypoints, etc).
- [_] revisit the the large demos with big bottleneck issues (the big bottleneck document) and improve it by making it scale with the card.
- [_] revisit systems that can "cache" results and lets compute it in a way where we pre-step to compute re-usable values and then post-step where we apply computations using that precompute. it can have many pre and post steps, as long as, more than one instance of usage is used and its worth the cost. i.e. rendering and shaders could benefit a lot
- [_] U02 (Audio effects, spatial filtering, and acoustic zones, roll-off, echoing, raytraced-audio (ask user for references)).
- [_] U03 (Streaming media, adaptive music, and voice transport)
- [_] Virtual texturing, what is left of the renderer residency program. Geometry, shadows and submission are under BETTER LIGHT.
- [_] Shared signed-distance-field service, only once two or more subsystems have a measured need. [Live light](docs/system-plans/live-light.md) measured and has none.
- [_] Engine-wide performance-budget regression suite based on real release scenes.

STUDIO:
- [_] create tooling for each new addition in v0.28;
* fur-creator dock widget -> export to luau / json, import too, save in world file
* planet-creator dock widget -> export to luau / json, import too, save in world file
* biome mixing -> export to luau / json, import too, save in world file
- [_] add two types of world files; aworld = with studio data (all-world), sworld = without studio data (stripped-world)
* aworld is with all studio data like profiles and presets saved.
* sworld is with all studio stuff stripped out, i.e. for distribution.
* add to export world menu

ESCAPE MENU ([plan](docs/system-plans/escape-menu.md)). One engine menu in the client and in Studio Play, written in scripts at a level that no game script or plugin can reach:
- [_] The `Engine` script level: the menu's own universe, a capability that only the host grants, and a second interface pass on top of the game's.
- [_] One table of player settings, changed live and saved: ray tracing, upscaling, vertical sync, sizes, fullscreen, volume. A player's choice goes before the game's, and a game may name what is drawn when ray tracing is off. The old keyboard menu goes.
- [_] The same menu in every played panel of Studio, in place of the Client Settings window.
- [_] Quality levels (Low, Medium, High) for plant, shadow and impostor distances.
- [_] The Controls page and the browser client on the same menu.

VR AND BODY DEVICES ([named devices](docs/system-plans/vr-and-devices.md#named-devices), [body haptics](docs/system-plans/vr-and-devices.md#body-haptics), [device permissions](docs/system-plans/vr-and-devices.md#device-permissions)). Every popular device is supported:
- [_] Device permissions first: engine settings that switch on suits, body trackers, hands and eyes with the person's own limits, before a game can use them. Scripts ask with `CanUseSuit`, `GetSuitMaxShock` and others. A key stops all.
- [_] Full body trackers over OSC (SlimeVR, VMC) and from mocopi into virtual devices, with a recording. Needs no headset.
- [_] Ready-made virtual devices for hands with 26 joints, body trackers with 17 roles, and eye gaze, in one shared module.
- [_] Device emulator: early and dense PC headset classes, body trackers, gaze, finger poses and a virtual vest.
- [_] Body haptics: effects by place on the body (`PlayHaptic`), one mixer with rumble.
- [_] Device bridge version 2, which also sends haptics out to a program.
- [_] OWO suit: a program on the bridge. Needs an answer on their SDK's licence, and a tester with the suit.
- [_] bHaptics, TrueGear and Razer Sensa HD: a program for each maker. bHaptics needs a word from them on their agreement, TrueGear a way in from a PC.
- [_] Woojer and other audio vests: choice of audio output, and a felt low channel with its own level.
- [_] OpenXR headsets: stereo picture, controllers with a fallback for unknown ones, then trackers, hands and gaze. First Quest 3 through SteamVR. The 13 headsets with 1 % or more on Steam and the Vive Pro Eye each get a row, tried or "should work". Needs SDL 3.6, as the browser client does.

BETTER LIGHT ([what the videos about Nanite, Lumen and path tracing show, and who owns what](docs/system-plans/light-features.md)). Judged against `reference-trace`, at rest and moving:
- [_] A judge that fails: `just light-check` measures the error of a view, how fast a switched lamp shows, and flicker.
- [_] Card scene: the card lists what each eye, shadow map and mirror sees, 64 a frame, with levels ([plan](docs/system-plans/card-scene.md)).
- [_] Card scene: fields of things from a rule (`PlaceShader`), such as a ring of rocks, with nothing sent. Two passes against hidden things, only if they pay.
- [_] Shadow pages: the sun's shadows in 11 levels, sharp near and far, drawn again only where something moved, soft by the sun's true width ([plan](docs/system-plans/shadow-pages.md)).
- [_] Shadow pages: lamp shadows that are kept, cast by plants and ground too, and small maps for 1,024 far lamps.
- [_] Shadow pages: shafts of sun in fog, and shade on water at every distance.
- [_] Stars: a `Star` instance with a place in the world gives the sunlight, its way and its shadows; worlds without one look as before ([plan](docs/system-plans/star-light.md)).
- [_] Stars: day and night for each body, eclipses, and light that spreads from a near star.
- [_] Stars: up to four at once, each with shadows, sky, clouds and glitter, in drawn and traced frames.
- [_] Planet demo with one star that stands in the world, and a view with two suns.
- [_] One table of a world's lamps for rays, in place of the 16 a view ([plan](docs/system-plans/many-lights.md), M1).
- [_] Live light, the custom version of Lumen: light off other surfaces kept once for a world, with no bake, as levels of `Lighting.BouncedLight` ([plan](docs/system-plans/live-light.md)).
- [_] Live light: fog, particles, water and glass take it, and rough reflections see beyond the screen.
- [_] Rays: a thousand things that arrive at once cost no long frame, a guide to where light comes from, one shared filter ([plan](docs/system-plans/path-light.md), R0 to R2).

BETTER_FEELS:
- [_] better shadows in foliage, look at reference videos how much smoother and sharper shadows are, want native ([extreme foliage](docs/system-plans/foliage.md), S3)

EXTREME FOLIAGE AND PACKED MATERIALS ([foliage plan](docs/system-plans/foliage.md), [packed PBR plan](docs/system-plans/extreme_packed_pbr.md)). Judged by turns against today in `WildForest`:
- [_] Leaves as 16 byte rows on shared sheets, each bent by one curve, with no stored corners and no work for the processor.
- [_] Curve trees on the card: stem, limb, branch, leaf, with wind, shelter, weight and stiffness. One side of a bush takes the wind while the other holds.
- [_] Trees built from a small pool of shared limbs, a level of detail for each branch: 2 MB a species where an oak holds 24.6.
- [_] Leaf pictures with colour, normal, roughness and height, sun through them, wetness as a mix, sharp leaf shadows, no dark blobs under plants.
- [_] The same for bushes, flowers with many stems, ferns, palms, grass, coral and sea plants. Then motion in one drawing and three rounds of optimisation.
- [_] Packed PBR: block textures for every baked picture, each map in the size and bits it needs. 962 MiB of demo pictures come to about 240, a material of 4096 to a set of 2048 at 8.75 MiB in place of 48.
- [_] Packed PBR: sand, cloth and other even materials from a 256 picture and a shared tile of detail, chosen by the author. Leaf sheets for 16 kinds in 8 MB. Materials that ship as their image graph alone.

PARALLAX AND REAL RELIEF ([plan](docs/system-plans/parallax_occlusion.md)). Deep stones, bark and moss without models, and small hills one can walk on:
- [_] Parallax occlusion on parts: a material says how many metres deep its height map is, and stones hide each other, also in mirrors and doorways.
- [_] The same on smooth ground, through one window of heights round the eye, shared with the prints of feet and wheels.
- [_] Small hills as a setting of the ground (`HummockHeight`, `HummockSize`). They collide, and rivers and roads keep their places.
- [_] Deep bark on near trunks, and moss layers that stand out of it.
- [_] Fine mesh near the eye, cut on the card: ragged outlines for ground, trunks, rocks and logs.
- [_] A demo wood with a stone path and a mossy log, and three rounds of speed.

ECS, AND POINTS THAT REMEMBER ([plan](docs/system-plans/ecs-improvements.md)). The store always knows what changed, and what is only seen can move by itself on the card:
- [_] A write is dated in place of making the store distrust a component for life, with an audit that finds pointers kept too long.
- [_] Replication and the caches compare only what may have changed: 0 rows in a server world at rest.
- [_] One reader of changes, and caches that no unrelated tag can break.
- [_] Terms a loop may find missing, bulk tags that beat single ones, and `AddParallel` removed.
- [_] `StepShader`: points of an `InstanceGroup` keep a memory on the card and see their neighbours. Demo: 100,000 birds that avoid each other.
- [_] Fur that lags, settles and takes the mark of a hand, by a spring for each bone.
- [_] Three rounds of speed.

RENDER ADDITIONS ([plan](docs/system-plans/render-additions.md)). Plain parts that look made and used, with no model for it. Off until a material or world asks:
- [_] Micro-bevels on built-in shapes: `EdgeRadius` of a material in metres, light only, with no sparkle far off. With it the `DetailRoom` demo that judges all of this.
- [_] The same on meshes, from an edge map baked once in the background.
- [_] Stock layers for wear: `EdgeWear`, `Grime`, `Dust`, `Streaks` and `Smudges`, in metres, no two things alike.
- [_] `Panels`: plates with seams and screws as a stock layer.
- [_] `DetailKit`: the Space Demo's shapes as a shared library with small things for desks and floors, and `Settle` in Studio, which lets chosen things fall into place.
- [_] Fog by height.
- [_] A better level of ambient occlusion with its own reach, old levels unchanged.
- [_] Contact shadows for the two strongest lamps in a pixel.
- [_] Depth of field that blurs over sharp edges, with round or sided spots of light.
- [_] Demo tour, guide, one profile that turns all of it on, and three rounds of speed.

LOOK, SOUND AND FEEL ([what the reference videos show, and the rules these plans share](docs/system-plans/video-features.md)). For one hero or a million rows, in batches, with hooks and steps an author can replace:
- [_] The first new hook family widens the hook mask from 8 to 32 bits. The five families these plans add do not fit.
- [_] Foliage styles: soft crowns, painted colours and faded edges, the same near, far, on the ground and in traced frames ([plan](docs/system-plans/foliage.md)).
- [_] Plants leave and return one way, for buildings, placement, water and growth. Wind keeps their lengths, blasts and bodies push them and leave contact records. A triangle budget for each view.
- [_] Water: light nets folded by the real surface, waves stirred by bodies and scripts, named waters with physical colour, author's own water looks ([plan](docs/system-plans/water.md)).
- [_] Named looks: colour grade, automatic exposure, zones, cameras and hours ([plan](docs/system-plans/look-and-light.md)).
- [_] Panorama photos as sky, fill light and sun. Lamps in kelvin and lumens, two-colour haze, rim light.
- [_] Lenses in millimetres with upright walls, picture layers for an editor, and a check of scale and light in Studio.
- [_] One width of the sun for sky, shadow, glow and water.
- [_] Sound fields: forests, rivers, shores and rain sound from their places through one bounded mixer node ([plan](docs/system-plans/audio.md)).
- [_] Sound fields: strikes in batches, script steps, a Studio panel, and `WildSound` moved over.
- [_] Game feel: springs in batches, a time for each thing, hit stop, feel profiles, comfort settings and a flash limit ([plan](docs/system-plans/camera-and-feel.md)).
- [_] Game feel: late and early jumps, soft camera follow and shake, painted followers, and a crowd of 10,000 fighters built to measure it.

LOCAL TIME AND SIMULATION ON THE CARD ([plan](docs/system-plans/card-simulation.md)). A beam of light can slow, stop or start time for all it touches, and work that is only seen leaves the processor where that makes the whole frame shorter. Judged on one stress world and one landscape each time:
- [_] Particle field: step and store only the rows that can be drawn, and draw each once.
- [_] `TimeVolume`: a rate from 0 to 4 for a ball, box, cone or the whole world, read by particles, trails, device bodies and device cloth.
- [_] Local time for gameplay bodies, joints and sweeps: a thing at rate r steps by r times the step and weighs 1/r to what it touches.
- [_] Local time for characters, vehicles, owned bodies and prediction.
- [_] Local time for cloth, soft bodies and strands.
- [_] Local time for waves, wind, floating and server water: a clock for each volume.
- [_] Cloth, soft body and strand pictures made on the card from positions sent once.
- [_] Debris on the card with textures and floating, particles that bounce off the world, trails turned in the vertex shader.
- [_] Fire and smoke as a real gas in a bounded grid, with the light it throws.
- [_] Prints of feet, wheels and bodies in sand.
- [_] Moving parts blended between ticks on the card, after the card scene.
- [_] Free water where a wave breaks, about 500,000 particles. First to move to v0.30 if the version is full.
- [_] A beach demo where time runs only in a flashlight, and three rounds of speed.

PHYSICS:
- [_] improve physics to real-time (look at arxiv papers?)
- [_] Split one large cloth sheet with colliders over workers: the ClothBench trampoline takes about 7 ms on one thread (docs/engine/CLOTH.md).
- [_] yeah we need to redo the physics pipeline
* make a super dense plan, construct what we need to consider in it, compile a modular system for computation, consider whether gpu can be used for parallel computes,
* create cpu vectorisations, consider cache hits, spatial query optimisations, static vs dynamic objects and auto tagging in the backend when they don't move for a while,
* multi-threading/processing computation then combine back, profilers and hooks, batched calls where possible, etc.
* lets remove StressPhysics and replace it with Physics50k, Physics100k, Physics250k, Physics500k and Physics1M.
* high speed collisions too (8 different part shooters shooting towards a center point with high speed parts)
* research on internet, design custom implementations, etc.
* we have both standard meshes and custom meshes
* spherical spatial querying around objects for nearby ones (i.e. octree/quadtree?), how do we extend further
* also consider what we currently have and whether we want to keep that, refine it further and/or copy the code

STUDIO:
- [_] Make actual dock widget tooling to help with managing different mesh systems like LOD / Imposters / etc

FIREWORKS UPGRADE ([plan](docs/system-plans/fireworks-upgrade.md)): the Fireworks demo as a full show designer, after a
look through every panel of [PyroViz](https://app.pyroviz.com/). Six decisions in the plan are open.
- [_] N1: release numbers first, then a seed for `VisualEffect` and a start part way, so a cue bursts the same each time and a paused or moved show keeps its real shells.
- [_] N2: the look: stars that streak by speed, smoke that drifts with `Workspace.GlobalWind` and is lit by the bursts.
- [_] N3: four venues (field, mountain lake, harbour city, stadium) with wind, haze, sky, rain and snow, real heights, and bursts mirrored in water.
- [_] N4: from 44 to 110 fireworks: ghost and two-tone shells, horsetails, bees, falling leaves, whistles, multi-break shells, cakes and fronts, waterfalls, wheels, stage flames, half flowers on water, giants up to 48 inches, with own sounds.
- [_] N5: hearts, smileys, digits, letters and own words in the sky, and drone pictures.
- [_] N6: 15 patterns (fan, chase, wave, V, W, roll, scatter and more) with a dashed preview, groups that stay editable, and saved sequences.
- [_] N7: library search by words, filters, favourites and recent, and an effect editor for own variants kept in the show.
- [_] N8: 16 live pads on the keyboard, with snap to the beat and takes that are one undo step.
- [_] N9: sound that arrives late by distance, a mix of music and fireworks, tap tempo, and cameras: audience, wide, tripod, close, from the air, follow, saved views.
- [_] N10: checks (tubes used up, calibre, safety circles, too many shells), cue and cost sheets, a site map, notes, named versions and autosave.
- [_] N11: four new shows (Countdown, Still Water, Match Night, One Giant) and one command that films a show with its sound.
- [_] N12: three rounds of optimisation against the plan's budgets, then the README and the effects guide.

BUILD AND RELEASE (what the logs of the v0.28.0 release and its checks showed; no job failed). Fix the cause of a warning, do not silence it, unless it is proven false:
- [_] browser: `GrownCorners.cpp:97` shifts a hash by 48 bits, and `size_t` has 32 in a page, so the shard a brick goes to is undefined. Look for the same in every other hash that is split.
- [_] GCC 13 says that `EightLand.inl` and `EightLanes.inl` read past the end of their arrays (planet heights, in both register widths). Prove it with the address sanitizer, then fix the code or write down why it is false.
- [_] GCC 13 says that a `SetParam` value at `MaterialGraphPanel.cpp:61` may be read before it is set, and that a sort of `Name`s reached from `LiveImageGraphs.cpp:236` reads past its end. Same treatment.
- [_] compares of signed with unsigned counts in `weather/src/Events.cpp:254` and `world/src/PresentationBus.cpp:249`.
- [_] finish or remove what nothing uses: `PackageUsed` in `JavaScriptRuntime.hpp`, `Rows` in the clip half of `SceneDepth.hpp` and `CaptureWordBytes` in `ResourceImage.cpp` in a page, and `recoverRowsName` in `Authority.cpp` without the profiler.
- [_] page scripts inside C++ (`UdpTransport.cpp`, `DeviceShaders.cpp`): `??=` is a trigraph and `$` is no standard name.
- [_] the three generated texts over 64 KiB (shader sources, Luau declarations, API dump) become embedded bytes, which every compiler has to take.
- [_] MSVC flags that override each other, 1306 lines in the two Windows builds: `/O2` then `/O1` in the dev flavour, and `/W2` to `/W4` then `/w` for vendor code. Set each once.
- [_] QuickJS under MSVC: 5 values that may be read before they are set, and 9 pieces of code that are never reached. Check the 5, then patch or turn the warning off for that file alone.
- [_] macOS links `engine_core`, `engine_assets`, `engine_render` and `shaderc_util` twice.
- [_] `client.portalsession` failed once, on a busy machine: the cancelled client was still alive at the end. Find out whether the test or the client is too slow.
- [_] a test for mirrors and surface cameras with a tag over number 32, which drew wrong until v0.28.0.
- [_] the height of planets on Windows: measure it, since its larger steps are functions there now so that MSVC compiles them in seconds.
- [_] play the Windows and macOS programs by hand. Nobody has for v0.28.0.
- [_] the browser build and a local MSVC build (`windows-msvc`) become part of the checks before a release.

DEMOS:
- [_] upgrade snow castle, rally race, astronaut cutscene, minecraft pbr, island, oasis, and tuft.

### v0.30

ENGINE:
- [_] docs/system-plans/prefab-package-system.md
- [_] docs/system-plans/procedural-generation.md: what is left of it after the placement graph and layered generation below
- [_] docs/system-plans/vfx.md
- [_] docs/system-plans/audio.md
- [_] full audio DAW (digital audio workbench) system (nodes) - planned as slice A6 of [the audio plan](docs/system-plans/audio.md), which has one open decision (E1)
- [x] prune docs/system-plans/*.md based on what is implemented.
- [x] create a new docs/engine/*.md based on what is pruned from `docs/system-plans/*.md`. These explain the current implementation. Top of c++/header files point to these relavant document files.

PROCEDURAL WORLDS ([shared rules](docs/system-plans/video-features.md)):
- [_] Placement graph: rules on paint, meshes and ground that put up to a million things, and run again only where something they read has changed ([plan](docs/system-plans/procedural-generation.md#part-b-placement-graph)).
- [_] Placement graph: rocks that keep their dress when moved, tiles round viewers, models and sounds, script steps, a GPU step games can write, hand edits that last, bake.
- [_] Layered generation: a kernel for layers that depend on each other, with a map of its running steps in Studio ([plan](docs/system-plans/procedural-generation.md#part-a-layered-generation)).
- [_] Layered generation: endless land with wear, rivers and deposit, places and paths over chunk edges, script layers, flight at 300 km/h, live sliders.
- [_] Plant graph: today's species as graphs with equal plants, steps for shape and dress, a Studio canvas, script steps ([plan](docs/system-plans/plant-graph.md)).
- [_] Plant graph: shared branches filled from the graph (drawn since [extreme foliage](docs/system-plans/foliage.md)), cards baked in the engine, forests that age with 527,000 trees round a viewer, trees that fall.
- [_] Shallow braided water over gravel with wet ground, first from scripts, then from the flow of layered generation ([water plan](docs/system-plans/water.md), W7).

BETTER LIGHT ([shared page](docs/system-plans/light-features.md)):
- [_] Many lights: lists by place for thousands of lamps, each with a shadow, by page or by ray ([plan](docs/system-plans/many-lights.md)).
- [_] Many lights: glowing parts, particles and rows of lamps (`LampBatch`) light their surroundings, in drawn and traced frames.
- [_] Cluster geometry: a bench first, whether it pays, then meshes of up to 48 million triangles in clusters ([plan](docs/system-plans/cluster-geometry.md)).
- [_] Cluster geometry: in picture, shadows, mirrors and rays, loaded by pages into a fixed pool, bending meshes too.
- [_] Path light: true materials and glow in the rays, darker woods in mirrors, clouds over all paths ([plan](docs/system-plans/path-light.md)).
- [_] Path light: stills and film that go on until the error asked for is reached.
- [_] Frame budget: a table of levers with cost and error, a drawn size that follows the frame time, Automatic quality, shading at a lower rate by mask ([plan](docs/system-plans/frame-budget.md)).
- [_] Frame budget: two eyes that share shadows, light kept by place and lists.

CHARACTER:
- [_] gtlf default character (unreal style)
- [x] Player-independent characters, controller state, animation graphs, and
  player roster/possession ([guide](docs/engine/CHARACTERS.md)).
- [_] Calibrated body/hand tracking mapped to rig bones, in the [character
  plan](docs/system-plans/characters.md#tracked-character-poses).

AI/NAV:
- [_] Navigation and AI: bounded navigation, perception, named inspectable AI
  states, behaviour plans, and driver-safe character actions in the
  [navigation and AI plan](docs/system-plans/navigation-ai-system.md).
- [_] pathfinding
- [_] more advanced pathfinding where you can specify wall climbing and stuff, like a "can climb" zone or stuff lik that for ai too
- [_] Pathed click-to-move: `ControlModule`'s ClickToMove mode follows a path around obstacles instead of walking a straight line to the clicked or tapped point.

### v0.31

BETTER LIGHT ([shared page](docs/system-plans/light-features.md)):
- [_] Rays in hardware through a patch of SDL for Vulkan, only if a probe halves the time of rays ([plan](docs/system-plans/path-light.md)).
- [_] A network of our own that cleans path traced frames and builds up their size, and Ray Reconstruction as an optional build ([plan](docs/system-plans/neural-picture.md)).
- [_] A trained finish with masks and strength in the author's hands, and authors' own networks, only if an experiment beats rays at equal cost.
- [_] Frames in between, off by default, for the player alone.

TOOLS:
- [_] cinematography tooling (create cutscenes, create movies with deterministic videos, render them in higher quality, etc)
- [_] create a demo anime/3d-cg animation like two wizards fighting it out?

### v0.32

DEMOS:
- [_] project demos:
* space engineers asteroids + planets full demo. maybe also add a mix of Star Citizen into the space engineer demo - orbital paths, stations can move (i.e. orbits) and stuff. plan heavily and deeply before implementing, thinking about what features we want, what engine provides, what some nice additions that are generalised for multi-use could be (that aren't game specific).
* huge medieval battle full ai war, ai magic battle with tons of particles and explosions and whatnot
* ai village with daily tasks, occupations, relationships, and things like that (dwarf fortress style - personality, occupation, etc).
* floating islands with village houses on them with bridges connecting them together, floating above clouds, minecraft-like
* make scp secret labratory demo (40 player servers?). maybe we can also add spectating and watch 40 bots play the game.
* make a sword-art-online-inspired mmorpg game and make 100 bots play it at once, lets optimise heaps, then scale to 200, 400 and 800 bots. we'll see what we can reach. we can have a system that reduces precision depending on how many bots for example (i.e. float4 for rotation precision, full integer for position setting and we can interpolate if close or just teleport when far enough, etc).
* make a moshi-monsters inspired game + datastores
* make a wizard101-inspired game + datastores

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
- [_] able to create custom components in studio (which export in the world) and then write C++ code that handles it inside the studio. sandboxed though so it only works on that C++ code. lots of work for this i think. server-capability-only? or client-driven settings to enable/disable it?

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
  runtime-dependent. Check Cosmos and Focus separately. The devices themselves are
  in v0.29; image clarity, magnification and rig mapping stay here. See the [VR system
  plan](docs/system-plans/vr-and-devices.md), [input system
  plan](docs/system-plans/input.md), and [virtual device service
  plan](docs/engine/VIRTUAL_DEVICES.md).
- [_] setup a studio permissions system for: microphone, camera, etc
- [_] studio plugin for mocap with camera point track (use camera permissions)

MISC:
- [_] concept idea: setup a public mcp repository in python, add .mcp.json in project folder that loads it,
it watches forums channels in the discord server for new/existing bugs. agent writes a message in the channel
stating you're fixing it, other agents work on other bugs. agents can write that "this bug is a big rewrite"
in the channel too which could be helpful. as a custom plugin? maybe just consider as a separate project.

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
