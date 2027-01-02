# physics - module invariants

L8, `shared` tier. Integration, indexes, narrow phase, solver, continuous
collision, wormhole riders and the queries game code asks. `assets` is also L8,
so neither may link the other. `scene` and `spatial` may not link this module,
and this module may not link `world`: a step takes an `ecs::Store &`, so a test
needs no universe. There is no physics library behind this and none is wanted.

The tests and benchmarks are in `mono.complexsims/suites/physics` and may include
this module's `src/`. `just sims-test physics` builds and runs them without the
rest of the engine.

## Determinism

Same binary, same platform, same result. Nothing more is promised.

- Never walk an unordered container where order can reach a result. Lookups are
  fine.
- No wall clock, thread id, worker count or pointer address may reach an answer,
  a sort key or an id. The step is `PhysicsStepSeconds(store)`. `StageRecord`
  times a stage and no stage reads a record back.
- `PhysicsWorld::Pairs` is sorted, and the solver adds contacts in that order.
  An unsorted list gives another trajectory for the same scene.
- `just determinism` and `just replay-check` are the checks, and they fail a long
  way from the cause.

## Shapes and bounds

- `Collider::Extent` is half sizes: a sphere's radius is X, a cylinder's radius
  is X and its half height Y. Read it through `Shapes.hpp` only, and do not read
  an axis the shape does not use.
- A world bound may be too large, which costs candidates. Too small drops
  contacts and reports nothing.
- Indexes are built from `Collider`, not `Bounds`: one is what it collides as,
  the other what it is drawn at, and nothing keeps them equal.
- Ask `scene::ColliderShapes` for a collider's baked shape, with the part it is
  on. `CollisionShapes` by name is the shape as authored, which lies beside the
  drawn mesh.

## The two sets

- The dynamic set is every body with a `scene::Motion`. The static set is the
  rest, sleepers included, and it is edited, not gathered again: a grid for the
  bulk, a `spatial::ProxyTree` for what moved since. A static query asks both.
- Edits come from `ecs::TakeMembership` and from changed `Transform` and
  `Collider` rows, walked only when `Store::ChangeVersion()` moved. Keep both.
  A written `PhysicsProperties` or `Surface` edits nothing and wakes the sleepers
  that rest on it (`ListRegripped`).
- **Never stamp a `Transform` every tick where a body may be still.** Integrate,
  the sweep and `Publish` write through the reference a query gives.
  `Store::Set` is for a real jump (a seat, a wormhole, a teleport).
- `StepPlatformBody` writes the root's rows, steps, and puts them back. Call it only
  for the local predicted character, between systems.
  `MarkAllChanged<Transform>` covers still rows as well. Either one edits the
  static set every tick, with no wrong answer to show for it.
  `PhysicsWorld::StaticPatches()` climbing with the tick count is the symptom.
- `Publish` marks the bodies that moved, for replication: every row with a
  `Motion`, not the solver's list, or a body in the air stops replicating.
- Cell size changes speed and never the answer. A caller's positive size is kept;
  zero or less means measure. `SuggestCellSize` rounds to a power of two, and
  that rounding is the hysteresis.
- `Proxy::Id` here is an index into `PhysicsWorld`'s arrays, not an entity. Do
  not publish the grids: a caller would read a plausible wrong id.

## Steps and phases

- `ecs::Scheduler` orders nothing inside a phase, so steps that depend on each
  other are called in order inside one system. Do not split them.
- The clock is fed simulated seconds. A world that steps faster than it ticks
  integrates once in `Simulation` and does the rest in `physics.contacts`, each
  with its own solve.
- Manifolds belong to a step, contact events to the tick. `NarrowPhase` clears
  events only on `FirstPhysicsStepOfTick`, or a touch inside one tick is lost. A
  pair can give several `Persisted` rows a tick.
- `PhysicsStepSeconds` falls back to the world's tick, so a direct call to a
  stage works.
- `IntegrateMotion` takes no `RigidBody` (a platform has no mass) and skips
  `scene::CharacterRoot`, which its controller moves. The quaternion is
  normalised every step, with no threshold.
- Buffers keep their capacity and live in the store. `ReleaseSpare` cuts them
  back once a crowd sleeps.
