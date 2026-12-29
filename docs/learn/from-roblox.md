# Coming from Roblox

This page lists what is the same as Roblox, what differs, what is missing and what is new.

The truth about names is `mono.engine/script/bindings/api-dump.json`. If a name is not there,
it does not exist here. The [scripting skill](../../skills/atomic-scripting/SKILL.md) shows how to
search it.

## What is the same

| Topic | Here |
|---|---|
| Tree | `game`, `workspace`, `game:GetService`, `Instance.new`, `Parent` |
| Scripts | `Script`, `LocalScript`, `ModuleScript`, `require` |
| Containers | `ReplicatedStorage`, `ServerStorage`, `ServerScriptService`, `StarterGui`, `StarterPack`, `StarterPlayer` |
| Values | `Vector3`, `CFrame`, `Color3`, `UDim2`, `Enum`, attributes, `CollectionService` tags |
| Scheduling | `task.wait`, `task.spawn`, `task.delay`, `Debris`, `TweenService` |
| Players | `Players`, `Player`, `Team`, `Humanoid`, `Tool`, `SpawnLocation` |
| Network | `RemoteEvent`, `RemoteFunction`, `SetNetworkOwner` |
| Interface | `ScreenGui`, `SurfaceGui`, `BillboardGui`, `Frame`, `ScrollingFrame`, `UIListLayout` |

## What is different

| Topic | Roblox habit | Here |
|---|---|---|
| Units | Studs | Metres, kilograms. `Workspace.Gravity` is in m/s². |
| Frame events | `Stepped`, `PreSimulation`, `PostSimulation` | Not there. Use `RunService.Heartbeat`, and `RenderStepped` on a client. |
| `wait`, `spawn`, `delay` | Old but work | They raise an error. Use `task.*`. |
| `WaitForChild` | Timeout optional | Timeout required. |
| `Script.RunContext` | Exists | Does not exist. The container decides where a script runs. |
| Saved data | `GetDataStore` | One store: `DataStoreService:GetAsync`, `SetAsync`, `RemoveAsync`. Calls return `(value, status, version)`. |
| Memory store | Queues, sorted maps | `GetAsync`, `SetAsync`, `UpdateAsync`, `RemoveAsync` only. |
| Remotes | Reliable and unreliable | Reliable and ordered only. |
| Writes on a client | Local only | A write to a replicated instance raises. What a client creates is its own. |
| Part weight | From size and material | 1 kg at any size, unless `CustomPhysicalProperties` is on. |
| Chat | `TextChatService` | `ChatService`, `ChatChannel`, `ChatMember`. |
| `math.random` | Random seed | Seeded from the world name and creation time. |
| Loops | Time limit | A step budget for each beat. Yield in long loops. |
| Portals | None built in | `Wormhole` pairs are the portal. |

Server scripts reach HTTP and WebSocket targets only when the person who runs the server allows
them. See [SCRIPT_HTTP.md](../engine/SCRIPT_HTTP.md) and
[SCRIPT_WEBSOCKETS.md](../engine/SCRIPT_WEBSOCKETS.md).

## What is missing

| Roblox feature | What to use here |
|---|---|
| `UnreliableRemoteEvent` | A server-moved anchored part, for values that may skip a step. See [remote events](../engine/SCRIPT_REMOTE_EVENTS.md). |
| `PathfindingService` | Nothing. Pathfinding is not built. |
| `MarketplaceService`, `BadgeService` | Nothing. |
| `Actor` and parallel Luau | `World:ForEachParallel` for read-only work. |
| CSG (`UnionAsync`, `SubtractAsync`) | `EditableMesh`. |
| `ProximityPrompt` | `AffordanceService`, plus your own prompt. |
| `ClickDetector` | Input plus `Workspace:Raycast`. |
| `TextService` | `TextBounds` and `TextFits`. |
| `Explosion`, `Fire`, `Smoke` | `ParticleEmitter`, `VisualEffect`, `ApplyImpulse`. |
| `BodyVelocity`, `LinearVelocity`, `AlignPosition` | `SetLinearVelocity`, `SetAppliedForce`, or a constraint. |
| `SurfaceAppearance` | `Material` with PBR maps. |
| `HumanoidDescription`, `VehicleSeat` | Nothing. `Seat` and the `DrivingRange` demo show driving. |

## What is new

| Feature | Names | Read |
|---|---|---|
| Many worlds in one game | `CrossWorldService` | [worlds](../../skills/atomic-worlds-streaming/SKILL.md) |
| Self-hosted servers | `server --game FILE --listen PORT` | [networking](networking.md) |
| One world over several processes | `--split-world` | [SPLIT_WORLDS.md](../engine/SPLIT_WORLDS.md) |
| JavaScript and TypeScript | `.js` and `.ts` scripts | [scripting](../../skills/atomic-scripting/SKILL.md) |
| Your own ECS components | `World:DefineComponent` | [SCRIPT_COMPONENTS.md](../engine/SCRIPT_COMPONENTS.md) |
| Cleanup scopes | `Scope.new` | [scripting](../../skills/atomic-scripting/SKILL.md) |
| Node graphs and compute | `NodeGraphService`, `ComputeService` | [compute](../../skills/atomic-compute-procedural/SKILL.md) |
| Own render pipelines | `RenderPipelineService` | [rendering](../../skills/atomic-rendering/SKILL.md) |
| Water and cloth | `WaterBody`, `ClothLattice` | [water](../engine/WATER.md), [cloth](../../skills/atomic-cloth-soft-bodies/SKILL.md) |
| Scripted play tests | `AutomationService` | [AUTOMATION.md](../engine/AUTOMATION.md) |

## Bring your work over

- Studio: `File`, then `Import Roblox Place...`. It reads `.rbxl`, `.rbxlx`, `.rbxm` and `.rbxmx`.
- Rojo: `studio --rojo PATH` syncs a project. It never writes to it.
- After an import, search `api-dump.json` for each name your scripts use.
- Run `just scriptcheck FOLDER` to find type and name errors.
- Check sizes. Code that assumes studs needs new numbers in metres.
