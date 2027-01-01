# Physics

**Status: v0.29 or later, no version fixed. The solver, joints, queries, continuous collision, vehicles, ragdolls,
destruction, device debris and the moving origin are built. This page holds what is missing.
Checked against 8ef3b6cb4 on 2027-01-02.**

How it works today, and what was tried and refused: [PHYSICS.md](../engine/PHYSICS.md). Rules for the code:
`mono.engine/physics/AGENTS.md`. Not repeated here because other plans own them:

- Time that runs at another rate for a body, and debris with textures that floats:
  [card-simulation.md](card-simulation.md).
- Cloth and soft bodies: [how cloth works](../engine/CLOTH.md), [what is open](cloth.md).
- What a replica and a server spend on moved bodies: [replication](../engine/REPLICATION.md), [what is open](worlds.md).

## Order

| Id | What | Why now |
|---|---|---|
| PH1 | A world that runs out of work slows down and does not stop for good | the worst failure a player can meet |
| PH2 | Scripts get kinematic targets, sleep and the contacts of a part | built in C++, no way to reach them |
| PH3 | The host sets the physics limits | a limit nobody can set is a constant |
| PH4 | A settled heap goes to sleep | the only change worth more than a few percent in `Cube` |
| PH5 | Wider lanes in the descent | the largest cost of a busy world |
| PH6 | Physics roots step side by side | waits for a scene with several busy roots |
| PH7 | Debris that is heard and that moves with the origin | the device answers, nobody asks |
| PH8 | Demo worlds from 50,000 to 1,000,000 parts | asked for in ROADMAP.md |
| PH9 | Small gaps and old candidates | each waits for a scene that needs it |

## PH1. Out of work is not the end

`PhysicsWorkLimits::WorkPerTick` is 16,000,000 units. `FailPhysicsWork` (`physics/src/WorkBudget.cpp:191`) sets
`Blocked` and throws. From then on `ChargePhysicsWork` throws on every call, and the message tells the host to make the
store again or to restore an earlier snapshot. The server sees the flag and stops sending the world's rows
(`mono.server/src/Server.cpp:4266`). So one tick that is too dear ends physics in that world for good.

The adaptive window (`WindowTurn`, `RegionQuota`) makes this rare. It did happen: blocks launched by an old fault swept
the whole grid and used the budget up.

What a fix must keep:

- A step that stops half way has moved some bodies and not others. That state must never be sent to a replica.
- The answer may not depend on the number of workers or on the clock, so "stop when it is late" is no way out.
- A frame root that fails stops alone, and Workspace goes on. That is built (`EachRoot` in `physics/src/Pipeline.cpp`).

Two ways, neither measured. Count the work before a stage starts and leave the whole stage out for the tick. Or keep
the poses and motions of the tick's start and put them back. Test: a scene over the limit for 100 ticks that then
becomes light runs on, and a replay gives the same bytes.

## PH2. What scripts cannot reach

| Missing | In C++ | Today's way round |
|---|---|---|
| Move a kinematic part to a frame by the end of the step | `physics::SetKinematicTarget` | `SetLinearVelocity` on it, worked out by hand |
| Put a body to sleep, wake it, ask whether it sleeps | `physics::SetSleeping`, `physics::Sleeping` | none |
| Ask what touches a part now | none for one part | keep a list from `ContactBegan` and `ContactEnded` |

Only tests call `SetKinematicTarget`. That matters more than it looks. A collider's speed comes from its `Motion` alone
(`physics/src/ColliderEntry.hpp:76`), and a part whose `CFrame` a script writes has none. It is pushed out of what it
overlaps and carries nothing. The tray of `StressPhysics` is moved that way: its rim goes at up to 4.4 m/s and overlap
is taken up at 3 m/s at most, so 39% of the blocks were under the floor at tick 380, and 20% with nothing parked. Give
the script method, make that tray `Kinematic` and move it with that.

Rules: a value that is not finite is refused, a client may move only what it owns, a list of contacts says when it was
cut short, and a query never wakes a body. A target is neither saved nor replicated. Where the body gets to is.

## PH3. Limits a host can set

