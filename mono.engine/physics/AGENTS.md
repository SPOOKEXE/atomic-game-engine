# physics - module invariants

L8, `shared` tier. Shapes, integration, the two indexes that answer "which
colliders might be touching", the six exact pairs that decide whether they
really are, the solver that pushes them apart, and the queries game code asks.
`v02v03v04.md` §3.5 and its v0.4 allocation table are the design; this file is
what a reviewer should refuse.

**The whole pipeline is here.** Integrate, sync, broad phase, narrow phase,
solve, publish - the six rows of the §3.5 table - plus rays, shape casts,
overlaps and closest points against real colliders (`Query.hpp`). The last section of this
file lists what is still absent and why each absence is deliberate rather than
unfinished.

## L8 is shared with `assets`, and that was confirmed

`v02v03v04.md` §3.1 puts this module at L8 and says in the same paragraph that
the height was free when the table was written and `assets` has since taken it.
It asks for the sharing to be confirmed rather than inherited. It is confirmed,
on these grounds:

- Sharing a height is already the norm rather than an exception -
  `replication`, `input` and `render` all sit at L12.
- The two are **disjoint**. Nothing here depends on `assets` and nothing in
  `assets` depends on this, so there is no edge between them to be ambiguous
  about.
- Every dependency this module declares is strictly below L8: `scene` at L7,
  `spatial` at L6, `ecs` at L3, `parallel` at L2, `core` at L0/L1. The stack is
  still a stack.

A reviewer should refuse a change that gives this module an edge to `assets`, in
either direction, without moving one of them first. A same-height edge is the
one the layer rule cannot adjudicate, which is exactly why two modules at one
height have to stay disjoint.

## The direction of every edge, and the one the build cannot check

`core`, `parallel`, `ecs`, `collision`, `spatial`, `scene` and `wormhole`. All
seven are `shared`, so
`mono_check_all_tiers` catches none of them - by rule 6 of the root `AGENTS.md`
that makes the heights a convention, and this is where it is written down.

Refuse:

- **An edge from `scene` to this module**, in any form. `scene/AGENTS.md`
  already refuses it from the other side and names the exact shape it would
  take: a `Collider` that acquired a contact list "just for now".
- **An edge from `spatial` to this module or to `scene`.** `spatial` does not
  know what an entity is and must not learn.
- **An edge to `world`.** L4 is below this and the edge would therefore be
  legal, and it would still be wrong for the reason `scene/AGENTS.md` gives:
  physics takes an `ecs::Store &` and nothing larger, so a physics test does not
  have to stand a universe up. A world's tick calls these systems; they do not
  call it.
- **A vendor library.** Decision 3 is an exact analytic narrow phase written
  here. There is no physics engine behind this module and there is not going to
  be one.

## Nothing here reads a clock, a thread id or a pointer address

`v02v03v04.md` §2.4 and §3.5: same binary, same platform, same result. Four
concrete refusals, and each of them is a change that would compile and pass
every existing test:

- **No unordered container iterated anywhere in a system.** A lookup is fine; a
  walk is not, because the bucket order is a function of the allocator.
- **No wall clock.** The delta is `PhysicsStepSeconds(store)` - the world's
  fixed tick, or the fixed step of the world's own physics rate. A system takes
  no float argument precisely so nobody can hand it a frame time, and the clock
  in `Clock.hpp` is fed simulated seconds rather than wall ones for the same
  reason.
  `StageRecord` times a stage for the hook record and nothing else: no stage
  reads a record back. A stage's counts go through it too, never straight to
  `core::Metrics`.
- **No pointer address in a sort key, an id or a hash.** Addresses differ
  between runs under ASLR.
- **No thread id anywhere.** `EachParallel` partitions rows and each range
  writes only its own; a body that behaved differently depending on which
  worker got it would make the answer depend on the schedule.

**The pair sort is load-bearing and is not a tidiness measure.** The solver
adds contacts up in pair order, so contacts arriving in grid-walk order give a different trajectory for the same scene built two ways. `just
determinism` and `just replay-check` are the checks; they fail a long way from
here, which is why the sort is a documented property of `PhysicsWorld::Pairs`
rather than an implementation detail of `BroadPhase`.

## `Collider::Extent` means one thing, and `Shapes.hpp` is where it is written

Box half-extent per axis; sphere radius in X; cylinder radius in X and
half-height in Y. **Half, never full.** Reading it as a full extent produces a
world exactly twice the size and reads as a physics tuning problem rather than
as a units mistake.

Two rules follow, and both have a case in `tests/Shapes.cpp`:

- **A second reading of `Extent` anywhere is the change to refuse.** The AABB
  derivation and the shape's own definition must agree, and the test that pins
  it compares the two against each other rather than against a literal - so a
  literal that was updated on one side and not the other cannot pass.
- **The components a shape does not use are not read.** A sphere's `Extent.Y`
  is whatever the author left there. Deriving anything from it makes an
  ellipsoid out of a typo, and adding an ellipsoid is a change to
  `scene::ShapeKind` - which costs a narrow-phase pair against every other
  shape, which is what `Enums.hpp` means by calling the set closed.

**The world bound is exact per shape and not one oriented box for all three.**
A sphere does not grow when it turns and a tilted cylinder is narrower than the
box around it. The loose version is *correct* - a bound too large costs
candidates and never drops a contact - so it will pass every test that is not
looking for it, and it hands the broad phase a sphere 73 per cent too wide. The
direction that matters is the other one: a bound smaller than the shape drops
contacts and reports nothing at all.

## The index is built from `Collider`, and the design note says `Bounds`

`v02v03v04.md` §3.5 says the world AABB comes from `Transform` + `Bounds`. It
does not, here, and this is the departure recorded rather than left for somebody
to find.

`Bounds` is the extent a thing is **drawn** at and `Collider::Extent` is the
shape it **collides** as. They are the same number for a `MakePart` box and
nothing keeps them so. An index built from the first can be smaller than the
shape in the second, and a broad phase whose bound is too small drops contacts
silently - the exact failure `core::OrientedBoxBounds` was written to avoid.

