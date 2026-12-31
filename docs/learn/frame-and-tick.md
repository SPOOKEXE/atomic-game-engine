# The frame and the tick

This page gives what runs on the fixed tick, what runs on each drawn frame, and in what order.

## Two clocks

| | Tick | Frame |
|---|---|---|
| Step | Fixed (`1 / TickRate`) | Whatever the display gives |
| Does | Simulation, scripts, replication | Presentation and drawing |
| Count | 0, 1 or several for each frame | One for each drawn picture |
| Delta | `store.Time().Delta` | `store.Time().FrameDelta` |

A world ticks at 60 per second by default. An idle world ticks at 2. The server program has a
`--tick-rate` option and its default is 30.

A world can set a separate physics rate, script rate and replication rate. Zero follows the tick.

## One client frame

```text
  load finished content        (before the simulation, never in a tick)
  Universe::Tick(seconds)
      barrier: queued controls, bus traffic
      each world: the ticks that it owes   (worlds may run in parallel)
  Present(seconds, alpha)      RenderPreparation and Render phases
  draw
```

After a stall, a world runs several ticks to catch up. The universe limits the number.
`alpha` says how far the frame is between two ticks, so drawing can interpolate.

## Phases

The scheduler runs systems in seven phases, always in this order.

| Order | Phase | When | Examples of systems |
|---|---|---|---|
| 1 | `Input` | Tick | Input actions, character control, weather clocks |
| 2 | `Simulation` | Tick | Physics integration, script beat, particles |
| 3 | `Physics` | Tick | Contacts and the solver |
| 4 | `Animation` | Tick | Weld holding, weather on the ground |
| 5 | `Replication` | Tick | Late world membership, physics query records |
| 6 | `RenderPreparation` | Frame | Materials, visibility, camera, `RenderStepped` |
| 7 | `Render` | Frame | Runs after `RenderPreparation`, for draw work |

Older code uses the names `PreSimulation` (`Input`), `PostSimulation` (`Physics`) and
`PreRender` (`RenderPreparation`).

Inside one phase, two systems have no promised order unless a `SystemOrder` edge names one.
An edge cannot cross phases.

After the tick phases, the world flushes change signals and decides if this tick publishes
to replication.

## RunService signals

`RunService` has `Heartbeat`, `RenderStepped`, `BindToRenderStep` and `UnbindFromRenderStep`.

| Signal | Phase | Delta | Where |
|---|---|---|---|
| `RunService.Heartbeat` | `Simulation` | Fixed tick (or script rate) | Server and client |
| `BindToRenderStep` functions | `RenderPreparation` | Frame seconds | Client |
| `RunService.RenderStepped` | `RenderPreparation`, after the bound functions | Frame seconds | Client |

One script beat runs in this order:

1. Messages that the barrier delivered.
2. `.Changed` signals for changes that the store recorded before.
3. Remote events, socket events and HTTP answers, then due and deferred tasks.
4. `Heartbeat`.

`.Changed` names the properties whose value moved. A write of the value that a property already
has fires nothing. A write of `Position` also names `CFrame`, which shows the same value. It names
`Orientation` only if the rotation moved. A client hears what the server changed in the
same way.

```luau
local RunService = game:GetService("RunService")

local part = Instance.new("Part")
part.Anchored = true
part.Parent = workspace

RunService.Heartbeat:Connect(function(deltaTime)
	part.CFrame *= CFrame.Angles(0, deltaTime, 0)
end)
```

See [atomic-scripting](../../skills/atomic-scripting/SKILL.md) and
[SCRIPT_TIME.md](../engine/SCRIPT_TIME.md).

## What can run in parallel

| Work | Rule |
|---|---|
| Worlds | One batch for each universe tick. They share nothing |
| Loops in a system (`Store::EachParallel`, `Jobs::For`) | All ranges finish before the call returns |
| Read-only systems (`Scheduler::AddParallel`) | Can share a wave |
| Creating, destroying, suspending worlds, bus traffic | Only at the barrier, on the driver thread |
| Background work that lands on a later tick | Not allowed in simulation |

A tick must not block. Parallel loops are slower than serial loops for small work.

## Determinism and replays

The goal: two runs of one binary on one machine give the same result. The engine makes no claim
across different machines.

- Systems read the store's time, not the wall clock.
- Order that affects results uses names, never numeric name ids.
- No result depends on a thread id, an address or the order of an unordered container.

| Command | What it does |
|---|---|
| `server --record PATH` | Writes a recording of the run |
| `server --replay PATH` | Replays a recording instead of simulating |
| `just determinism` | Checks that server simulation is deterministic |
| `just replay-check` | Records and replays, and compares byte for byte |

A recording holds the start state and the traffic of each barrier.
See [TESTING.md](../TESTING.md) and [PROFILING.md](../PROFILING.md).