`SetPhysicsWorkLimits` has no caller outside tests. The server has `--physics-tick-rate` and nothing for bodies,
colliders, joints, copied bodies, editable meshes or work. Only `DestructionLimits` can be set, by a server script.
Add the limits to the world's settings or to the server's flags, each with a hard ceiling, and log once when one acts.
Calls from scripts have no count per tick either, apart from the batches (4,096 queries and 65,536 parts a call).
A refused batch must be refused whole.

## PH4. Make a settled heap sleep

`Cube.luau` drops 10,000 blocks. They become one island that never sleeps, so 18,000 to 21,000 manifolds and about
49,000 rows are solved each tick for as long as it runs. Played to tick 1800, no more than 10 blocks slept.

What keeps it moving, counted in the stress replay bench to tick 1200:

| Run | Asleep at 1200 | Moving a tick, last 300 ticks |
|---|---|---|
| as shipped | 4 | 144 |
| 40 iterations from tick 450, after the heap formed | 3 | 114 |
| 6 settling sweeps and not 2 | 0 | 174 |
| friction halved, doubled, off | 11, 72, 0 | 113, 515, 4,774 |
| no position recovery | all, by tick 700 | 0 |
| 40 iterations from the start | all, by tick 200 | 0 |

- Recovery of overlap keeps it going. Without it the heap sleeps and the overlaps of the landing stay (p99 26 cm, worst
  68 cm), so it cannot just go.
- 40 iterations from the start leave the lattice standing as columns. That is another scene and no fix.
- Guess, not shown: recovery reshapes the pile and sets off small slides. The movers come in bursts of 45 to 290 a tick
  at every height, and are not the deeply overlapped ones.

**Next test.** Recovery that never moves a body across its contacts' normals, or that takes up only overlap gained in
this step. The heap has to sleep with the landing's overlaps still unwound.

Gates: `just bench suite.engine.physics.bench.rigid-quality` and
`mono.complexsims/suites/physics/tests/SolverQuality.cpp` stay green. It changes trajectories, so equal hashes are no
gate here. Sleep inside a moving island was built and lost: read "Tried and refused" in
[PHYSICS.md](../engine/PHYSICS.md) first.

While the heap moves, its continuous impacts are one island and so one task. At tick 240 `physics.continuous.events`
took 3.4 ms on one thread. Each event depends on those before it.

## PH5. The descent

With 100,000 tumbling blocks the descent took 6.8 ms of a tick of 41.6 and is the largest stage that one change could
touch: 15 iterations and 2 settling sweeps, four lanes wide, on every worker. Fewer iterations is worse quality. Fewer
threads and another order of the bodies were tried and did not pay.

Left: eight lanes. Two points make it less than it sounds. The four lanes hold the four points of one contact, so eight
need two contacts that share no body, and packing ate the gain of the row solver's wide sweep. And the build is for
SSE2, so the kernels must be chosen at run time. `scene/src/planets/PlanetGround.cpp` does that for AVX2 and keeps the
same bits. Without the same bits a server and a client on two processors part ways.

Smaller, each from one profile of the same demo:

| Stage | ms | What is left in it |
|---|---|---|
| `physics.continuous.gather`, `.events` | 4.0 and 4.0 | the reach of 1 cm asks for the sweeps. 1.4 ms is waiting for the largest island |
| `physics.solve-prepare` | 3.0 | the narrow phase could write the lanes itself: about 1 ms at most |
| `physics.index-dynamic` | 3.1 | stable slots help only where few bodies change cells. Here 5 to 40% do |

## PH6. Roots side by side

Workspace and each `ViewportFrame` with `PhysicsEnabled` step one after another on the world's thread. No root reads
another's state, so they could step on threads or in other processes. First:

- `Publish` must put off its structural writes (taking `Motion` from a sleeper, giving it back) and its change marks,
  and apply them on the owner thread after the roots join.
- For another process: a copy of the root's rows and of the baked shapes they name, and a way back for transforms,
  motions and contact events.

A job started inside another job shares the idle workers now (`parallel/Jobs.hpp`), which the old plan still asked for.
Shared and only read during a step: gravity, the physics clock, the limits, `scene::CollisionShapes`,
`scene::FittedShapes`.

## PH7. Device debris