Querying `<Transform, Collider>` also excludes anything that does not collide,
where every part has a `Bounds`.

Refuse a change back to `Bounds` that does not also explain what happens when
the two disagree.

## The grids size themselves unless the caller named a size

`spatial::HashGrid::DEFAULT_CELL_SIZE` is four metres because that is twice the
median extent of *this repository's* demo colliders. A world of bullets or a
world of buildings gets a grid tuned for something else, and the swing is large:
`engine.physics.bench.broadphase` puts four thousand colliders at 499 us with
two-metre cells and 179 us with eight-metre ones, for the same scene and the
same pair list.

Since v0.12 `SyncBroadphase` calls `spatial::SuggestCellSize` on the proxies it
is about to hand `Rebuild`, and the measured rows land on the hand-picked
optimum at every density - 22% off the default at four thousand colliders, 17%
at a thousand.

Four properties a reviewer should hold to:

- **It is speed and never behaviour.** The grid walk is exhaustive at any
  spacing, so the pair set is identical; only the number of cells examined
  changes. A change that made the answer depend on the spacing would be a bug in
  the index rather than a tuning decision, and `engine.spatial.hashgrid` pins
  the query answering the same set across a size change.
- **`PreparePhysicsWorld(store, 4.0f)` still means four metres.** A size at or
  below zero means "measure it" and a positive one means the author decided;
  `PhysicsWorld::CellSizeMeasured` is the flag and it is snapshotted, because
  the number alone no longer says which of the two a restored world holds. A
  parameter that is silently ignored is worse than one that is not there.
- **The two indexes are sized separately.** A scene's static geometry is walls
  and floors and its dynamic set is crates and characters; one spacing chosen
  for the union of them is chosen for neither.
- **The quantisation is the hysteresis and is not a rounding convenience.** A
  size computed exactly would differ every time a body was added and each
  difference costs a full rebuild; a power of two only moves when the scene's
  scale genuinely does, and `HashGrid::SetCellSize` returns without touching
  anything when the answer did not change. Refuse a change that drops either.

## Two indexes, because the grid is rebuild-only

`spatial::HashGrid` has no `Insert`, no `Move` and no `Remove`, and
`spatial/AGENTS.md` is explicit that adding one is a different data structure
rather than an extension. So the allocation table's "only re-insert what moved"
is **not a call this module can make** - it is a decision about what to hand to
`Rebuild`, and the answer `spatial/AGENTS.md` names is a second grid holding the
static proxies.

- **The dynamic index is everything with a `scene::Motion`**, rebuilt every
  tick. `MakePart` gives an anchored part neither `RigidBody` nor `Motion`, so
  static geometry is already a separate archetype and the split costs no branch.
- **The static set is everything else, and it is edited, not gathered again.** A
  still world costs nothing a tick, and one wall moved costs one wall. The bulk
  sits in a grid built whole; what came or moved since sits in a tree beside it
  (`spatial::ProxyTree`), and the grid skips the entries that left. When the
  loose or the skipped outgrow half the grid, the grid is built again over all
  of them. Every reader of the static set asks both.
- **A sleeping body is in the static set**, because `Publish` takes its
  `scene::Motion` away. That is the archetype move sleeping is built on, and it
  costs one edit for each body that drops out or wakes.

What to edit comes from two lists, and a reviewer should refuse a change that
removes either:

- `ecs::TakeMembership`, the entities that gained or lost a `Transform`, a
  `Collider`, a `Motion` or their place in this world. It covers every path rows
  come and go by, bulk ones included. When it has lost count, and when the
  number of still colliders held differs from the number the store has, the
  whole set is gathered afresh.
- the changed rows of `Transform` and `Collider` without a `Motion`, walked only
  when `Store::ChangeVersion()` moved. **The counter is what makes the property
  hold in a store whose dirty bits nobody clears**: a bare `Scheduler` never
  calls `ClearChanges`, so `EachChanged` alone would list the same rows forever.

**A consumer calling `Store::MarkAllChanged<Transform>()` every tick defeats the
counter**, because that claim covers the anchored rows too. The result is
correct and rereads every still collider every tick. That is why
`IntegrateMotion` does not make the claim, and it is the thing to check first
when `StaticPatches()` climbs with the tick count.

## `IntegrateMotion` loads no mass, and marks nothing changed

Two refusals that look like omissions:

- **No `RigidBody` in the query.** A platform, a projectile and a demo cube all
  move and none of them has a mass. Adding the term narrows the query to bodies
  that have one and loads three floats the arithmetic never reads - and it
  silently stops moving all three. The split between `scene::Motion` and
  `scene::RigidBody` exists for this one query.
- **No `MarkAllChanged<Transform>`.** See the section above: it would reread
  the static set every tick, forever. A consumer needing a replication delta
  out of an integrated world makes the claim in its own publish step.
  `mono.server`'s `Integrate` does it today and would have to carry it across if
  it ever defers to this system.

**Angular integration is real and the normalise is not optional.** A first-order
quaternion step leaves the rotation off the unit sphere and the error compounds;
a `CFrame` whose quaternion is not unit length *scales* what it transforms, so
the symptom is parts that slowly grow and nobody looks at the integrator.
Refuse a change that renormalises only past a threshold to save a reciprocal
square root - that is a data-dependent branch in the hottest loop of the tick.

## The steps are composed, not registered separately

`ecs::Scheduler` states that two systems in one phase have no ordering
guarantee. `SyncBroadphase` reading what `IntegrateMotion` just wrote is a hard
dependency, so `RegisterPhysicsSystems` adds **one system per phase** and calls
the steps in order inside it.

`v02v03v04.md` §3.5 lists them as separate rows in the same phase. That table
describes the steps, not their registration; relying on registration order
inside a phase is precisely what the scheduler's contract refuses. Each step
opens its own profiler span, so the overlay still separates them.

Refuse a change that splits them back into two registered systems in one phase
"because the table says so".

