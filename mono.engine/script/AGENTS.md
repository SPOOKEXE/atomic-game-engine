# script - module invariants

L9, shared. What a script may name, said without naming a VM. Above `scene` and
`gui`, whose classes and properties are a script's vocabulary. Below anything that
presents.

## No VM in this module

| Module | L | Holds |
|---|---|---|
| `script` | 9 | the surface, the services, the ordering rules |
| `scriptluau` | 10 | every `lua_State *` |
| `scriptjs` | 10 | every `JSContext *` |
| `scripthost` | 11 | one switch on `Language`, and the suites that need both |

- **No VM type appears in a public header.** `<lua.h>` is not on the include path,
  so most mistakes fail to compile. A forward-declared `lua_State` in a signature
  does not, and nothing here could define that function.
- **A neutral function is defined here and never in an adapter**, or the other
  adapter cannot link it.
- Both languages install from one description. When something must be per language,
  the fact is one struct here (`BoundActionReport`, `InputReport`) and only the
  wrapper is written twice.

## An instance is an entity

> An instance is an entity. A class is a set of components. A property is a
> projection of one or more of them. Nothing else exists.

- **A script cannot reach anything C++ cannot.** Do not add a property for scripts
  alone. Declare it where the components live, and every consumer gets it.
- **The binding holds no state about an instance.** A cache of handles or a table of
  flags is a second copy of what the store owns.
- **Marshalling switches on `PropertyType` and never on a name.** `if (name ==
  "Size")` is a second source of truth. The same holds for service properties.
- **A non-scriptable property is not found, rather than found and refused**, so an
  error cannot tell a script what is there. Look it up with `ScriptableProperty`.
- One runtime, one world. The `Store` is bound to the functions and is never a
  global or a file static.

## Methods and services are rows

- **A method is a name and a `void(ScriptCall &)`**, and both VMs install every row.
  Do not write one beside the table. A service is a `ServiceSurface` in
  `ServiceCatalogue.cpp`, which must name every accessor, or the linker drops the
  object file.
- `ServiceSurface::LuauMethods` is for a method JavaScript cannot have. Only
  `BreakpointService` qualifies, because QuickJS cannot report a line (D00106).
- **A `ScriptValue` crosses worlds, where a handle means nothing.** It holds every
  datatype a script can, and an `EnumItem` crosses by its enum's and its own name,
  never by number. It refuses `ValueTag::Instance`: only the remotes pass
  `instances`, because a replica shares its authority's handles. Both ends turn a handle the
  other side cannot hold into nil. `ScriptCall` and `HostValue` stay in one process
  against one store, so they may carry an entity.
- **A value that cannot cross is named by type and place** through `ValueRefusal` and
  `ScriptCall::Refused`. A new datatype needs a `DataValue` alternative, its
  `ValueTag`, and one row in each adapter's `ReadDataValue` and push function.
- Client bytes never intern a name: an enum or field the process does not know
  refuses the whole message.
- A `RemoteFunction` question is open in `RemoteTraffic` until its answer, its
  player's leaving or its destruction ends it. An answer settles only the question
  of the peer that was asked. `OnInvoke` and its kin live in `InvokeCallbacks`.
- A RemoteEvent call fires from `Heartbeat`, never from the host's poll. It waits in
  `RemoteTraffic` until its event exists and something is connected.
- A reader on `ScriptCall` raises and never returns a failure. Add a pure virtual to
  it only with its first caller.
- **A signal, binding or service that exists and never fires is worse than an absent
  one.** Add the pump in both VMs in the same commit, and assert that it fired, as
  `engine.scripthost.guisurface` does.
- A character controller's `ctx` has +Y as the character's own up, on every world.
  A new direction or velocity in it is turned the same way, both in and out, and
  `ctx.Upright` is what turns one to the world.
- An absent member is better than one that does nothing. `SoundService.cpp` lists
  what is absent and why.
- A `Traceback` is one class here, with the text, `insert` and the labels. An adapter
  reads its VM's frames and wraps it: see
  [`SCRIPT_TRACEBACKS.md`](../../docs/engine/SCRIPT_TRACEBACKS.md).
- Two names for one signal share one `SignalKind`. A signal chosen by name at run
  time is a filter on `Connection::Property`, not a new kind.
- Properties share components, so `ChangeQueue` compares each one listened to and
  tells only those whose value moved. When none moved it tells all of them.
- Shared ordering lives here, with callables left opaque: `SignalTable`,
  `TaskQueue`, `TweenTable`, `DebrisQueue`, `ActionStack`, `ChildWaiters` and their
  like. Do not keep a list per language.
- **A service over a client subsystem is a resource in `scene`.** A script writes
  it and the device's owner reads it, as `scene::AudioState` does. This module may
  not name `audio` or `input`.
