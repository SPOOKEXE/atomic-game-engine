# Instances and components

This page gives the way the Roblox-style instance tree sits on an entity component store.

## One storage, two readings

| You see | The engine holds |
|---|---|
| Instance | An entity |
| Class | A set of components and a row of default values |
| Property | A conversion to and from fields of those components |
| `:IsA()` | A test that the base class set is inside this set |
| `Instance.new`, `:Clone()` | A copy of component rows |

There is no second object for an instance. Systems in C++ iterate the same rows that scripts write.

```text
  script:  part.Size = Vector3.new(4, 1, 2)
              |  property conversion
  store:   entity 812  [Transform] [Bounds] [Visual] [Hierarchy] ...
              ^
  systems: physics, replication, draw collection
```

## The tree

- `Parent`, `GetChildren` and the other tree methods work as you expect.
- The tree is not a transform hierarchy. The `CFrame` of a part is in world space.
  A new parent does not move the part.
- Children keep insertion order, so two runs give the same order.
- Services such as `Workspace`, `Lighting` and `ReplicatedStorage` are instances in the tree.
  Use `game:GetService`.

## Classes and properties

- The class table is one per process. A class means the same thing in every world.
- A property converts. The storage does not change shape for it.
- One declaration feeds scripts in both languages, the save file and the type definitions.
- A script cannot reach data that C++ cannot reach.

The component list with sizes and wire forms is generated in
[ECS_COMPONENTS.md](../engine/ECS_COMPONENTS.md).

## Script access to components

A script can declare its own component and put it on an instance. It is a real ECS component.

```luau
World:DefineComponent("game.Health", {
	Current = "number",
	Max = "number",
})
World:SetComponentTags("game.Health", { "replicated" })

local part = Instance.new("Part")
part.Parent = workspace
part:SetComponent("game.Health", { Current = 80, Max = 100 })
```

| Call | Use |
|---|---|
| `World:DefineComponent` | Declare a name and its fields |
| `Instance:SetComponent`, `Instance:GetComponent` | Write and read a value |
| `Instance:HasComponent`, `Instance:RemoveComponent` | Test and remove |
| `World:Query`, `World:ForEach` | Visit every entity that has the components |

A client cannot create a new definition. It can declare one that is the same as the server's.
See [SCRIPT_COMPONENTS.md](../engine/SCRIPT_COMPONENTS.md).

## Attributes and tags

| | Attributes | Tags | Components |
|---|---|---|---|
| Shape | Name and value, per instance | A name with no value | Fixed typed fields |
| Calls | `SetAttribute`, `GetAttribute` | `AddTag`, `HasTag`, `CollectionService` | `SetComponent` |
| Stored as | A per-world table | A bit mask on the instance | A column |
| Use for | Occasional values | Groups | Data that you read in loops |

- An instance with no attributes pays nothing for them.
- An attribute cannot hold an instance reference.
- Any instance can have tags. A world has at most 32 tag names, and the engine refuses the next one.

## Replication

The server is authoritative. A client holds a replica. What a client wants goes up as input or
through remotes, and comes back as state.

| What | Who receives it |
|---|---|
| Engine components in the default table | Clients, by interest |
| Script components tagged `replicated` | Every client. The server writes |
| `ServerStorage`, `ServerScriptService` | The server only |
| Everything under a `Player` | That player only |

The default table is in
[`Defaults.cpp`](../../mono.engine/replication/src/Defaults.cpp).
See [atomic-multiplayer](../../skills/atomic-multiplayer/SKILL.md) and
[SCRIPT_REMOTE_EVENTS.md](../engine/SCRIPT_REMOTE_EVENTS.md).

## Saves

- Saves and wire formats identify classes and components by name.
- Every script component goes into saves and join snapshots, with its definition.

## Worlds in a universe

A universe owns worlds. Each world has its own store, its own instance tree and its own tick.

- A world never holds a pointer or handle into another world.
- Worlds talk through buses. A reply comes on a later tick.
  See `MessagingService` and `CrossWorldService`.
- A world can be `Active`, `Idle` (ticks slowly) or suspended. A world that faults stops alone.
- Worlds can run in parallel on threads, or on other server processes.
- Script names cross as names and values as copies. An instance handle does not cross,
  except in remotes between a server and its replica.

See [atomic-worlds-streaming](../../skills/atomic-worlds-streaming/SKILL.md),
[SPLIT_WORLDS.md](../engine/SPLIT_WORLDS.md) and [frame-and-tick.md](frame-and-tick.md).