## How often the six run is the clock's business, not the tick's

`PhysicsClock` turns simulated seconds into whole steps of a fixed length, so a
world can solve at a rate of its own while its scripts and its characters stay
on the world's tick. `Rate` at zero follows the tick, which is what every world
in this repository is and what the module did before the clock existed.

Three things about the arrangement are deliberate:

- **It is fed simulated seconds, never wall ones.** `core::FixedTimestep` turns
  wall time into ticks and is the wrong tool here for §2.4's reason: the number
  of steps a recording produces must be a property of the recording.
- **A world stepping faster than it ticks integrates once in `Phase::Simulation`
  and finishes the rest inside `physics.contacts`.** Everything else in the
  simulation phase therefore still sees exactly one integration, as it did
  before rates existed. Splitting the extra steps across the two phases instead
  would run a bare integration with no solver behind it, which is a body through
  a wall on every other step.
- **`PhysicsStepSeconds` falls back to `Store::Time().Delta` when no step is
  running.** Every suite and benchmark here calls a step directly against a
  store nobody prepared, and the delta they mean is the world's tick. Refuse a
  change that makes the fallback an error: it would not find a bug, it would
  break sixty cases that are calling the function correctly.

The manifolds belong to a step and the **contact events belong to the tick**:
`NarrowPhase` clears the event list only on `FirstPhysicsStepOfTick`. Clearing
it per step would drop every contact that began and ended inside one tick, and
the faster the world was configured the more it would drop. The list therefore
accumulates across a tick's steps, so a pair that stayed in contact for three of
them contributes three `Persisted` rows. That is the honest reading - each step
did have that contact - and a consumer that wants one row per pair per tick has
to say so. There is no consumer outside this module's suites yet.

`character.step` (in `script`, running the Luau `StarterPlayer.CharacterController`)
and `character.pose` stay on the world's tick and are not stepped by this clock.
A character is input-driven kinematic movement rather than a solved body, and
the input arrives once per tick. Its root carries `scene::CharacterRoot`, which
`IntegrateMotion` and the continuous sweep skip; `MoveCharacter` is the only
thing here that moves it, and it writes nothing itself.

## The grain is measured and the default is wrong for this body

`INTEGRATE_GRAIN` is 384, from `benchmarks/Integrate.cpp` in the `bench`
preset, which puts the inline floor at 3072 rows. `Jobs::DEFAULT_GRAIN` is 4096
and, through `Jobs::MINIMUM_GRAINS`, would refuse to dispatch anything below
32768 rows - measured at twenty thousand entities that is about 97 microseconds
against 20 for the same body.

**A grain is a ratio between the cost of a row and the cost of a handover**,
and either side can move without the build noticing. At 1024 the floor sat at
8192 rows and at 512 it sat at 4096; against the lock-free `Jobs` handover the
4000 entity row ran inline at about three times its dispatched cost, so the
grain is 384. `docs/DEFERRED.md` D00012 is the
entry about that failure mode.

Changing it is a measurement, not an opinion, and the numbers in
`Integrate.hpp` are re-taken from that suite rather than adjusted to match a
new value.

## Every buffer is cleared and never freed

The pair, manifold and event lists and the candidate scratch all live on the
`PhysicsWorld` resource and keep their capacity across ticks - the allocation
table in `v02v03v04.md` names exactly these. A steady scene stops allocating
after its first tick.

Every one of them now has a producer. `BroadPhase` clears the pair list, **the
narrow phase clears the manifold and event lists in its own step** - the event
list there rather than in `Publish`, so a world whose narrow phase ran and whose
solver did not cannot hand a reader last tick's events as this tick's - and
`Solve` clears the body and row lists. A reviewer should refuse one that
reallocates per tick; `tests/Broadphase.cpp`, `tests/NarrowPhase.cpp` and
`tests/Solver.cpp` each pin their own.

**Two of them are not rebuilt from scratch, and both are deliberate.** The
impulse cache is double-buffered and swapped, because a tick both reads last
tick's answer and records this one. The resting list is *merged* rather than
rebuilt: a body that fell asleep on static geometry produces no candidate pair
at all, so it is not gathered, and an entry rebuilt from this tick's bodies
would lose it and wake it for nothing.

**They live in the store and not in a module-scope vector.** Rule 2 of the root
`AGENTS.md`: a module does not keep private state another module reads, and
every one of these is read outside the function that filled it.

## `Proxy::Id` in these grids is an index, not an entity

Both indexes carry the index into `PhysicsWorld`'s own proxy and record arrays.
That is what makes resolving a candidate's masks an array subscript instead of a
store lookup - the cost an index exists to remove, and the reason
`ColliderRecord` exists at all.

The grids are therefore **not reachable from outside this module**, and a change
that publishes one is a change that hands a caller a `RayHit::Id` that is
plausible and wrong. If a caller needs the entity, the answer is a function here
that resolves it, not a widened header.

## The contact normal has one convention and one place that flips it

**The normal points from `A` toward `B`, `A` is the smaller entity id, and a
contact point lies on `B`'s surface.** `ContactManifold` says so, and every one
of the six pair functions obeys the same rule expressed in shape order rather
than entity order: from the first shape toward the second, points on the second.

`ContactBetween` is the only function in the module that reorders a pair and the
only one that reverses a normal. That is not tidiness. The pipeline names its
two bodies by entity id and the pair functions name theirs by `ShapeKind`, and
the two orders disagree for half of all pairs - so a flip written into each pair
function is six chances to get it wrong, and getting it wrong in two of six
reads as objects occasionally flying apart rather than as a sign error.

Refuse a second flip site. Refuse a pair function that reports its points on the
first shape "because it was easier there": the relation
`pointOnA = pointOnB + normal * penetration` is what the one flip relies on, and
a pair that breaks it makes the flip wrong for that pair only.
`tests/NarrowPhase.cpp` pins both halves.

## The cylinder axis sets are finite, and a cylinder is not a polytope