- `InputActionService` reads `inputactions::InputActions` directly, which is shared
  code. What a runtime added to it (a map layer, contexts, on-screen controls) hangs
  on that runtime's life, so a reload or a stopped script leaves nothing held.
- **A script reaches the network only through a factory its host put in
  `RuntimeLimits`, and only on a server.** No factory means no sockets and no
  requests, and a runtime with the client role drops the ones it is given. What a
  script may reach is the host's list in `game::ScriptNetwork`, never a value from a
  script or the store. `HttpService.cpp` and `WebSocketService.cpp` have the
  decision, `HttpRequests` and `WebSockets` the delivery both VMs share.
- A script that waits for a request resumes in `Heartbeat`, after the sockets and
  before the tasks, in the order the requests ended. Every request ends within the
  host's time limit, so no script waits forever.

## Virtual devices

- `QueueDeviceSample` is the one way in, for `PushData` and for a bridge. Nothing is
  run there: the owner's next pump does the work.
- `PumpVirtualDevices` runs once a tick in each VM. What a handler queues waits for
  the next tick, and a handler that replaces a callback changes the next pump.
- A runtime may die on another thread. `ReapEndedRuntimes` takes its devices away on
  the world's thread, so call it before reading who owns a source.
- `SyncDeviceActions` runs before `input-actions` and names a control
  `virtual/<definition>/<instance>/<field>`. A script's local player counts from 1
  and an action's slot from 0: `ActionSlotOf` is the one conversion.
- `ReadDeviceFeedLine` reads bytes from another process. Change it with
  `just device-feed-fuzz`.

## Determinism

**Ask of anything you add: what can it observe that a recording cannot reproduce?**

- No Luau `os` from the VM. `os` and `DateTime` read the anchored
  clock in [`SCRIPT_TIME.md`](../../docs/engine/SCRIPT_TIME.md), never the machine.
- Globals are frozen, so one script cannot change the language for the next.
- **The step budget counts steps and not seconds.** A deadline would make a replay
  depend on how busy the machine was. `scriptluau/AGENTS.md` has the rule for a new
  host entry.
- **A yield is legal only when something will resume it** in a deterministic order.
  `Run` refuses a thread nothing has registered. A new source needs a table, a pump
  and an argument for its order.
- **`WaitForChild` needs a timeout.** Roblox's unbounded form raises, because a wait
  with no end never finishes its tick. Do not give it a default: a ported script
  would get a nil it never checks for.
- **Timed work steps on the tick, never on a clock.** A debris deadline is a tick
  number from the same `TicksFor` as `task.wait`. Tweens drain in creation order,
  debris by `(DueTick, Sequence)`, and a tween's goals by property name. None may
  become a hash walk.
- In `Heartbeat`, tweens and then debris run before input, changes, tree signals,
  tasks and the beat, so every handler sees this tick's motion. Keep the two VMs'
  order the same.
- **A signal about something being destroyed rides `Store::OnDescendantRemoving`.**
  A queue would deliver it after the instance is unreadable. `CharacterRemoving`
  works this way, and `CharacterAdded` is queued.

## The ECS surface

- An engine component is read and written through its scriptable properties, never
  its bytes. The components that make an instance are refused.
- **`ForEachParallel` is read-only.** A new binding that writes the world calls
  `RequireWorldWritable` (Luau) or `JsWorldWritable` (JavaScript), or a parallel
  body can write through it.
- A query that names an undeclared component is an error. An empty result would
  hide the typo.

## Host functions

`script::HostSurface` is how a program offers a script something the engine does
not.

- The global is built from `Names()`, so a typo is a nil call at the call site.
- `SetHost` takes a surface with `PluginHost` or `Engine`. `ScriptOrigin::Engine` is the engine's own interface: source
  compiled into the program, in a world no game or plugin has a handle to, with the world, input and its host and
  nothing that leaves the world. Every other origin loses the bit in `EffectiveCapabilities`, and the manifest reader
  has no name for it. Never add either.
- A refusal is `false` with a reason and never an abort, or a plugin's typo takes
  the program down.
- An empty Luau table crosses as an `Array`. A host that wants a map finds no
  entries either way, but one that wants a list would refuse the other tag.
- A dotted host name such as `Selection.Get` is already a service to `GetService`.

## Breakpoints

- The guide is [`BREAKPOINTS.md`](../../docs/engine/BREAKPOINTS.md).
- `BreakpointService` keeps no list. It writes the runtime's own `Debugger`, and the
  editor's list and live runs through `BreakpointHost` when the runtime has one.
- It is installed only for the Studio role and is absent elsewhere, because a capture
  copies another script's values.
