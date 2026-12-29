# Introduction

This page says what the Atomic engine is, what you can make with it and where it runs.

## What it is

Atomic is a 3D game engine. You write games as scripts over a tree of instances, as on Roblox.
Under the script API is a C++ engine with an entity component system (ECS): an instance is an
entity, and a property is a view of its components.

- The same script API runs in the client, the headless server and Studio.
- The server owns the world. Clients hold copies. See [Servers, clients and replication](networking.md).
- A game can have many worlds. See [the worlds skill](../../skills/atomic-worlds-streaming/SKILL.md).
- The licence is in [LICENSE](../../LICENSE). Some platform distributors must pay a fee.

## What you can make

| Area | Main classes and services | Read |
|---|---|---|
| Scripting | `Script`, `LocalScript`, `ModuleScript`, `RunService`, `CollectionService`, `World` | [atomic-scripting](../../skills/atomic-scripting/SKILL.md) |
| Math | `Vector3`, `CFrame`, `Random`, `Spline`, `TweenService` | [atomic-math](../../skills/atomic-math/SKILL.md) |
| Parts, meshes, materials | `Part`, `MeshPart`, `EditableMesh`, `EditableImage`, `MaterialGraph`, `ProjectedDecal` | [atomic-parts-meshes-materials](../../skills/atomic-parts-meshes-materials/SKILL.md) |
| Physics | `PhysicsService`, `Workspace:Raycast`, `HingeConstraint`, `SpringConstraint` | [atomic-physics](../../skills/atomic-physics/SKILL.md) |
| Characters and animation | `Humanoid`, `Animator`, `Tool`, `MotionMatcher`, `CharacterService` | [atomic-characters-animation](../../skills/atomic-characters-animation/SKILL.md) |
| Input | `UserInputService`, `ContextActionService`, `InputActionService`, `VirtualDeviceService` | [atomic-input-devices](../../skills/atomic-input-devices/SKILL.md) |
| Interface | `ScreenGui`, `Frame`, `TextLabel`, `BillboardGui`, `LocalizationService` | [atomic-ui](../../skills/atomic-ui/SKILL.md) |
| Sound and video | `Sound`, `SoundGroup`, `SoundService`, `VideoFrame` | [atomic-audio-video](../../skills/atomic-audio-video/SKILL.md) |
| Rendering | `Camera`, `Lighting`, `RenderPipelineService`, `RenderPass` | [atomic-rendering](../../skills/atomic-rendering/SKILL.md) |
| Weather and sky | `Atmosphere`, `CloudCompute`, `WeatherCompute`, `WeatherVortex`, `AuroraEffect` | [atomic-weather-sky](../../skills/atomic-weather-sky/SKILL.md) |
| Terrain and water | `Terrain`, `TerrainLayer`, `WaterBody`, `Buoyancy` | [atomic-terrain-water](../../skills/atomic-terrain-water/SKILL.md) |
| Vegetation and scatter | `VegetationService`, `MaskService`, `ScatterService`, `FoliageField` | [atomic-vegetation-scatter](../../skills/atomic-vegetation-scatter/SKILL.md) |
| Effects | `ParticleEmitter`, `VisualEffect`, `Beam`, `Trail` | [atomic-effects](../../skills/atomic-effects/SKILL.md) |
| Cloth and soft bodies | `ClothLattice`, `ClothStrand`, `SoftBody`, `MeshSoftBody` | [atomic-cloth-soft-bodies](../../skills/atomic-cloth-soft-bodies/SKILL.md) |
| Multiplayer | `RemoteEvent`, `Players`, `TeleportService`, `DataStoreService`, `HttpService` | [atomic-multiplayer](../../skills/atomic-multiplayer/SKILL.md) |
| Worlds and streaming | `Wormhole`, `CrossWorldService`, `WorldStreamingService` | [atomic-worlds-streaming](../../skills/atomic-worlds-streaming/SKILL.md) |
| Compute and procedural | `ComputeService`, `ProceduralService`, `NodeGraphService`, `ImageGraph` | [atomic-compute-procedural](../../skills/atomic-compute-procedural/SKILL.md) |
| Studio and plugins | `PluginGuiService`, `ChangeHistoryService`, `Selection`, `BreakpointService` | [atomic-studio-plugins](../../skills/atomic-studio-plugins/SKILL.md) |
| Content | Import, cook, publish and deliver assets | [atomic-assets-pipeline](../../skills/atomic-assets-pipeline/SKILL.md) |
| Engine C++ | Modules, the entity store, jobs | [atomic-cpp-engine](../../skills/atomic-cpp-engine/SKILL.md) |

## The programs

| Program | What it does | Start it with |
|---|---|---|
| Client | Plays a script, a game file or a server | `just run` |
| Studio | Edits worlds and runs playtests | `just edit` |
| Server | Hosts a game with no window | `just host` |
| CDN | Serves content to clients | `just serve` |
| Launcher | A front end for the other programs | `just launch` |
| Installer | Installs chosen parts from the releases | `mono.installer` |

[RUNNING.md](../../RUNNING.md) lists every command and option.

## Script languages

| Language | Notes |
|---|---|
| Luau | The main language. `scriptcheck` checks types in strict mode. |
| JavaScript and TypeScript | Sees the same API. TypeScript is transpiled first. There are no breakpoints. |

The API list is `mono.engine/script/bindings/api-dump.json`. A name that is not there does not exist.

## Platforms

| Platform | State |
|---|---|
| Linux x86_64 | The development platform. Built with GCC. A build failure fails a release. |
| Windows x86_64 | Releases build it with MSVC. CI compiles it but does not run a client on it. |
| macOS arm64 | Releases build it with Apple clang. CI compiles it but does not run a client on it. |
| Windows from Linux | The `windows-cross` preset. Not the supported path. |
| Browser | Early. The `browser` preset builds the client as WebAssembly for desktop Chrome or Edge. |

There is no build preset for Android or iOS. VR has no XR runtime: only the Studio device
emulator supplies a headset. More detail is in [RELEASING.md](../RELEASING.md#platform-status) and
[the browser client section](../../RUNNING.md#the-browser-client).

## Where to go next

- [Your first game](first-game.md): from a clone to a small game.
- [Coming from Roblox](from-roblox.md): what is the same and what is not.
- [What is new](whats-new.md): the v0.28 features.
- [Demo list](../DEMOS.md): every built-in demo and what it shows.
- [The feature map](../../skills/atomic-engine/SKILL.md): one skill for each area.