A box is a polytope, so its fifteen face and edge-cross axes are provably the
whole set and box-box is exact. A sphere is analytic against everything, and so
is sphere-cylinder - a closest point on a cylinder is a clamp along the barrel
and a clamp across it. **The two remaining pairs are the ones with a stated
limit.**

A cylinder is smooth, so its minimum-penetration direction can point anywhere
and no finite list of axes is complete for it. The lists in `ContactPairs.cpp`
cover every contact the design names - cap on face, barrel on face, cap on cap,
barrel on barrel crossed and parallel, box edge on barrel, box corner on barrel,
box corner on rim, rim on rim, rim on wall - and stop short of a box *edge*
meeting a cap's rim obliquely.

The direction that failure runs in is worth knowing: `ProjectionRadius` is exact
for whatever axis it is handed, so a missing axis never invents depth. It can
only miss a separating axis, which reports a shallow contact between two shapes
that are in fact a fraction of a millimetre apart. **Widening the set is a
change with a case attached**, and narrowing it needs an argument about which
resting configuration stops working.

## One block descent solves every constraint, and its order is canonical

`Solve` gathers the bodies, orders them (`SolveOrder.hpp`) and runs an augmented
vertex block descent over them (`RigidBlocks.hpp`). A body's solve reads its
neighbours' velocities as they stand, so the order bodies are visited in is part
of the answer. Two threads visiting one island in whatever order they reached it
give a different result every run, and the run that differs is the one somebody
recorded.

What a reviewer should hold a change to:

- **The order comes from the scene alone.** Islands are numbered by their lowest
  body, colours are handed out greedily in body order, and bodies are sorted by
  island, then colour, then entity. Nothing there may read
  `Jobs::WorkerCount()`, a clock or an unordered container.
- **No two bodies of one wave share a constraint.** A wave's bodies are claimed
  by whichever worker gets there first, so this is the whole of the correctness
  argument. `tests/SolverIslands.cpp` asserts it directly, because a test binary
  may have too few workers for a race to show.
- **An immovable body joins nothing.** A floor every contact names would put the
  whole scene in one island. It is read and never written, which is also what
  lets two workers share one.
- **Which route an island takes changes no number.** `SOLVER_WIDE_ISLAND`
  decides between one worker and many walking the same list of steps.
- **The unknown is the velocity at the end of the step, and the pose follows
  it.** `Publish` moves a body by what the solve changed, so a pair that would
  have passed into each other ends the step touching. A body the continuous
  sweep stopped keeps the pose of its impact.
- **A load has a ceiling.** A body squeezed between two fixed things has no
  answer, and its rows push harder every step without `SOLVER_LOAD_LIMIT`.
- **Welded parts are one body** (`src/Assemblies.hpp`). The root carries the
  mass, centre and inertia of all of them; contacts and joints on any part act
  on it, only the surface is the part's own, and only the root is in the resting
  list. `BeginAssemblies` adds up the members' momentum, so a push on one part
  is a push on the whole. A root nothing may move, or a character's, keeps its
  own mass and holds the rest as if they were static. Refuse a pass that places
  a member from anything but its root's frame.
- **Welds that contradict each other are switched off as a set.** Keeping the
  ones reached first would make the answer depend on which was created first.
- **Bodies connected by joints are solved as one system** (`src/JointClusters.hpp`),
  exactly and in a canonical elimination order. Only locked rows are stiffened by
  it: a limit, a rope or a capped actuator has a bound, and the sweep finds it.
  A contact on such a body never pushes harder than its own mass asks while it
  recovers depth, or a link wedged into its support would gain energy from it.
- **A cluster keeps its factor from one sweep to the next** while its rows have
  hardly turned and what else holds its bodies has hardly changed (`Stands`).
  Refuse anything that stiffens or gives during a solve and that `HoldOf` does not
  count, or the sweeps answer with a factor that no longer stands for the bodies.
- **A joint's standing gap is no part of its geometry.** The rows of a joint found
  open hold the gap still and the settling sweeps close it (`JointShape::Gap`, and
  the turn `BuildJoint` takes out of a hinge). Rows that reach across the gap do
  work at every turn, and one torn joint then throws the whole chain.
- **A bent joint's angular row acts along the turn that changes its angle**
  (`TwistDirection`), not about the frame's axis. With two or three turns open
  those part as the joint bends, and a stop pushed about the axis does work: a
  ragdoll's arm held straight up throws the whole body.
- **What joints connect stops together** (`RigidSolverState::Jointed`). Refuse a
  sweep that stops or moves one body of such a set alone.

## `Store::Get` does not scale, and the narrow phase is what proved it

**Dispatching a loop of component lookups makes it slower, and it is not
marginal.** Both large read passes in this module were tried both ways on a
twenty-four thread machine, against ten thousand boxes:

| Pass | Serial | Dispatched |
|---|---|---|
| `Solve`'s body gather, seven lookups per body | 1375 us | 2977 us |
| `NarrowPhase`, two lookups per pair | 4.19 ms | 4.07 ms wall, **89.5 ms busy** |

The narrow-phase row is the one that says what is happening: twenty-four workers
each did twenty-one times the per-pair work a single thread does. Hoisting the
two lookups out of the dispatched body - changing nothing else - dropped worker
time to 3.67 ms and wall time to 349 us. Threads chasing the entity directory
into columns that are not the one before them contend rather than share.

**So the narrow phase stopped looking things up**, and that is the change rather
than the dispatch. It resolved a collider once per *pair* it appeared in - about
twenty-five thousand times for ten thousand colliders - where `SyncBroadphase`
had already read the same `Transform` and `Collider` for every one of them a few
lines earlier. `SyncBroadphase` keeps the placed shape beside each proxy now and
`BroadPhase` carries the proxy indices alongside the entities it emits, so a pair
is two array subscripts and the step touches no store at all.

The result, on the same scene: **4.19 ms to 0.34 ms**, with `SyncBroadphase`
going from 272 us to 350 us to carry the shapes. Most of that is the lookups
rather than the threads; the dispatch only started paying once they were gone.