- Do no `Store::Get` inside a dispatched loop without a measurement: the workers
  contend on the directory. The narrow phase reads arrays that `SyncBroadphase`
  filled and resolves no entity.
- A world that only answers queries is indexed with `SyncQueryIndex`.
  `SyncBroadphase` may build the dynamic tree, which finds every pair first.
- `INTEGRATE_GRAIN` and the other grains are measured. Measure again to change
  one.

## Contacts

- The normal points from `A` to `B`, `A` has the smaller id and the point lies on
  `B`. `ContactBetween` is the only place that swaps a pair or flips a normal.
- The exact pairs stay. GJK and EPA (`src/ConvexQuery.hpp`) are for shapes with
  no exact pair. `ProjectionRadius` needs a centrally symmetric shape, so a hull
  must not reach it.
- The cylinder's axis list is finite. A missing axis reports a shallow touch
  between shapes a hair apart. Add a case with every axis you add or remove.
- A minimum translation is not unique. Do not write a test that demands one sign
  where two are tied.
- A speculative row stops a body at the surface and does nothing else: no
  friction, no bounce, no event.
- A mesh contact stops at `MAXIMUM_MESH_TRIANGLES` and logs it. Sweeps do not.

A `ShapeKind::Compound` is a set of hulls, and only `src/CompoundContact.hpp`
knows that:

- One pair may have up to `MAXIMUM_PAIR_MANIFOLDS` manifolds and is one touch.
  Do not read a manifold as a pair.
- The hull index is part of the contact feature, or warm starts mix hulls.
- A sweep ranks hulls by where they stop the body, not by first touch.
- `ClosestPoints` with `beyond` may return a lower bound. Pass it only when you
  throw such a pair away.
- Charge a pair for the hulls that can meet, not for all of them.
- A compound's mass is off its frame. Pass the shapes and the part to
  `scene::MassOf`.

## The solver

- Order comes from the scene alone: islands by lowest body, colours in body
  order, then entity. No two bodies of one wave share a constraint
  (`mono.complexsims/suites/physics/tests/SolverIslands.cpp`). A fixed body joins no island.
- `SOLVER_WIDE_ISLAND` picks one worker or many and changes no number.
- The solve sets the velocity, and the pose follows through
  `CorrectionLinear` and `CorrectionAngular`, which last one step. What takes up
  an overlap must never become speed, or stacks bounce.
- `SOLVER_LOAD_LIMIT` caps a body squeezed between two fixed things.
- Welded parts are one body (`src/Assemblies.hpp`). Place a member only from its
  root's frame. Welds that contradict each other are switched off as a set.
- Jointed bodies are solved as one system and stop together. Only locked rows are
  stiffened. A contact there never pushes harder than its own mass asks while it
  recovers depth.
- A cluster keeps its factor while `Stands` agrees. Anything that stiffens during
  a solve must count in `HoldOf`.
- A joint found open holds its gap, and the settling sweeps close it. A bent
  joint's angular row acts along `TwistDirection`, not the frame's axis. Either
  mistake adds energy and throws the chain.
- The wake test reads the speed left after cached impulses, not raw gravity.
  `just bench suite.engine.physics.bench.rigid-quality` and `mono.complexsims/suites/physics/tests/SolverQuality.cpp` guard settled
  stacks.

## Sleep

- A sleeping body loses its `scene::Motion`, so it leaves every dynamic query.
  Refuse a sleeping flag or tag: a flag must be visited to be read.
- No step walks the sleepers or their contacts. Keep what a stage needs of the
  still world in a list fed by `ecs::TakeMembership`. `just bench suite.engine.physics.bench.million-parts`
  shows a stage that breaks this.
- Wake only through `SleepGroups::Disturb`. Bodies that slept together wake
  together, or half a set rests on bodies the solver cannot move.
- An island sleeps whole. Letting a still part of a moving island sleep was
  built and measured slower on Cube (`docs/engine/PHYSICS.md`).
  Any later attempt must wake such a part through a watch of its own, not a
  manifold: the broad phase pairs a moving body with a still one only when
  their boxes overlap.
- A body asleep on static ground makes no pair, and its contact has not ended.
  A new way to end a resting contact must name a body in
  `RestingTouches::Released`.