- **Nobody listens.** `render::GpuBodyEventsOf` and `render::QueueGpuCasts` are called by tests and the bench alone.
  Debris makes no sound and no dust, and sparks do not stop on it. Connect contact reports to sounds and effects, at
  most a few for each place and moment. Nothing in a tick may read them.
- **A `GpuBodyField` holds the world origin still**, because its state is on the device, where no shift reaches
  (`scene/src/streaming/WorldOrigin.cpp`). Particles on the device are moved by one compute pass that adds the shift to
  each row. The same pass for bodies and their cells would lift the hold. Weather holds the origin too, and a wormhole
  to another world must.
- **A field does not rest with its cell.** It runs until its cell leaves the world.
- At most 131,072 bodies are awake at once (`MAXIMUM_ACTIVE_GPU_BODIES`). The rest wait in place.

## PH8. Demo worlds by size [U]

ROADMAP.md asks to replace `StressPhysics` by `Physics50k`, `Physics100k`, `Physics250k`, `Physics500k` and
`Physics1M`, and for a scene where eight shooters fire fast parts at one middle point. None of the five exists.
`MidairCollision` and `CollisionModes` show fast bodies, and no shooters in a ring were found in the first.

Keep `suite.engine.physics.bench.stress-replay` working when `StressPhysics` goes: it replays moments of that demo.
`suite.engine.physics.bench.million-parts` has the town of 1,000,000 parts to start from.

## PH9. Waiting for a scene that needs them

- **Kept contacts for hulls, meshes and compounds.** Pairs of boxes, cylinders and capsules keep their manifold while
  they hardly move. `Cacheable` in `physics/src/NarrowPhase.cpp` refuses the others, which are tested anew each step.
- **Start the distance search where it ended last step.** GJK starts cold (`physics/src/ConvexQuery.cpp`). Keep the last
  direction for a pair of hulls, and drop it when it is degenerate. Only if a profile shows time in support calls.
- **One set of joints over several workers.** A chain of thousands of links is solved by one. Eliminate free branches
  apart and join them at the trunk, in the same order.
- **Substeps.** Only for a named stack, vehicle or fast contact that fails. Cached impulses must be rescaled.
- **Packed box tests in the grid walk.** Only once walking, and not waiting for memory, is shown to be the cost.
- **Wheels that are rays.** No profile asks for them: 64 cars on real wheels step in 58 us. If built, they must give the
  same suspension and contact results. `Rally` has a car of its own on raycasts.
- **Wheel state on other clients.** `WheelState` and `VehicleIntent` are not replicated, so a client that does not own a
  car reads zeros for load, slip and steering. Skid marks and tyre sounds of other cars have nothing to go by.
- **Pieces that are not boxes.** `BreakGroup:BakePieces` cuts one box into a grid. Another cut is a recipe that is baked
  before play. Live fracture of any mesh stays out.
- **Characters that use a new opening.** The engine has no navigation. See
  [navigation-ai-system.md](navigation-ai-system.md).
- **Rewind and the origin.** `replication::Rewind` has no user and is not moved by a shift. Who uses it registers its
  part with `world::RegisterOriginShift`.
- **Hardware rays for device casts.** They go through compute shaders. SDL GPU has to offer the hardware first.
- **The rest of a big world after joining.** The nearest 4,096 parts arrive in about 2 s, the other 100,000 took about
  100 s at the chunk rate (measured 2026-12-23, not checked since).
- **Not done as a check:** nobody noted looking at the Studio physics overlays in a window, and
  `suite.engine.physics.bench.contact-policy` has no figures from a quiet machine.

## Bad code and stale words found

- `builtin_demos/StressPhysics/StressPhysics.luau:54-71`: says a tick takes 361 ms and is past interactive. Release
  servers measured about 42 ms in December 2026. The five writes a tick that move its tray are the fault under PH2.
- `mono.engine/physics/include/engine/physics/WorkBudget.hpp:9-11`: recovery needs the store made again. See PH1.

## Out of scope

A second rigid-body engine, rigid bodies in the tick from the device, joints between worlds, script callbacks inside
the solver, an integrator of its own for vehicles, ragdolls or characters, and mesh fracture at run time.