**A reviewer should refuse a `Jobs::For` over a loop of `Store::Get` here**
without a measurement attached, however obviously parallel the loop looks. The
passes that are dispatched - the narrow phase, the manifold set-up, the body
location search, the impulse write-back - touch arrays this module owns and
nothing else.

**And refuse a change that resolves an entity in the narrow phase again.** It
would build, it would pass, and it would put the 89.5 ms back.

## The position correction is a second velocity that only moves positions

An overlap is unwound by a separate solve against `SolverBody::CorrectionLinear`
rather than by adding a Baumgarte term to the real velocity. Two reasons, and
the second is the one that bites:

- Folded into the real velocity, the correction is energy - the bodies leave the
  contact faster than they arrived, so a stack bounces.
- A box at rest then carries a permanent upward velocity of exactly one tick of
  gravity, because that is what the correction has to cancel. No sleeping
  threshold can tell that apart from a box that is genuinely creeping, and the
  threshold that could would be a function of the tick rate.

**It is translation only, and that is also deliberate.** A correction that turns
bodies has nothing damping it: the real solve never sees the rotation, so
nothing resists it, and a stack acquires a lean that grows every tick until it
slides apart. Measured on a six-box tower over four seconds, the angular half
costs 326 millimetres of drift against 40 without it. The price is that a
rotational overlap is pushed straight out rather than tipped out.

## Nothing here writes a `Transform` through `Store::Set`

`Publish` applies the position correction through the reference an `Each` hands
out, which `Store::Each` documents as a direct memory write. A write through
`Set` stamps the row, and `SyncBroadphase` reads those stamps to decide whether
*static* geometry moved - so a stamp left on a body that later falls asleep, and
therefore no longer has a `Motion` to exclude it from the static walk, is edited
every tick forever.

That failure is silent, it only appears once something sleeps, and the counter
that reveals it is `PhysicsWorld::StaticPatches`. Refuse a `Set<Transform>`
anywhere in this module.

## Nothing here reaches `PhysicsWorld` through `Store::Resource` directly

`Store::Resource<T>()` **registers `T` as a side effect of looking for it**,
under the compiler's spelling, because the resource table is keyed by
`ComponentId` and getting one means calling `Components::Of<T>()`. So asking an
unprepared world whether it has a `PhysicsWorld` is what gives the type the
wrong name, and the next `RegisterPhysicsComponents` aborts the process because
a type may not have two names.

The abort is the lucky outcome. `mono.server/include/server/Simulation.hpp`
names the other one: a component registered under the compiler's spelling
produces a snapshot a differently-spelling process cannot read, and nothing says
so at the time.

Every read goes through `PreparedWorld` or `PreparedWorldMutable` in
`src/WorldResource.hpp`, which answers "is this world prepared" with
`Components::Find` - a name lookup that registers nothing - before it makes the
typed call. **`PHYSICS_WORLD_COMPONENT` is the one spelling of the name**, used
by the registration and by that lookup.

It is worth knowing how this hid. It needs a read to happen *before* any
registration, so in a shuffled suite it fires on some seeds and not others: it
was first reported as an unreproducible flake, at three failures in sixty runs,
and each failure aborted a different case. The deterministic reproduction
against a build with the bug is

    test_physics --order decl "a query against a world with no physics
    resource finds nothing,an overlap tests the shape and not the bound"

and `tests/Pipeline.cpp` and `tests/Query.cpp` both assert the invariant
directly rather than leaving it implied by a suite that happens to pass.

**A query is the entry point that makes this reachable outside a test**, because
it is the only one a program can call before `PreparePhysicsWorld`. The systems
are guarded the same way anyway, and a reviewer should refuse a
`store.Resource<PhysicsWorld>()` anywhere in this module.

**One typed access in this module is still not behind that guard, and it is
`scene`'s to own rather than this module's.** `IntegrateMotion` names
`scene::Transform` and `scene::Motion` in its query, so calling it on a store
where nobody registered the `scene` types registers them under the compiler's
spelling. The audit is short enough to state in full: every other typed access
here - every `Get`, `Each`, `Has`, `CountMatching` and the `SurfaceTable`
lookup - sits after a `PreparedWorld` guard, and the two `Observe` calls sit
inside `PreparePhysicsWorld`, whose first line is the registration.

Three things make `IntegrateMotion` a different case from the one above.
`Store::Set<scene::Transform>` registers the type too, so any store that has a
transform to integrate has already resolved the name one way or the other;
`scene/Registration.hpp` already owns the rule and says to register before
anything uses it; and `RegisterPhysicsComponents` registers the `scene` types
before its own precisely so a caller preparing physics cannot mint them wrongly.

Closing it properly needs a primitive the ECS does not have: a
`Components::Registered<T>()` that reads the per-type slot and adopts nothing,
so a module can ask about a type it does not own the name of.
`Components::Find` cannot serve - it takes a name, and physics has no business
spelling `scene`'s. That is a change to `ecs`'s public surface and is not one
this module should make on its own.

## `scene::RigidBody::Sleeping` is gone, and sleeping is an archetype move

The table in `v02v03v04.md` says a `Sleeping` **tag moves the row to another
archetype**, so the query never visits it. `scene::RigidBody` used to carry a
`bool Sleeping` beside it, described in its own comment as what the tag was
"derived from" - two answers to one question, the same state twice, and
readable only by making the visit the tag existed to avoid.

**The field is removed and the solver owns sleeping.** Three parts to the
decision:

- **A tag would not have worked.** `ecs::Store` has no "without this component"
  query term - `SyncBroadphase` already records that fact - so a query for
  `<Transform, Motion>` matches the archetype that also holds a `Sleeping` tag.
  The row would still be visited, and the tag would deliver none of the benefit
  that made it better than a branch.
- **Losing `scene::Motion` is the archetype move that does work.** A sleeping
  body drops out of `IntegrateMotion`'s query and out of the dynamic half of the
  broad phase, with the components that already exist. It is genuinely static
  for as long as it sleeps, which is also true physically.