- **A runtime with nothing armed pays nothing.** Only a chunk that an armed
  breakpoint names compiles differently. `Debugger::NeedsOf` says how.
- Every history is bounded: a ring for each breakpoint, and one byte limit for all of
  them. Count what a limit drops. A silent gap reads as a loop that ran less often.
- `BreakProfiler` reads no clock and no heap. The adapter passes readings in, so a
  test can choose them. Time inside a hook goes to `ProfilerNanoseconds`, never to
  the script.
- Never give a script the engine's own heap numbers as zero when the build does not
  measure them. Ask `CostMeasured`.
- `BreakpointsRefused` decides which chunks can carry one. A breakpoint that looks
  armed and never fires reads as a broken debugger.

## Which scripts run

- `ScriptsIn` applies Roblox's container rule for every host. `ClientScriptsIn` is
  the same with the joining rule: only `ReplicatedFirst` runs until the tree has
  arrived.
- **`Runtime::UpdateScripts` is the one per-tick pass.** Each host calls it right
  before `Heartbeat`. Do not add a second discovery path. It walks only when
  something it selects on has moved.
- A script that leaves the selection stops, and `StopScript` releases what it
  registered.
- **In a replica the store refuses writes (`AdoptOnly`), and no refusal belongs
  here.** This module makes the refusal reach the author as an error. A replica is
  never asked to furnish itself: call `InstallServices` only when it may mint.

## A server program never reaches a client

- `SourceCache` is the record and `script::Program` is a mirror of it on the
  instance, for the wire. `MirrorSourcePrograms` is its only writer. It skips every
  `Script`, and does nothing in a replica.
- `ReadProgram` reads the cache, then the row, then the disk. Keep that order, or a
  client can run its own file in place of the program it was sent.
- **An instance's path is content, so it opens only what `ProgramFile` allows**: a
  program under `SourceRoot` or the assets. A host that runs a file of its own from
  elsewhere calls `HoldSourceFile` first. `ReadSource` is for paths a host chose.
- No property exposes `Program`, so no script reads another's source.
- `Script` is `SetAuthorityOnly`, so its whole subtree stays on the server. Put a
  `ModuleScript` a client needs in `ReplicatedStorage`, never under a `Script`. A
  world with no services has no visibility rules, so only the mirror protects it.
- Write a source path as text. A `core::Name` copied as bytes is a process-local
  number.

## Portal transfers (`PortalTransfer.cpp`)

The destination must stay on the client's input clock, or the player is pulled back.

- The sealed baseline states `AppliedInputTick`. The destination never replays a
  forwarded row at or before it.
- Rows held while the source was frozen arrive together. All but the newest step's
  worth are applied at once, with the client's own prediction model.
- While frozen, the source reports consumed input only up to the seal
  (`FrozenPortalPlayerInput`).
- Forwarded rows drain one world step of input time per tick, not one row.
- The destination drops rows past a gap. A resend is the oldest segment and one behind it, in turn: the oldest alone
  moves one segment a round trip, and forwarding can close before the rest is there.
- Forwarding closes when the first native move is applied, not when it is queued.
- `MAXIMUM_FORWARDED_INPUTS` bounds how long a seal may last before input drops.
- A step is the client's own word. The source lets rows use one second, plus the time that passed, and never more than
  four in hand (`MoveSeconds`). A row past that counts and may jump, and moves nothing. The destination has a limit of
  its own for what it moves at once (`CatchUpSeconds`).
- That limit is half a second out of a wormhole, whatever the handoff took. The client held its body in the throat, so
  the input of that time leads nowhere. Later it grows only by ticks in which the body stood still for want of input.
- The source lets go of the body when it sends the commit. A destination that restarted answers `Unknown`; the source
  then keeps a body it still has, or offers the sealed baseline to the new process until that one takes it.

For a wormhole, authority moves at the band and not at the middle:

- A `Prepared` reply that arrives before the rider commits is held
  (`HeldPrepared`), and `Prepare` is not resent meanwhile. Acting on it seals early.
- A `Prepare` whose revision is not newer is dropped without a reply. It is a late
  duplicate, not a changed fence.

Read `CopyPortalObservations` before you guess at a race. Trace logs change the
timing.

## Split worlds

`ShardRemotes` carries remotes between shards through the home shard, a tick for each step. A call is dropped only over a
limit, and counted. A signal that says a player came or went asks `scene::WasPlaying` and `IsHandingOver` first.
Text chat goes the same way. Only the home shard filters, numbers and logs a message (`AcceptShardChat`); the others
show what it tells them.

## Checking a change

`just bindings-check`, `just typecheck` and `just replay-check`. Behaviour is tested
in `engine.scripthost.*`, in both languages; neutral code in `engine.script.*`,
including `engine.script.portaltransfer` and `engine.script.wormholetransfer`.
