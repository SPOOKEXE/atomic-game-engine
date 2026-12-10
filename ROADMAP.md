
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

### v0.26.2

CURRENT:
- [x] Separate blackhole lens effect from the light emission behavior. That way we can use the lens effect anywhere without the effect. Maybe a LightEmitter (has near-same components as particleemitter but emits a light field)?
- [x] Add AutoLOD to Models and Folders so it auto-applies to items underneath (maybe make the component generalised for any).
- [x] Add a "ReplicateDescendants" property to Replicate components too so that you can disable replicating children under an entity. Handle cases when they've already replicated and its disabled (i.e. remove from clients view).
- [x] Add a "AutoLODHider" component to "hide" objects as well instead of rendering them (one `LODHideDistance` instead of three thresholds, by request).
- [x] I noticed in PbrMaterialBallDemo that in properties the LOD options are available, but in the components widget they are not.
- [x] Add team test (run server on team create host machine, everyone can join team test, when host stops server all disconnect / cancel connecting).
- [x] Add a team create chat if not already done
- [x] Test 16 person team test and improve where needed
- [x] BUG: portal does not render lights that travel through (same and maybe other) portals. The portal light demo has it.
- [x] Solve all the bugs I found separately (/run/media/declan/SECONDARY/Everything/Atomic-Game-Engine/bugs/).
- [x] Start a server `Script` added at runtime. Only the client role runs new scripts (`Runtime::RunNewScripts`), so a server script cloned or parented in while the game runs never starts; `StressScripts.luau` uses closures for this reason. Maybe just don't replicate server scripts altogether.
- [x] Completely fix NodeGraph UI element and functionality in full (Nodes + Ports + Connecting ports + Dragging around + Insertion + Viewing + Supported Node Visualisations (progress bars, state text, coloring the outline), etc). Really polish and ensure its functioning properly with all interactions.
- [x] Consider merging the avbd physics improvements or revisit it first and consider any improvements. Reconcile code since its from an outdated commit pre-refactor-changes. (Evaluated: AVBD 8x slower and weaker on mass ratio and impacts, not ported; current solver fixed instead.)
- [x] Revisit and consolidate the spatial querying system. It may need some upgrades and consolidation. Do this before raycasting (but keeping it in mind, as well as bbox-based searching). Also consider ECS-based algorithms around it for performance (i.e. gpu? vectorised? contiguous memory.).
- [x] Revisit and consolidate the raycasting system. It may need some upgrades and consolidation as its split and unperformant (needs better spatial querying algorithms). Also consider ECS-based algorithms around it for performance (i.e. gpu? vectorised? contiguous memory.).
- [x] Make light emitters also apply over volumes, clouds and particles, and make them cast shadows.
- [x] Review `InstanceIndex` and find a better way to map the values. This is a huge branching network in a hot path.
- [x] Review `DateTimeMember` as the `case` statements are constants with no meaning. Enumerate the values here.
- [x] Take the previous two statements and scan over the codebase by making tooling under mono.tools that can find similar issues, and then scan the identified areas for code quality improvements. Apply those code quality improvements. Also expand the `docs/CODE_QUALITY.md` and `docs/CODE_BAD_PRACTICES.md` with these items too.
- [x] Bring native cloth simulation to the engine from private plugin. Create lattices and a interface surrounding groups of lattices, adding ways to combine the edge of a lattice to another, edit properties like rigidity, elasticity, anchor points for cloth (i.e. they dont move from this location/attachment, they're stuck there), and a way to attach it to a mesh edge/vertex/etc so it follows it, etc, far easier.
- [x] Bring native soft-bodies to the engine from private plugin. Create meshes that act as soft bodies, creasing layers, soft layers that give way to objects, deforms the mesh, has physics colliders, maybe a "true position" and "deform position" preview modes where it shows a adornee of the mesh in its true location without soft-body deforming and then adornee of its soft-body deformed location.
- [x] Make new demos and move current for cloth simulation and the native soft-bodies from plugin.
- [x] Add an engine-level way to get the location of a vertex in a mesh in real-time (only track selected ones when it exists). Need a way to check if the mesh is still alive as well. Maybe something like MeshTracker (with settings to disable options like surface normal direction + color) -> TrackedVertex/TrackedTriangle -> State + Position + Surfance Normal (direction) + Color, etc. Also accounts for pbr items.
- [x] Build the raycast library up using what the plugin lacks (and what luau code ended up needing) as new luau library (functions). Both standalone math and other class items.
- [x] Build up the SurfacePoint in the engine as well, could fall under MeshTracker or another service.
- [x] Build up the Triangle library in the engine as well as part of this (closestBarycentric, closest). Both standalone math and MeshTracker/other class items.
- [x] Also build out splines and curves as data types.
- [x] Also build out inverse-kinematic and forward-kinematic library in luau as c++ bindings (math.invkin and math.fwdkin or whatever names)
- [x] Also build out ways to build bone graphs with IK/FK support on them (so they can be animated but also coded to work). Maybe a IKCustomBoneController and IKHierarchyBoneController with related functions to attach bones, define hierarchy (its .Parent and :GetChildren() to determine hierarchy via RootBone property, or custom by calling functions and defining the hierarchy that way, that is why its split into two so we can just use a different component to store data and use one computation location to handle both types), etc. Maybe worth exposing a way to have the engine automatically do whatever interpolation using ticking, or allow the user to tick themselves via code, and ways to pull the interpolation data of bones in both scenarios like :GetBoneInterpolations() which gives last frame + current frame interpolation values.
- [x] Native PNG for scripting and engine (buffer in for pixels, png bytes out) or (png bytes in, buffer out for pixels), To and From PNG/Buffer/Array(2D)/flat array with width/height params
- [x] Native Gltf for scripting and engine, same behavior above but whatever gltf needs
- [x] Build geometry nodes into the engine as well from the plugin. Basically points along the mesh that track where it is when it deforms, and can be used to help animate and whatnot by cloth simulation / soft-body manipulation via scripting or engine.

WORMHOLES TO CHECK (PORTALS AND REPLICATION BUT PORT FOR WORMHOLES):
- [x] Replication performance (docs/system-plans/replication.md): pose lane with per-client slots and baseline deltas, per-subtree interest invalidation, per-client publish cost.
- [x] Seamless portals (docs/system-plans/portals.md): fenced handoff, exactly-once input, and passing the product walk visual continuity and acceptance tests.
- [x] Fix high-FPS portal-crossing failures in `mono.client/tests/PortalWalk.cpp` (one all-black frame at 144 FPS, `adoptedClearSamples` gate failures); next step is producer and consumer readbacks at the failing pose.
- [x] Ribbons and billboards across a portal seam, using the path `CollectParticleBatches` uses for particles.

STUDIO:
- [x] Newly created ui instances on client-side do not show up in the user inteface (weather demo, appended a ImageButton under the frame / inner screengui and neither made it show up)
- [x] Build out the script editor and polish the workflow around it
- [x] Add preference options for external editors for the game - temporary two way sync in filesystem?
- [x] Scan over all components and check the properties actually apply to compute (i.e. fixed now but half of clouds properties did not actually do anything to the clouds).
- [x] Check what shaders should be applying too. Clouds, particle emitter (including physical), surface appearances, etc. Basically they change how the image is rendered (e.g. thermal can be applied to all these, also custom shaderscripts can as well).
- [x] Image Composer should work as an input in any location for any image inputs (small graph icon to make a composer graph). Maybe it'd be worth having the "identifier" for the image asset to be the id of the graph itself, then the graph itself is visible in the image composer dock widget as a saved graph?
- [x] Revamp the built-in node editor ui elements and properly build them out.
- [x] Device emulator for mobile, console, pc and vr.

FRAME GRAPH:
- [x] Rename "Frame Graph" to "CPU FrameGraph"
- [x] Create a new "GPU FrameGraph" and move all GPU work there.
- [x] In the "GPU FrameGraph", add toggles for `enabled` and `precise breakdown` timings for gpu compute showing each shader and how long they take in the overall pipeline.
- [x] Ensure the "GPU FrameGraph" is asynchronous and does not yield, just hold a buffer, add the timings, expand when needed, then cpu sync can pull that information and display it.
- [x] For GPU FrameGraph copy the timing system as well like what CPU has.
- [x] Also check CPU FrameGraph and GPU FrameGraph are `disabled` when the widgets are not open (i.e. they do not record). Reduces un-required compute.
- [x] Also, could we consider converting `Heap` to `CPU Heap` and `GPU Heap` as well? Save numbers and whatnot, but also let it run in live and have the `enabled` state control whether its recording or not, and `precise` for a more detailed breakdown instead of per-system if possible.
- [x] For the `heap` breakdowns, the precise timing can be what requires the dev build instead of release build, and then the coarser one can just be numerical recordings of the size of buffers and whatnot instead of precise memory stuff.

IMAGECOMPOSER:
- [x] PBR textures support subgraphs
- [x] Add small graph icon in textbox area on far right in SurfaceAppearance/Textures/Decals
- [x] Support rendering the static AND dynamic images
- [x] Support loading textures into the graph
- [x] Support calling other (saved) graphs into this graph (check for recursive)
- [x] Script image graphs from scratch: `NodeGraph.Graph.newImage`, `fromImageDocument`, `ToImageDocument`, `CommitTo` (docs/future-work/IMAGEGRAPH_SCRIPTING_PLAN.md)
- [x] Script outputs, named inputs, bindings and precision: `SetOutput`, `SetParameter`, `Bind`, `SetPrecision`
- [x] Script node catalogue: `NodeGraph.ImageKinds()`
- [x] Script typings for the new calls and `ImageGraph:ClearCache`, Luau and JS (`GraphDocument` stays reachable through the typed `Get/SetGraphDocument`)
- [x] Runtime graph chaining: a source reads `imagegraph-instance://key#output`, cycles refused
- [x] Script image runs: step a graph a node at a time, read progress and any node's image (`BeginImage`, `Step`, `Progress`, `ReadNode`)
- [x] `ClearCache()` on script graphs and ImageGraph instances
- [x] Composer import from and export to the selected ImageGraph

PLUGIN ENGINE INSTANCES (built-in, per-item engine features for what the character creator plugin computes through native kernels; plan each first):
- [x] Mesh cloth: a cloth instance over any EditableMesh or MeshPart (garments), not only grid lattices: per-vertex pin weights, anchoring to a skinned mesh's surface, body contact, tearing that drops faces, grabs.
- [x] In-place soft bodies: a SoftBody mode that deforms its Mesh's own EditableMesh (rest-space offsets under GPU skinning) instead of drawing a copy, so materials, vertex streams and tile textures stay; volume constraints optional for open meshes and whole bodies.
- [x] Soft tissue: shape-matched cluster jiggle on a skinned mesh (regions by vertex set or sphere), driven by its bones, as an instance.
- [x] Soft bones: swinging spring bone chains (stiffness, damping, gravity, limits) with dual-quaternion skinning, as a bone controller beside the IK controllers.
- [x] Skin detail painting: an instance or ImageGraph node that rasterises surface capsules (veins, wrinkles, moles, creases) into UDIM tiles from a mesh, replacing the script's `RasterKernels.Capsules` call.
- [x] Display geometry: a vertex-layout description (fields, sources, conversions) the engine packs into an EditableMesh itself, replacing per-field `MeshKernels.Interleave` calls.
- [x] Mesh raycasts and surface points: triangle trees owned by a mesh (rebuilt on revision) behind `MeshTracker`, so scripts stop building and holding `Triangle` trees.
- [x] Geometry nodes: the plugin's tube, lathe, cap, stitch, mirror, merge and subdivide graph nodes as built-in NodeGraph nodes over `GeometryService`.
- [x] Codecs: PNG and glTF reachable from content (an EditableImage or EditableMesh from bytes, and back) as well as from `Png` and `GltfService`.

DEMOS:
- [x] Remaster all the demos, prune non-required ones, make each demo meaningful and display many features at once for automated tests.
- [x] Four-world wormhole hub (WormholeHub.luau): four worlds, each with three gates into the other three that show them live, runnable as one client, four server hosts or four Studio worlds.

COMPONENTS:
- [x] Constraint classes (BallSocket, Hinge, Prismatic, Cylindrical, Rope, Spring) are never solved by physics, so solve them with all their properties or remove them.
- [x] Terrain is read by no runtime generator, so build the generator or remove the component.
- [x] replication::SnapshotBuffer is in use as a client Store resource, so its registration stays.
- [x] RigidBody.LinearDamping and AngularDamping are never read by physics, so apply them as drag.
- [x] Animator.RootMotion and RootMotionWeight never move the rig, so apply root motion scaled by the weight.
- [x] Humanoid.MaxHealth is only enforced by the script Health setter, so clamp every health write to it.
- [x] PlayerIdentity.DisplayName is read only by scripts, so show it on nameplates and in chat or remove it.
- [x] Button.Modal and Button.Selected are never read, so build modal routing and selection or remove them.
- [x] NodeCanvasNode.Enabled and the Bypass fields are never used at runtime, so make execution and paint use them or remove them.
- [x] GuiServiceState.MenuIsOpen is never written by the engine, so set it when the menu opens and closes.
- [x] VirtualFocusState.Index is written but never read, so use it as a focus restore fallback or remove it.
- [x] NpcBehaviour.MoveDirection duplicates Humanoid.MoveDirection without steering, so make it steer or remove it.
- [x] ProceduralSceneRegion.Scope, ArtifactDigest and Objects are never read back, so use them or make the component a tag.
- [x] GpuParticleField Layers, Seed, HalfExtent, VelocityResponse and SpawnSamples are ignored when linked to weather precipitation, so apply them there too.
- [x] AuthoredAffordance only drives Walkable, so build Climbable, Interactable, Cover and Id or remove them.
- [x] WeatherCompute VapourMixingRatio, TemperatureVariation, PressureVariation, Turbulence, Shear, Lift, FeatureCells and GrowthRate each have one read, so trace them to the shader and prove they change the output.

CHARACTER:
- [x] `PlayerModule` camera and controls in Luau (`CameraController`, `ControlModule`), with the C++ camera and input policy (`CameraMode`, `scene::CameraController`) deleted and the defaults installed on every new world. See [player scripts](docs/system-plans/characters/player-scripts.md).
- [x] Server-authoritative Luau movement (`CharacterController.Motor`) with client prediction replaying the same module, a real R6 capsule, `MoveCharacter` with `StepHeight`, slope limit and ground snap, and `AutoRotate`. See [runtime](docs/system-plans/characters/runtime.md#movecharacter) and [player scripts](docs/system-plans/characters/player-scripts.md#the-step-contract).
- [x] `CharacterIntent`, driver leases for players, bots, scripts and replay, and the `Players` roster with possession swaps. See [runtime](docs/system-plans/characters/runtime.md#character-intent).
- [x] Player-free character spawning, `CharacterService` and outfit presets. See [runtime](docs/system-plans/characters/runtime.md#spawning-outfits-and-characterservice).
- [x] Character state-machine policy: the `CharacterState` row and the Luau `States` module. See [runtime](docs/system-plans/characters/runtime.md#character-state).
- [x] G08: track markers, masks, additive layers, sync groups and the track API, plus Luau `AnimationGraph` and the default `Animate` controller. See [animation](docs/system-plans/characters/animation.md).
- [x] C02: simulation and animation LOD tiers. See [runtime](docs/system-plans/characters/runtime.md#simulation-lod) and [animation](docs/system-plans/characters/animation.md#animation-lod).
- [x] Stress demos: a crowd of a few hundred animated, skinned characters, and long joint and weld chains where the 4,096 joint cap degrades instead of faulting. See [runtime](docs/system-plans/characters/runtime.md#stress-demos).

STUDIO:
- [x] Create a new "GPU Traffic" frame graph that shows upload and download from GPU with markers stating WHICH pipelines or whatever are actually doing the uploading. This finds always-copying issues and will help nail down residency and reduce cpu-gpu synchronisations to only necessary locations, and helps keeps gpu locking clean.
- [x] Move the "frame graph", "heaps" and "profilers" from `View` dropdown to `Profilers` dropdown, located next to the `View` dropdown. Copy the dividers into `Dev`.
- [x] Move the `UI 1.00` `Text 1.00` `en` and `State` boxes to `UI` dropdown from the viewport screen.
- [x] Move the `Viewport` device selector dropdown into a new dropdown called `Emulation` in the topbar next to `Plugins`. Remove `Device` in the `View` dropdown as this replaces it.
- [x] Move the `Home`, `Model`, `Scripts`, `View` and `Plugins` into a separate row above where it current sits. These are `category` tabs which swap the buttons below them.
- [x] Remove the Frame Graph and Heap buttons from the View category tab.
- [x] The `View` category tab in topbar needs slightly more Y height as the scrollbar cuts it off. Always add that padding in all categories when scrollbar appears so it autofits there.
- [x] Move all buttons under `General` in the `View` dropdown, except Viewport buttons, and the `Render` buttons, and the `Engine` buttons, and the `Script` buttons, to a new dropdown called `Window` next to `View` in the topbar.
- [x] Move `Plugin Widgets` from under `UI` to `Plugins` dropdown.
- [x] Add scroll-wheel scrolling to the dock widget tabs so i can scroll through many of them.
- [x] Revisit and redesign / polish the `UI Authoring` widget. Confused how its used.
- [x] Create a list of hidden services in studio and add `ChangeHistoryService`, `GuiService` and `CharacterService` to them. Add a button in `View` dropdown that toggles making them visible called `View Hidden Services` with default false.
- [x] When im dragging ui elements around in studio, it lags behind a little. Make it snappy.
- [x] Improve the "command palette" like vscode/blender that lists all 'commands' like opening widgets, running game, wireframe toggle, etc.
- [x] Move `faces` dropdown select, `lock`, `align` and `facing` to the model tab from home tab. Rename `Facing` to `View Orientation`
- [x] Move `Insert Object` after all other buttons in `Home` tab.
- [x] Add a `Wireframe` and `Direction Gizmo` toggle button in `Model` tab far right as well.
- [x] Rename dropdown `Demo` to `Demos` and move out the `Create World From Demo` items under to under `Demos` instead (i want to remove the `Create World From Demo` and just have the demos listed there).
- [x] Add horizontal scrolling to the `Plugins` plugin list as the `What is it doing` cuts off. Change `Default Studio` plugin description to `Default Widgets`.
- [x] By default, have no default demo worlds. Make it an empty studio place with a baseplate of 512x1x512.
- [x] Make any defined dock widget automatically have a keybind registered. Make any topbar dropdown button automatically have one as well (not second-order dropdown ones, just dropdown buttons in the topbar).
- [x] Make keybind setting wait 1 second to register all held keys as the keybind itself. Its too instant (i can't set SHIFT+P as comamnd palette keybind). Also when i try it says `Shift+ModShift`, idk what ModShift is im only pressing left shift. Set `CTRL+SHIFT+F` as `Search-All-Replace-All` as default keybind.

ENGINE:
- [x] In components viewer for a selected object, add a hover over property and hover-over-component-name that views a description of the component set by code documentation. Default to `No Description Set`. Create a mono.tools tool to find all components that don't have them set. Add descriptions to them all and check studio shows them.
- [x] For each component in engine, add a `hidden` tag to those that users don't usually interact with, e.g. `ecs.InstanceClass`, `ecs.OutsideWorld`, `ecs.DirtyBits`, `gui.ResolvedStyle`, `studio.Selected` and `engine::scene::Unpresented`. Add a `View` button to toggle viewing these called `View Hidden Components`, default hidden.
  (Descriptions are `ecs::ComponentDoc` / `ecs::PropertyDoc` tables in code; `just component-descriptions` lists gaps and `components-check` now fails on any. 168 components hidden.)
- [x] Might be worth to make a `ecs.InsideWorld` and then adapt that to all systems that need it. This makes memory contiguous and filtering far easier to work with by having both `ecs.InsideWorld` and `ecs.OutsideWorld` (being Workspace).
  (Added as `scene.InsideWorld` beside `scene.OutsideWorld`. No walk switched: both are archetype filters so neither is cheaper, storage rows were already in their own archetypes, and `With<InsideWorld>` would drop bare rows and instances created since the last sync.)
- [x] Finish polishing the animation work and skinned meshes: markers at a clip's start fire, a replayed track fades in from zero, FadeTime is the whole fade's length, root motion blends by priority and mask and follows sync groups and ViewportFrames, IK refuses non-finite targets and handles zero-length bones; glTF skins keep the four heaviest of any number of influence sets, bind under non-joint parent nodes, degrade past 256 joints, and EditableMesh glTF round trips keep the skin.
- [x] Finish polishing the cloth physics: the `cloth-work`, `strands`, `lattice-modes` and `polish-gpu-deform` branches are merged into v0.26.2 (6a37f9d4d), with every cloth, strand, soft body and deformer property described.
- [x] [replication] replication: 'scene.SurfaceWetnessStrokes' is 900 bytes stored and cannot fit a delta message. (Authoriy.cpp:684)

PLUGINS:
- [x] Ensure the `Explorer/Properties plugin` is what adds the buttons to the `View` tab, the new `Windows` dropdown (previously in `View`), and auto-registers in the plugin-widgets dropdown. This way we know plugins can define these variety of buttons themselves.
  (Native plugin `atomic.explorer-properties`. Any plugin can do the same: `plugin:CreateToolbar(name, "atomic.default-studio/view")` joins a tab, `widget.WindowsMenuSection = "General"` adds a Windows row.)
- [x] Create a new plugin called `Collection Tags` that makes a CollectionService tags viewer with color customisation and such. Ask user for reference plugin.
  (Bundled Luau plugin `mono.studio/plugins/collection-tags`, modelled on the TagEditor rbxm. Tag settings live in `ServerStorage/TagList`. Each edit is one ChangeHistoryService recording, so Ctrl+Z in Studio takes it back as one step.)

TOOLS:
- [x] Create a tool to find overlapping build locations that cause re-compilation of same files over and over. There should be something of the sort existing, but I want a more "static analyser" that can do a quicker check as its really slow right now (requiring a full build).
  - `just build-overlap [trees...]` (`mono.tools/buildoverlap`): reads `ninja -t commands`, so it needs a configured tree, not a built one (about 2 s for all 7 trees). Lists sources compiled more than once inside a tree, and for each pair of trees how many sources share a ccache key and which flags keep the rest apart. First run: dev, ci, release and release-tests share almost nothing; release vs release-tests differ on 1119 vendor sources only by `-w`; luau-lsp compiles `AnalyzeCli.cpp` twice.

TESTS:
- [x] Prune unrequired tests from the codebase an merge groupable tests into more meaningful many-in-one verifications. Maybe categorise into "end-to-end" tests that test many features in a system at once instead of "unit" tests that test a specific part. We can have many overlapping tests as long as their goals are different (i.e. wormhole -> one end-to-end for checking travel through it, one end-to-end for traveling along the circumference but not in/entering, one end-to-end for sitting in the middle of the wormhole).
  - Unit suites stay one per header; end-to-end suites live in `<module>/tests/e2e/`, declare `TEST_TIER("e2e")` and run with `just test-e2e`. AGENTS.md says how to write both.
  - 10,470 cases down to 7,762 (`--list-tests` lines over every test binary). Every error path, untrusted-input bound and fixed-bug case is kept. Studio (1221 to 426) mostly folds cases into SECTIONs, so its checks all still run.
  - Over 30 e2e suites, among them the three wormhole goals (`render/tests/e2e/WormholeTravel.cpp`, `WormholeCircumference.cpp`, `WormholeMiddle.cpp`), physics drop-and-rest, character course and joint chain, script instance lifecycle, events and yields, tool scripts in the Backpack, studio team create, build a part and save and reload.
  - Bugs the merged suites found and fixed: weather state kept freed buffers after a pipeline was set again under the same name (crash), a LocalScript in StarterGear ran, moving inside Workspace fired DescendantRemoving and a second DescendantAdded on Workspace, a ChildRemoved handler could not read the removed child's Name, and the replication stress fixture's Script had no parent so it never ran.
- [x] Review tests for potentially flaky ones around physics and such. Epsilon / tolerable, more deterministic tests, less flaky, etc, tests.
  - Physics, collision, world, control, replication and net ran 3 times in random order and again pinned to 2 and to 1 CPU, slow cases included: physics gave identical results every run.
  - Fixed: suites that passed `Jobs::Start(0)` and so had no workers on a 1 CPU machine (one failed, one compared serial with serial), producer and consumer cases bounded by frames seen (hung over 60 s on 1 CPU), sleep and retry races in ecs and parallel, fixed-name temp folders shared by concurrent runs, exact float compares after simulation, and short real-time deadlines that are now hang guards.
  - Still on real time by design: core Clock, FrameGraph and Metrics lower bounds, child-process deadlines in testrunner and Process, the ang runner time limit, the 1 s wormhole sphere table check.
- [x] I want to reduce memory usage in the application. I also want to reduce the studio file where I can. See what we can do.
  - Server, 100k bodies: peak RSS 439 to 402 MB from one per-thread id buffer shared by the continuous pass's three walks. World membership tags whole tables in bulk and keeps a flat parent memo: its tag 63.8 MiB to 52 KiB, 100k heap blocks to 24.
  - Client and Studio: the engine heap is 12 to 35 MiB; most RSS is GPU driver code (NVIDIA shader compiler 96 MB, AMD's Vulkan LLVM 80 MB on hybrid machines). Open: lazy pipelines or a pipeline cache (about 85 MB less startup peak), `VK_LOADER_DRIVERS_SELECT` as a setting.
  - Shipped binaries with `--gc-sections`: studio 82.7 to 70.9 MB, client 69.8 to 60.5 MB, server 47.2 to 36.6 MB. Archives drop the second libSDL3 and the unused `.msl` shaders.
  - Saved images and meshes are zstd-packed (`-2:`, old `-1:` still loads): Bladeborne Menu 154 to 18 MB, Floor 0 180 to 32 MB, Floor 1 460 to 122 MB.
  - Open: `.tar.zst --long` archives (123 to 57 MB), quantized mesh floats in saves, MiniDebugInfo strip.

FINAL:
- [_] Playtest through demos and find bugs.
- [_] Fix found bugs.
- [_] Polish anything that looks like it needs polishing or changing.

### v0.27

PHYSICS:
- [_] P02 (contact policies & complete physical events)
- [_] P03 (complete fast-body collision and batched world queries)
- [_] R08 (real geometry ray queries and reference path tracing)
- [_] Physics expansion (docs/system-plans/physics-expansion.md)
- [_] Physics, spatial-cast and raycast to extreme (docs/system-plans/extreme-physics-streaming-spatial.md)
- [_] World / scene management (docs/system-plans/world-streaming.md)
- [_] Consider `Augmented Vertex Block Descent (AVBD) https://graphics.cs.utah.edu/research/projects/avbd/` as the physics runtime and then attach the other items on top or as part of it.
- [_] Cloth trampoline: bricks fired at a sheet held on all four sides (ClothBench's `trampoline` station, `polish.md` Test scenes) pass through it and the sheet overstretches (bench: up to 35 of 92 bricks through, largest link stretch 461%). Recreated as the hidden scene test `bricks fired at a trampoline from all sides never pass through it` (`mono.engine/deform/tests/ClothSystem.cpp`, tag `[.trampoline]`): XPBD 32 bricks through and 435% stretch, VBD 30 through and 1958%. Run it optimised with `cmake --build --preset release-tests --target test_deform` then `.cache/build/release-tests/tests/test_deform "[trampoline]"` (about 80 s). Done when no brick passes through untorn, the largest link stretch stays under 5% and the heap rests on the sheet, under both solvers; then unhide the test.
- [_] Torn cloth faces flip and throw particles: in ClothBench's net group (768 particles, 12 substeps, 4 iterations) faces flipped by tearing (facing at or below 0.5) reach far points through their prism in `ParticleSystem::CollideFaces`, the signed height goes negative, `gap = wanted - height * sign` grows huge and the push throws a corner particle (one seen at about 419k studs). Log face, step and gap when the gap passes a few studs to catch it in one run, then fix.
- [_] Joint scene replay mismatch: `just replay-check` on a `--record` of the JointChainStress scene does not match on replay, at HEAD before any joint changes too. Looks like replay of `--game` script recordings.
- [_] ClothBench table edge pass (864-particle group) costs about 5 ms a step: its links sit right at the reach limit, so the per-link reach skip never fires. Search several links at once, bit-identical.

WEATHER (docs/system-plans/weather-system.md):
- [_] Native tornado field source (analytical vortex publishing wind, pressure and condensation) so TornadoSim combines `CloudCompute`, `Volume`, `GpuParticleField` and `PhysicalParticleField` instead of its scripted `StormField`.
- [_] Size-aware hail melt in `mono.engine/weather/src/Consumers.cpp`; hail now melts out over warm columns.
- [_] Precipitation channel in the GPU field (`weather-field.glsl`) so particle consumers stop depending on the CPU sampler.
- [_] Storm dynamics: sounding, multi-layer wind profile, cloud deformation by shear and updrafts, storm cells, cold pools, fronts, rain evaporative cooling, hail growth and transport, water and energy accounting.
- [_] Engine dims ambient light from cloud cover automatically (today only scripts do it).
- [_] Run weather on Metal and run the NEON evaluation branch.

RENDER (docs/render-hooks.toml, planned cleanup):
- [_] Split `ViewRecording` into `ViewInput`, `PreparedView` and `RecordingState`.
- [_] One bounded surface frontier for mirrors and portals, then delete the recursive recorders.
- [_] Separate each main rendering system into subgraphs, then hook those subgraphs as a `composite` node then connect them together in the main rendering graph. This way users can modify each subsystem.
- [_] Review and polish the render graph. Should be super easy to edit and setup. I want far more configuration like changing the precision of each node (int8, int16, float8, float16, etc), further granularity of nodes that can share with each other, etc.

ENGINE:
- [_] Engine hooks (docs/system-plans/engine-hooks.md): one checked registry, family switches with test hooks compiled out of `release`, full render and physics pipeline coverage, benchmarks and tests ported off `src/` headers and `Metrics::Get`.
- [_] localization support
- [_] Plan a consolidation of services and functions to better-named locations (i.e. resolve what mesh-related functions go where - MeshTracker, MeshPart entities/components, PBR, etc)
- [_] Maybe move all the mathematical helper functions (i.e. standalone computations) under one math library like math.raycast.nearest, math.triangles.closestTo, etc. Also make/use particular data types for those functions as well in a expected format, like defining Triangle/Quad/Mesh, using  and expecting a certain layout with a optional validate function (IsBufferCompatible) etc.
- [_] Rebuild the task system around "resumable tasks" where if its waiting for data we can simply skip it until that data arrives and do other work that is not dependant on that.
- [_] Replication send ordering: with attribute deltas flowing (protocol 18), the server's general send-ordering work is about 10 ms of a StressScripts tick with 3 clients, against 0.6 to 0.9 ms of attribute work. Profile `Authority::Steady` and make ordering scale with changed rows.

DATA-GEN:
- [_] [data-gen](docs/system-plans/data-gen.md)

### v0.28

ENGINE:
- [_] Input actions, normalized devices, and a bounded `VirtualDeviceService`
  for custom controllers and external ingress. See the [input system
  plan](docs/system-plans/input-system.md) and [virtual device service
  plan](docs/system-plans/virtual-device-service.md).
- [_] expose automation tools (AutomationService) like mouse clicks and keyboard inputs to luau scripts (so we can create ai that plays for you)
- [_] breakpoint history list per-script (show each iteration of breakpoint, can see change overtime)
- [_] expand breakpoint system to also include profilers like the heap allocation and timed flamegraph, you can see bottlenecks per iteration then (e.g. we can setup a "total compute", "total memory alloc", "total memory release", etc)
- [_] Ability to "paint" locations with a "mask" which are tagged like collection service tags that allow us to generate off that surface. e.g. we paint an area red, mark as "Vegetation", then we can generate grass and flowers from it using noise maps for temperature to decide the type of vegetation and color mixing of grass/moss.
- [_] Full procedural vegetation generator.

RENDERING:
- [_] 2D Particle Emitters (no physics ones)
- [_] R3 (material graphs, instances and permutation control)
- [_] R4 (projected decals and mesh-particle effect authoring)
- [_] C03 (Reusable graph assets, versioning, and live replacement)
- [_] more imagegraph implementation work (2D images, 3D mesh projection - textures/editable-image)
- [_] idea: for the LOD system, could we make support for the imagegraph with rescaled and resampled images (like normal, roughness, color, etc) maps as part of the LOD? this way far away we simplify textures used and reduce memory pressure (stream lower quality from cpu to gpu in update polls with prediction).
- [_] `New Terrain improvements are now in Early Access. Signed Distance Fields for smoother terrain, Virtual Texturing for sharper materials at far distances, and Projected Decals that follow terrain's every curve.` This Roblox update could be a really nice feature which can be used in more complex demos.
- [_] Build towards real-time raytracing features. Reduce precision on further objects or simplify their renderer down so it at least looks good. Look at farcry island? forgot what demo it was but a very luscious green island with render distance in hundreds of kilometers and you can see all the trees and all on the island.
- [_] Was thinking how we can make the render graph more convenient and conventional. Need ways to mark recursivity in renders (e.g. portals, mirrors, etc), and showing them in graph and making them editable - i.e. modular.
- [_] R5 (HLOD, imposters & foliage authoring)
- [_] add two render graph nodes for: `path tracing` and `ray tracing` as built-in extras with mixed scales (upsampling? dlss support? amd one? etc.) and add presets to use them.
- [_] godot's render graphs (design-wise, separate into layers)
- [_] 2D & PSEUDO & ORTHOG & 3D view graph modes (also allow for orthogonal views/projections)
- [_] could we try some minecraft shaders / pbr texture packs as test items? maybe upload to my cdn and then load it and ill check if it works

### v0.29

\[POLISH / REVISIT / PLAN\] THEN IMPLEMENT:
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
- [_] Physics stress rewrites (docs/system-plans/physics-performance.md): contact setup that writes the SIMD lane layout directly so the wide solver sweep pays off (rejected attempt saved in that doc's table), and a dynamic grid with stable proxy slots and single-proxy insert and remove so only bodies that change cells move.

### v0.30

ENGINE:
- [_] docs/system-plans/prefab-package-system.md
- [_] docs/system-plans/procedural-generation.md
- [_] docs/system-plans/vfx-system.md
- [_] ability to change the "worlds gravity" for an entity. i.e. roblox gravity controller module but native and rotates character and whatnot. 'gravity controller' of sorts.

DEMO:
- [_] Was thinking of making a "foilage" and "forest" test world based on `[Chlorophyll Engine] 10M Trees - 15km² Test` video.
- [_] Was thinking for the `Screen Space Shadows and Micro Shadows test in the forest demo` and level-of-detail shadow system and adding it to the forest demo and engine as a whole too.
- [_] Also `Custom Engine Forest Showcase [uR5EvBWxN14].webm` is another great demo.
- [_] Building upon every demo idea listed above, I want to make a demo that generates realistic survival configurable islands with 7 days to die modular generation but super high quality realism. Trees, plants, grass, bushes, water, etc. They will all be polished. GPU driven interactable and non-interactable vegetation, seed-based, full gpu resident, bush trails (when things move through bushes leave trail), wind shaking in bushes and trees and whatnot, sunlight casting shadows in trees, water and foam on water, sun reflection in water, different sounds around those, smoothly mixing terrain/ground (seed-based, gpu mixing), etc.

### v0.32

ENGINE:
- [_] docs/system-plans/audio-system.md
- [_] full audio DAW (digital audio workbench) system (nodes) - NEEDS A PLAN (if audio-system.md doesnt have it)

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
* space engineers asteroids + planets full demo (`docs/FULL-PLANET-DEMO.md`)
* huge medieval battle full ai war, ai magic battle with tons of particles and explosions and whatnot
* ai village with daily tasks, occupations, relationships, and things like that (dwarf fortress style - personality, occupation, etc).
* floating islands with village houses on them with bridges connecting them together, floating above clouds, minecraft-like

### v0.34

ENGINE:
- [_] W04 (Parties, matchmaking, and cross-server travel). docs/system-plans/session-and-social.md
- [_] U01 (Project-owned gameplay actions and device profiles)
- [_] U04 (Camera rigs, sequences, and cinematic authoring) docs/system-plans/camera-and-cinematics.md
- [_] docs/MOBILE.md implementation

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