- **How long an awake body has been still lives in `PhysicsWorld::RestingList`**,
  sorted by entity. Once asleep its row moves to `SleepGroups`
  (`src/Islands.hpp`), found by id and listed by the set it sleeps in. **No step
  walks the sleepers**: a pass over all of them, or over the contacts they sleep
  with, is refused outside a surface table change and a gather of the whole
  static set. `PhysicsWorld::Sleeping` is the one reader outside the solver and
  exists for a debug view.

The rest of the step keeps the same promise, and a stage that breaks it shows up in
`just million-parts-bench`. What a stage needs of the still world it keeps in a
list fed by `ecs::TakeMembership`: the welds that hold something that can move
(`src/LiveWelds.hpp`), the sleepers a force was put on, the colliders that stand
for a mesh (`scene/content/ShapedColliders.hpp`). `AdmitPhysicsCount` charges for
asking how many rows there are, not for the rows. Buffers that grew for a crowd
are cut back once it sleeps (`PhysicsWorld::ReleaseSpare`).

Two consequences a reviewer should hold to. A body that fell asleep on static
geometry produces no candidate pair at all, so `Publish` does not report that
contact as `Ended` - the box did not leave the floor. It asks once whether the
pair may still touch and then puts it away (`src/RestingTouches.hpp`), where it
costs nothing and has no event, until one of the two is disturbed: refuse a new
way to end a contact between two bodies at rest that does not name one of them
in `RestingTouches::Released`. A part that came, went or gained a `scene::Motion`
is named by the store's membership journal already. And bodies that
fell asleep together wake together (`src/Islands.hpp`), in the step that disturbs
one of them, with the contacts and impulses they were holding each other up with.

Refuse a change that puts a sleeping flag back on a component, and refuse a
waking path that does not go through `SleepGroups::Disturb`: a set half awake
rests on bodies the solver cannot move.

## The general convex pair is GJK and EPA, and it does not replace the six

`src/ConvexQuery.hpp` is the distance function this file listed as absent until
v0.17, and it is what `SweepFastBodies` and any shape without an analytic pair
are built on. Four things a reviewer should hold to.

**It is not a replacement for box-box.** The six exact pairs are closed form,
cheap, and give a four-point manifold out of their own face clip. A change that
routes them through the general search "for consistency" is slower and less
accurate at once.

**`ProjectionRadius` is exact only because all three analytic shapes are
centrally symmetric**, which `ShapeSupport.hpp` states from the other side. A
convex hull is not, so feeding one to the separating-axis expression is a wrong
answer rather than a conservative one - and that is why a general shape has to
go through GJK instead of widening the axis search.

**Three of its four decisions are there because a plausible version was wrong,
and each is named in the code**: the search direction is normalised before it
reaches `SupportPoint`, because a sphere's support scales with the direction's
length; the distance search terminates against its own closest point rather than
against zero, because the zero test is the *intersection* form and returns the
furthest pair of features; and `MakeFace` refuses to reorder its vertices,
because the horizon walk depends on adjacent faces naming their shared edge in
opposite directions. `tests/ConvexQuery.cpp` checks the general answer against
the exact box-box pair over a sweep of placements, which is what found all
three.

**A minimum translation is not unique and the tests say so.** Two shapes
overlapping equally on two axes have two answers, and a pair overlapping
completely on one axis separates by pushing either way along it. A case that
demands one sign, or one axis where two are tied, is a case that will fail for
the wrong reason.

## A concave body is a set of hulls, and only `CompoundContact` knows it

`ShapeKind::Compound` is a mesh split into convex hulls by
`collision::BuildCompoundHull`. It has no support function: the furthest point of
a bowl says nothing about its hollow. `ContactBetween`, `SeparatedBetween`,
`ClosestPoints`, `PenetrationBetween` and the sweeps hand a pair that names one
to `src/CompoundContact.hpp`, which asks the question of the hulls near the
other shape and joins the answers. Hold a change to these:

- **One pair may have several manifolds.** A ball in the crook of two hulls is
  pushed two ways, and one averaged normal pushes it through both. They are
  adjacent in the list, at most `MAXIMUM_PAIR_MANIFOLDS`, and one touch: refuse
  a reader that takes a manifold for a pair.
- **The hull index is part of the contact feature.** Without it a point that
  moves to the next hull warm starts from another hull's impulse.
- **A sweep ranks hulls by where they stop the body**, not by first touch. A
  hull already touched is first at fraction zero and would hide the wall ahead.
- **A distance search may stop early.** `ClosestPoints(first, second, beyond)`
  returns a lower bound once the gap is known to pass `beyond`. Only a caller
  that throws such a pair away may pass it.
- **A pair is charged for the hulls that can meet** (`CompoundPairWork`), not for
  every hull of both. Charged for all, a heap of 250 bowls spends a tick's work
  several times over and the world stops.
- **A lone compound is an assembly.** Its centre of mass is the hulls', away
  from its frame, and an assembly is the only body that may have that. Mass and
  inertia come from the hulls as well, so pass the shape table to
  `scene::MassOf`.

## The queries are reads, and that is what lets a system raycast per entity

Every function in `Query.hpp` takes a `const ecs::Store &`, writes into a span
the caller owns, and keeps its scratch on its own thread. All three of those
are the same decision: the design expects a system that casts a ray per
entity, which means several workers holding one world's index at once.

Refuse a change that gives one of them a mutable store or moves the candidate
scratch onto `PhysicsWorld`. It would compile, it would be marginally faster,
and it would end parallel querying without anything failing to build. Rays,
overlaps, casts and nearest points have no candidate limit. What they can drop is
what the caller asked to bound: `QueryResult::Overflowed` and
`QueryRange::Overflowed` say that more was found than `MaximumResults` or the
span let them write. The occupancy, signed-distance and placement probes stop at
`QUERY_CANDIDATE_LIMIT` colliders and say their answer is incomplete.