## Continuous collision

- A fast body is swept against static and moving bodies, both motions at once.
  Sweeping one against the other's start pose misses what the sweep is for.
- A pair already touching is stopped `CONTINUOUS_TOUCHING_DEPTH` deeper, or a
  ball goes through the ball it rests on. Two moving bodies are reported once.
- The plain distance search calls a millimetre a touch, which is all of
  `CONTINUOUS_BITE`. Past its start the sweep measures with `SweptGap`, or a
  grazing pair stops short of its contact and goes through a step later.
- A `Continuous` body solves at most `CONTINUOUS_SEGMENTS` impacts with
  `ResponseOf`, the solver's own rule. A pair it cannot search falls back to the
  sweep and is counted in `ImpactFallbacks`. `PlacedBody::Carried` stops the same
  push being applied twice.

## Queries

- Every query takes a `const ecs::Store &`, fills the caller's span and keeps
  scratch on its own thread, so systems may query in parallel.
- `PhysicsQueryParams` is the only filter and `Admits` its only reader.
- A result says when it is short: `Overflowed`, or an incomplete answer past
  `QUERY_CANDIDATE_LIMIT` for the probes.
- A cast stops at the surface with no skin. `ColliderHit::Approximate` marks the
  one inexact case.
- A batch gives the same bytes as its single queries for any worker count
  (`mono.complexsims/suites/physics/tests/ShapeQuery.cpp`).

## Reaching `PhysicsWorld`

`Store::Resource<T>()` and `HasResource<T>()` register `T` under the compiler's
spelling when nobody has. A later `RegisterPhysicsComponents` then aborts, or a
snapshot cannot be read elsewhere. Use `HasPhysicsWorld`, or `PreparedWorld`
and `PreparedWorldMutable` in `src/WorldResource.hpp`. They look the name up first.

## One physics world per physics root

`Workspace` and each `ViewportFrame` with `PhysicsEnabled` is a root with its own
indexes, solver state, budget and joint anchors (`src/RootScope.hpp`).

- A stage uses `scope.World` and `scope.Budget`. A store lookup always gives
  Workspace's.
- Narrow each walk with `Scoped`, and with `InScopeRow` for a frame root.
  `Without<OutsideWorld>` alone lets a frame's bodies into Workspace.
- A joint or weld between two roots is refused and reported once.
- A body that changes root arrives awake, or it would be static there.
- Roots step in order, Workspace first, then by entity id. Stages share the store,
  so structural writes in `Publish` must be deferred before roots can run on
  threads.
- `PhysicsQueryParams::Root` picks the world a query asks; null is Workspace.

## Wormhole riders

- A mouth's velocity comes from its `PreviousTransform`, and a body's is taken
  relative to it, so a moving mouth sweeps up what it passes.
- A replica adopts `scene::WormholeRiding` for every body it predicts.
- Doorway frames start `wormhole::FrameClearance` outside the opening, or a floor
  flush with it stops the body at the door.
- A cross-world rider waits at the throat's edge. `script` transfers it.
- `wormhole.camera.owner` gives a following camera its own pose back before the camera scripts run, and
  `wormhole.camera` folds the new one through the mouth after them. Whatever writes a camera goes between the two.

## Out of work

Any stage of a scheduled step may throw `PhysicsWorkExhausted`, and `UndoStep`
then puts `Transform` and `Motion` back. So a stage charges for its work before it
writes any other component, and a new array a step fills for the next one is
cleared in `UndoStep`.

## Parked bodies

A region over its quota moves some of its bodies and parks the rest for the tick
(`PhysicsWorkBudget::WindowTurn`). Being parked costs a body time and nothing
else: it takes no weight and no load (`scene::ParkedMotion` tells gravity), and a
contact or a speculative pair reads it as standing still, whatever velocity it
waits with. A parked body that goes on gaining speed, or pushes with the speed it
waits at, pumps energy into the heap until blocks leave at thousands of metres a
second.

## Not here

Gravity is `scene::RegisterGravitySystem`, which a host registers. What is here
only wakes a sleeper whose pull turned (`WakeTurnedGravity`), and
`MoveCharacter` takes the character's own up in `Up`. No query runs
against a past tick; `replication::Rewind` holds positions only.
