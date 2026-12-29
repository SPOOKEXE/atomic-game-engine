---
name: atomic-scripting
description: Luau and JavaScript/TypeScript scripting in the Atomic engine - where scripts run, require, tasks, events, attributes, ECS components, clocks, debugging, API lookup. Use when writing or debugging game code or looking up a class or member.
---

# Scripting

A script runs in a sandboxed VM per runtime, against one world. An instance is an ECS entity and
a property is a view of its components. Luau and JavaScript/TypeScript see the same API.

## Look anything up

`mono.engine/script/bindings/api-dump.json` is every class, member, enum, service and global.
`engine.d.luau` beside it has the types and comments. Never guess a member from Roblox memory.

```sh
B=mono.engine/script/bindings
jq '.classes[]|select(.name=="Sound")' $B/api-dump.json       # own members; follow .superclass
jq '.enums[]|select(.name=="EasingStyle")' $B/api-dump.json   # enum items
jq '.services[],.globals[],.datatypes[]|select(.name=="Debris")' $B/api-dump.json
grep -n -A12 "declare extern type RunService" $B/engine.d.luau # signatures and comments
.cache/build/dev/tools/scriptcheck FILE_OR_FOLDER             # strict type check, runs nothing
.cache/build/dev/client/client --script FILE --headless --frames 120 --max-fps 60
```

`scriptcheck` exit codes: 0 clean, 1 diagnostics, 2 bad arguments. `--serve` is a language server.
It follows relative requires and `require(script.Parent.X)`; other forms are `any`.

## Capabilities

### Where code runs

| You want | Use | Facts |
|---|---|---|
| Server code | `Script` under `Workspace`, `ServerScriptService` or a `Backpack` | `Script.RunContext` does not exist. |
| Client code | `LocalScript` under the local player (`PlayerScripts`, `PlayerGui`, `Backpack`), its character, or `ReplicatedFirst` | A `LocalScript` in `Workspace` runs nowhere, also in single player. |
| Copy scripts to each player | `StarterPlayer`, `StarterPlayerScripts`, `StarterCharacterScripts`, `StarterPack`, `StarterGui` | Storage: contents run after they are copied. |
| Code before the tree arrives | `ReplicatedFirst` | The only thing a joining client runs until the join is complete. |
| Shared or server-only storage | `ReplicatedStorage`, `ServerStorage` | Neither runs scripts. `ServerStorage` never reaches a client. |
| Shared code | `ModuleScript` with `require(module)` | Runs once per runtime, returns exactly one value. |
| Path require | `require("./x")`, `"../x"`, `"@self/x"` | Walks instances, not disk files. `.luau`, `.lua`, `.js` on a part are ignored. |
| Script base and own instance | `LuaSourceContainer`, `script` | `script.Parent` says where a copy landed. |
| Both halves from one file pair | `X.luau` and `X.client.luau` (or `.js`) | With `--script`, the client half is put in `StarterPlayerScripts`. |

Scripts are picked up again when parents, classes or names change: move one into a running
container and it starts, move it out and it stops with its connections.

### Tree, data and events

| You want | Use | Facts |
|---|---|---|
| The tree | `game` (a `DataModel`), `workspace`, `game:GetService`, `Instance` | `Service` is the base class of services. |
| Group instances | `Folder`, `Configuration` | No members of their own. |
| A value in the tree | `StringValue`, `BoolValue`, `IntValue`, `NumberValue`, `CFrameValue`, `Color3Value`, `Vector3Value`, `RayValue`, `ObjectValue` | All are `ValueBase` with `Value`. `Changed` passes the property name, not the value. |
| Data on any instance | `SetAttribute`, `GetAttribute`, `GetAttributeChangedSignal` | Boolean, number, string, `Vector2/3`, `CFrame`, `Color3`, `UDim/2`, `Rect`, ranges, sequences, `EnumItem`. No instances or tables. `nil` removes. |
| Label and find things | `AddTag`, `HasTag`, `CollectionService:GetTagged` | Added and removed signals fire on entering or leaving the tree. Lists are in a stable order. |
| Signals between scripts | `BindableEvent` (`Fire`, `Event`), `BindableFunction` (`Invoke`, `OnInvoke`) | Same runtime side only. Across the network see `atomic-multiplayer`. |
| A connection | `RBXScriptConnection` | Members are `Connected` and `Disconnect` only. |
| Read-only constants | `Enum` | `Enum.X.Name` items. An enum argument does not take a number. |

### Time, scheduling and cleanup

| You want | Use | Facts |
|---|---|---|
| Wait, start, queue, cancel | `task.wait`, `task.spawn`, `task.defer`, `task.delay`, `task.cancel` | Seconds round up to whole ticks, at least one. |
| Every tick | `RunService.Heartbeat` | There is no `Stepped`, `PreSimulation` or `PostSimulation`. |
| Every drawn frame (client) | `RunService.RenderStepped`, `BindToRenderStep(name, priority, fn)` | Binds run lowest priority first, then the signal. Never fire on a server. |
| Which side am I | `RunService:IsServer`, `IsClient`, `IsStudio`, `IsReplica` | `IsReplica` (not in Roblox) says the world's rows belong to another. Guard writes with it. |
| Destroy later | `Debris:AddItem(instance, seconds)` | Counted in ticks like `task.wait`. |
| End a feature at once | `Scope.new()`, `Add`, `AddBulk`, `Remove`, `Clean`, `Destroy` | Takes functions, threads and objects with `Destroy`, `Disconnect` or `Cancel`. Newest first. |
| Simulated time | `time`, `elapsedTime`, `tick` | `time()` is world seconds. `tick()` is the tick number, not Unix time. |
| Real dates | `os.time`, `DateTime`, `workspace:GetServerTimeNow`, `os.clock` | Anchored at world creation plus simulated time. Client values follow the server's. |