**`PhysicsQueryParams` is the only filter.** Scripts, cameras, characters and
the engine fill in the same record, and `Admits` in `Query.cpp` is the one place
that reads it, before any exact shape is tested. Refuse a query that takes its
own mask or exclude list.

**Casts stop at the surface.** `ShapeCast` narrows the swept bound through the
index and then finds the first touch of the two shapes themselves. It reports
the point, normal and distance, and `StartsInside` for a shape that began in
contact. `ColliderHit::Approximate` marks the one case that is not exact. There
is no skin on a cast: shapes that stay a tenth of a millimetre apart miss. A
sweep over a mesh, here and in `SweepConvex`, walks the triangles along the path
with `collision::SweepTriangles` until the first touch, so no count of triangles
cuts it short. Only the contact path stops at `MAXIMUM_MESH_TRIANGLES`, and it
logs when it does.

**A batch is its single queries.** `RaycastBatch`, `RaycastAllBatch`,
`ShapeCastBatch` and `OverlapBatch` run the single query per entry over jobs,
`RAYCAST_GRAIN` at a time, and each entry writes only its own range of the
caller's buffer. The answers are the same bytes for any worker count, and
`tests/ShapeQuery.cpp` holds them to the single calls. Order within one answer is
distance, then the part's id (overlaps: the id).

## Wormhole riders move on the surface light takes

`Wormholes.hpp` installs three systems: `PlaceWormholeFrames`
(PreSimulation), `StepWormholeRiders` (PostSimulation, after the solver, as
`wormhole.ride`) and `TraverseWormholeCameras` (PreRender). A body steps on the
`wormhole` library's surface, so it goes where the lens showed it. Keep these:

- **A moving mouth's velocity comes from its `PreviousTransform`.** Every mouth
  is given one, so the next tick can tell how it moved. A body's velocity is
  taken relative to the entry mouth and given the exit mouth's on release, and
  a segment is captured against where the mouth was at the tick's start, so a
  moving mouth sweeps up what it passes.
- **Adoption covers every body a replica predicts.** The authority publishes
  each rider as `scene::WormholeRiding`. A replica adopts one as its own rider
  for a body it simulates, owns through `NetworkOwner`, or drives as its local
  character's root, so prediction continues through the throat instead of
  starting over.
- **Doorway frame boxes start 1 cm outside the opening edge**
  (`wormhole::FrameClearance`, or a tenth of the opening's inradius for a
  smaller one). A body resting on a floor flush with the opening sits a
  millimetre or so into it, and a frame face flush with the floor would stop
  it at the doorway.
- **A cross-world rider is not released here.** At the stand-in's flat sheet
  it is held at the throat's edge, and `script`'s `wormhole.transfer` seals it.

## One physics world per physics root

A world has one physics scene per physics root (`scene::PhysicsRoot`):
`Workspace`, and each `ViewportFrame` whose `PhysicsEnabled` property is true.
`scene::SyncWorldMembership` keeps the markers. It puts `PhysicsRoot` on the
roots and `PhysicsRootMember{Root}` on every instance below a physics-enabled
frame (the nearest one wins). Workspace's bodies carry no member row, so a world
without such a frame has the same archetypes it had before roots existed. A row
that is `OutsideWorld` and has no member row is inert (`scene::PhysicsInert`).

**Each root owns all of its state.** Workspace's state is the resources it
always was: `PhysicsWorld`, `PhysicsWorkBudget`, `JointState`. A frame root's
state is one `PhysicsRootState` in `PhysicsRootWorlds` (`src/RootScope.hpp`):
its own `PhysicsWorld` (indexes, pairs, manifolds, islands, solver arrays,
resting list, weld poses), its own budget, and its own joint anchors.
`SyncPhysicsRoots` adds a fresh entry when a frame becomes a root and drops the
entry when it stops being one, logging both. A snapshot carries none of it.
Sleep is a body's `Motion` taken away plus a record in its root's world, so a
body whose root changes (moved between roots, or its frame toggled off and on)
gets its `Motion` back from `SyncWorldMembership` and arrives awake. Without
that it would sit in the new world as static geometry. The frames share one list
of what changed among the still colliders (`TakeRootStatics`), taken once before
each step and filtered by each root.

**Every stage takes a `PhysicsScope`.** The scope names the root and points at
that root's state. A stage narrows each walk with `Scoped` (per archetype) and,
for a frame root, `InScopeRow` (per row, because all frame roots share the
member tag). A stage reads and writes only its own root's state and rows. The
overloads without a scope run Workspace's root, so a direct call, a test or a
benchmark works as before.

Refuse:

- **A stage that reaches `PreparedWorldMutable` or the budget resource
  directly.** It must use `scope.World` and `scope.Budget`. The store lookup
  always gives Workspace's state, and a frame root would then write
  Workspace's arrays.
- **A walk that keeps `Without<OutsideWorld>` alone.** Workspace's filter is
  `Without<OutsideWorld, PhysicsRootMember>`, so that a physics-enabled frame
  inside Workspace keeps its bodies out of Workspace's world.
- **A joint or weld that joins two roots.** `BeginAssemblies` and
  `GatherJoints` refuse it and report it once per joint
  (`ReportCrossRootJoint`). A row joining a simulated part to an inert one is
  refused without a report, as a part in storage always was.

**Stepping.** `physics.simulation` and `physics.contacts` run Workspace's root
first, then each frame root in entity id order, for every physics step the
world's clock owes. The clock and gravity are shared, read-only configuration.
A frame root's budget takes Workspace's limits each tick and counts its own
work. The moving-body window and the joint cap apply only to Workspace. A frame
root that runs out of budget stops stepping and logs why; Workspace goes on.
Every root's stages leave their own observation records, with `Root` 0 for
Workspace. Only the query record counts every root together.

**Queries.** `PhysicsQueryParams::Root` picks the world a query asks.
Null or Workspace asks Workspace's world, so every existing caller (scripts,
characters, cameras) still asks Workspace. `PhysicsWorldOfRoot` reads one
root's world. `BodyMotion.hpp` wakes a body in the world of its own root.

**Cost of one root.** With no physics-enabled frame, the only additions are one
more `Without` term per walk (decided per archetype, so free per row), one
`PhysicsRoot` count per tick in `SyncPhysicsRoots`, and a scope made per stage.
The budget pointer is now resolved once per stage instead of once per charge.
Measured in the `bench` preset (`engine.physics.bench.stepping`, best of four
interleaved runs, before and after the change): a tick of 1000 stacked bodies
took 53.3 µs both times, and 4000 stacked bodies 222 µs before and 229 µs
after, inside the run-to-run spread on a loaded machine. Queries and the
stage-only cases moved by less than 5 percent either way.

**What stays shared, and what separate processes or threads would need.** The
stages share the `ecs::Store`: each root reads its own rows, but the rows live
in one store, and `Publish` writes `Motion` and change marks to it. Gravity, the
clock and the work limits are shared read-only configuration. `scene::
CollisionShapes` (baked hulls and meshes) is shared and read-only during a step.
To step roots on threads, the structural writes in `Publish` (taking `Motion`
away from a sleeper, giving it back on wake) and `MarkChangedWhere` must be
deferred and applied on the owner thread after the roots join. The parallel
jobs inside each stage would also need their own pools or a pool that nests. To
step a root in another process, that process needs a copy of the root's rows
(transforms, colliders, bodies, joints, attachments) and the baked shapes it
names, and it must send back transforms, motions and contact events. The
per-root state already has no pointer into another root's state, so it can
move as it is.

## Not here yet, so do not add half of one

**An empty manifold list now means nothing touched.** It did not always: while
there was no narrow phase it meant nobody had looked, and both this file and
`PhysicsWorld` carried a warning saying so. The warning is gone because the gap
is, and `tests/PhysicsWorld.cpp` no longer holds the case that pinned it.

What is still absent:

- **Gravity.** This module applies none, and `scene::RigidBody` has no gravity
  scale: a world with no down should not have to switch one off. A host
  registers `scene::RegisterGravitySystem`, which turns the `scene::Gravity`
  row into acceleration in `PreSimulation`. Adding a gravity term here is a
  change to the design note first.
- **Speculative contacts.** Pairs separated by up to `SPECULATIVE_DISTANCE`
  (two millimetres, `NarrowPhase.hpp`) get a solver *row* that stops them at
  the surface if something else in the step pushes them together, and nothing
  else: no friction, no restitution, no warm start, no contact event. Refuse
  a change that lets a speculative row carry friction or report a touch: a
  private row that pushes sideways is a contact wearing a hat. Flush box pairs
  (face to face, zero gap) also get a speculative row, so a stack placed flush
  is held from its first tick instead of landing one layer per tick.
- **Waking.** The wake test reads the speed left after cached impulses, not raw
  gravity, so one tick of gravity on a resting body does not wake its sleeping
  support. `tests/SolverQuality.cpp` and `just physics-rigid-quality` guard it.
- **Joints.** Constraint rows (`src/JointRows.cpp`) are solved with the contacts
  in one descent, so a joint and a contact on one body cannot undo each other.
  A row's error is read where its bodies end the step and it points where the
  joint stands about halfway there, following them during the solve: held at the
  start of the step, a light chain with a heavy end tears itself apart. Welds are
  not rows; see the assemblies above.
- **Continuous collision between two *moving* bodies.** `SweepFastBodies`
  pairs each moving body against the full dynamic index through
  `spatial::ShapeCast`, in canonical index order. A still body never queries:
  every pair it forms names a moving partner, and that partner's query reports
  it - which keeps a still lower id covered against a fast higher one without
  walking every settled body in the scene. A pair naming two moving bodies is
  reported once, from the lower id. Candidates are filtered by relative reach
  including the cached angular term, both motions go through
  `SweepConvexMotion`, and events run through a deterministic time heap: a
  fraction transition schedules a fresh event against frozen neighbours and
  the stale initial event is dropped (`Reswept`), never reswept. Refuse a
  change that sweeps one body against the other's start pose and calls it
  conservative: relative motion is not a straight line in either frame, so
  that sweep misses exactly the cases it was added for. A dynamic pair is
  swept once it closes by more than `CONTINUOUS_PAIR_REACH` (1 cm) in a step,
  not only past half its thinnest extent as a body against a wall is, so a ball
  driven into a resting ball never ends more than a centimetre inside it.
  A pair that already touches at the start of the step is stopped
  `CONTINUOUS_TOUCHING_DEPTH` (2 cm) further in along its contact normal
  (the exact pair's, since GJK and EPA find none for a pair that only just
  touches), measured by linear closing speed only; a touching pair that is separating
  or closing slower, a resting body under gravity, is left to the solver.
  Before this a touching start had no closing speed, its bite was the whole
  step, and a ball pushed into the ball it rested against went through it.
  `tests/Behaviour.cpp` drives a fast ball into resting balls at 30, 60, 144
  and 240 Hz.
- **Impacts solved inside the step** (`src/ContinuousSegments.cpp`), for a body
  whose `CollisionDetection` is `Continuous`. Its island runs its events in order
  of time, then of the pair, on one worker. Each impact is solved with
  `ResponseOf`, the response a contact of `Solve` gets, and the body goes on for
  the rest of the step, for `CONTINUOUS_SEGMENTS` impacts at most. Refuse a
  second restitution or friction rule here, an unbounded walk, and a pair this
  cannot search that goes unswept: it falls back to the sweep and is counted
  (`ImpactFallbacks`). The solver moves such a body only for the share of the step
  it has left (`PlacedBody::Carried`), so what it was given here is not applied
  twice. Triggers stay discrete. A character stands still here, where
  `MoveCharacter` put it, and is bounced off like any kinematic body.
- **Lag-compensation rewind.** `replication::Rewind` keeps a history of
  positions. No query here runs against a past tick.
- **Cross-platform determinism.** Not promised, and §3.5 says to document it as
  not promised. Same binary and same platform is the guarantee.