Each beat runs: deliveries, tweens, debris, input, `Changed` signals, tree signals, due tasks,
then `Heartbeat`. See [SCRIPT_TIME.md](../../docs/engine/SCRIPT_TIME.md) for the clocks.

### ECS and bulk work

| You want | Use | Facts |
|---|---|---|
| Your own component | `World:DefineComponent`, `SetComponentTags` (an `EngineWorld`) | `replicated` shares it with clients. All are saved. Limits: 256 fields, 65536 bytes per string. |
| Component on one instance | `SetComponent`, `GetComponent`, `HasComponent`, `RemoveComponent` | Works for engine components through their scriptable properties. |
| Name an engine component | `EngineComponents.Visual` | Short name to `"scene.Visual"`. Hierarchy and class components are refused. |
| Query many | `World:Query`, `QueryFiltered`, `Count`, `ForEach`, `ForEachParallel`, `CreateEntity` | `ForEachParallel` refuses every write. An undeclared name is an error. |
| NPC work spread over ticks | `UpdateCadenceService` | `Configure`, `BeginUpdate`, then commit perception or behaviour. |
| Native code | `--!native` on a script, `@native` on a function | Not used on a client that joined a server, or where a breakpoint or profiler works. Same answers as bytecode. |

See [SCRIPT_COMPONENTS.md](../../docs/engine/SCRIPT_COMPONENTS.md).

### Debugging and client menu

| You want | Use | Facts |
|---|---|---|
| Print | `print`, `warn` | A Luau error names path, side and line. |
| Stack as a value | `debug.traceback` gives a `Traceback`; `traceback.insert` joins two; `debug.addlabel` | Reads as text in strings, but `type` is userdata. [SCRIPT_TRACEBACKS.md](../../docs/engine/SCRIPT_TRACEBACKS.md) |
| Stack fields, flame labels | `debug.info`, `debug.profilebegin`, `debug.profileend` | Profile labels show in captures and breakpoint graphs. |
| Capture or time a line | `BreakpointService` (Studio plugins, Luau only) | Never pauses. Studio gutter does the same. [BREAKPOINTS.md](../../docs/engine/BREAKPOINTS.md) |
| Add an ESC menu row | `SettingsService:SetMenuAction` (type `SettingsServiceType`) | Client scripts only, at most 12. |
| Type check | [SCRIPTCHECK.md](../../docs/engine/SCRIPTCHECK.md) | Strict mode against `engine.d.luau`. |

## Rules that catch mistakes

- `wait`, `spawn` and `delay` exist only to raise an error. Use `task.*`.
- `WaitForChild(name, timeout)` needs the timeout. The unbounded form raises.
- `Scope:Add(connection)` raises `has no member 'Destroy'` when cleaned (Luau). Add a function
  that disconnects.
- Property signals arrive on the next `Heartbeat`, not inside the assignment. A write made in a
  script's first run, before any tick, was not signalled.
- A client may not write a replica: the write raises. A `Script` and its whole subtree stay on
  the server, so put client modules in `ReplicatedStorage`, never under a `Script`.
- A require cycle raises. A module that yields makes every requirer wait.
- There is a step budget per beat (not a time limit), so a long loop errors. Spread it with `task.wait()`.
- `math.random` is seeded from the world's name and creation time. `Random.new()` with no seed is
  always seed 0.
- Two reads of `os.clock()` in one tick only order events. Measure across ticks.
- No `os` beyond `time`, `date`, `clock`, `difftime`. No machine clock during a run, so replays match.

## JavaScript and TypeScript

- Signals use `.Connect(fn)` and methods use `.` calls. A miss is `null`. `Vector3.new(...)`, not `new`.
- `print`, not `console.log`. `Math` is the language's, `math` is the engine's.
- `.ts` is transpiled first; error lines map back to the source.
- Promise jobs run where the engine drains them, at most 100000 per drain. No `BigInt`.
- `debug.traceback` takes message and level only. No breakpoints or `BreakpointService`.

## Examples

- [Containers.luau](examples/Containers.luau): which containers run a script, tags, attributes, a value object, a bindable.
- [Phases.luau](examples/Phases.luau): task order, tick rounding, `Scope` cleanup, clocks.
- [Components.luau](examples/Components.luau): own and engine components with `World:ForEach`.
- [Counter.js](examples/Counter.js) with [Counter.client.js](examples/Counter.client.js): the same ideas in JavaScript, server and client.

## Read next

- Demos: `StressScripts` (5000 cloned server scripts), `BufferCompute` (`.js` beside `.luau`).
- Source: `mono.engine/script` (surface and services), `mono.engine/scriptluau`, `mono.engine/scriptjs`,
  `mono.engine/scripthost` (picks the VM by language). Read the `AGENTS.md` of each before changing them.
- Skills: `atomic-math`, `atomic-multiplayer` (remotes, HTTP, data stores), `atomic-studio-plugins`.
