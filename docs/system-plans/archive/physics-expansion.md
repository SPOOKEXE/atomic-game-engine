# Physics expansion plan

## Goal

Expand the existing fixed-tick rigid-body pipeline into a complete gameplay
physics system. The finished system supports authored joints, driven mechanisms,
vehicles, ragdolls, named collision groups, reliable fast-body collision,
triggers, exact world queries, physical materials, and bounded destruction.

This is a behavioural plan. Performance experiments are listed under
[Optimisation candidates](#optimisation-candidates). A candidate enters the
delivery phases only after a release-preset profile names the scene, cost, and
crossover that justify it.

Physics remains one authority over body motion. Weld assemblies, general
constraints, character capsules, vehicles, and ragdolls must feed the same
pipeline. They must not introduce private integrators or write transforms after
physics has published its tick.

## Existing foundation

The engine already contains most of the storage and several important runtime
paths. Expansion starts by wiring and generalizing them.

| Existing piece | Current role | Required change |
|---|---|---|
| `scene::RigidBody` and `scene::Simulated` | Authored body properties and participation | Add explicit lifecycle operations and derived assembly mass data without storing solver state in scene components |
| `scene::Collider` | Exact shape, layer, mask, geometry, and trigger flag | Resolve named collision groups into its existing hot masks and add compound ownership rules |
| `scene::PhysicsProperties`, `scene::Surface`, and `SurfaceTable` | Density, friction, and elasticity | Done: combine modes, static friction, rolling resistance, conveyors and contact rules live in `SurfaceTable` |
| `physics::PhysicsWorld` | Per-world broadphase, manifolds, solver rows, sleeping, CCD counters, and rigid assemblies | Own transient joint rows, islands, break reports, query snapshots, and diagnostic counters |
| `IntegrateMotion`, `BroadPhase`, `NarrowPhase`, `Solve`, and `Publish` | Fixed-tick contact pipeline | Fold general constraints and lifecycle events into the same ordered step |
| `SweepFastBodies` | Conservative fast-body sweep before broadphase sync | Done: `Discrete`, `Swept` and `Continuous`, see [Continuous collision detection](#continuous-collision-detection) |
| `scene::Constraint` | Authored generic six-axis joint | Solve it with the contacts and preserve its one-component, many-class model |
| `scene::JointInstance` and `scene::WeldConstraint` | Legacy welds and rigid assembly projection | Migrate their runtime work into the common constraint and assembly preparation path |
| `physics::Raycast`, overlap queries, and `ShapeCast` | Allocation-free exact queries over current indexes | Done: `PhysicsQueryParams`, exact casts, all-hit and nearest-point queries, batches |
| Contact events | Deterministic began, persisted, and ended transitions | Done: `PhysicsWorld::Reports` and the script signals, see [Triggers and contact events](#triggers-and-contact-events) |
| `scene::NetworkOwner` | Expresses client simulation ownership | Make authority meaningful only after validation, correction, and revocation exist |

Before this plan, physics solved generic `Constraint` rows in a pass of their own
after the contacts were published, and projected rigid `Weld` and
`WeldConstraint` children from their root twice a step. A contact never felt a
joint, and a contact on a welded child never moved the assembly. The first
migration target keeps the public classes and solves all three in one place; see
[Solver decision](#solver-decision).

## Solver decision

Contacts, constraints and welded assemblies are solved together by one augmented
vertex block descent (AVBD, Giles, Diaz and Yuksel, SIGGRAPH 2025). It replaces
the sequential impulse solver, its split correction, its mass ratio cap and its
support pass.

How this version differs from the paper, each for a measured reason:

- The unknown is the velocity at the end of the step and a constraint is measured
  in metres per second, so a multiplier is an impulse and a penalty is a mass.
- Penalties follow the load: `mass + impulse / 0.2 m/s`, set from the warm
  started impulse. The paper's ramp from a fixed start needs many steps before a
  light box carries a heavy one.
- A body's sweep keeps the stiffness of a row that is off at the moment. Leaving
  it out let a light body dive through a contact and be thrown back, and the
  heavy stack gained energy without bound.
- A body starts from its velocity before gravity, not from last step's impulses.
  A light box between two large impulses turned a one percent error into a kick.
- Overlap that was there before the step is taken up by a settling sweep after
  the velocities are kept, so it moves bodies and adds no speed.

`rigid-quality` scenes, `bench` preset, 24 threads, 300 tick replay. The two
builds took turns on a machine with a load of 14 to 21, and each time is the best
of eight runs, of four for the three flat scenes. `gained` adds up every step on
which the bodies' height and speed together held more energy than the step before.
The old build does not report it. When both solvers last ran from one binary it
gained 3.1 J in the 16 high stacks and 48,300 J under the 1000 kg box.

| Scene | Solver | p50 ms | p95 ms | deepest overlap | drift | late mean speed | asleep | gained J |
|---|---|---|---|---|---|---|---|---|
| 256 boxes in 16 high stacks | impulses, 16 | 0.171 | 0.442 | 8.6 mm | 75 mm | 0 | 100% | |
| | AVBD, 15 | 0.003 | 0.293 | 0.7 mm | 0 | 0 | 100% | 9.4 |
| 1000 kg box on 1 kg stacks | impulses, 16 | 0.796 | 0.922 | 88 mm | 464 mm | 0.071 m/s | 67% | |
| | AVBD, 15 | 0.004 | 0.375 | 1.6 mm | 0 | 0 | 100% | 2,847 |
| Stacks thrown at a wall | impulses, 16 | 0.873 | 1.193 | 7.2 mm | | 0.759 m/s | 8% | |
| | AVBD, 15 | 0.441 | 0.667 | 7.5 mm | | 0.019 m/s | 43% | 33 |
| 2,000 boxes, 8 high | impulses, 16 | 0.086 | 0.110 | 2.2 mm | 10 mm | 0 | 100% | |
| | AVBD, 15 | 0.013 | 0.022 | 0.5 mm | 0 | 0 | 100% | |
| 8,192 boxes, 8 high | impulses, 16 | 0.429 | 2.237 | 2.7 mm | 11 mm | 0 | 100% | |
| | AVBD, 15 | 0.051 | 0.081 | 0.5 mm | 0 | 0 | 100% | |
| 20,000 boxes, 8 high | impulses, 16 | 1.097 | 5.484 | 2.7 mm | 11 mm | 0 | 100% | |
| | AVBD, 15 | 0.124 | 0.192 | 0.5 mm | 0 | 0 | 100% | |

A median with everything asleep is not solver time, it is the rest of the step. A
contact between two bodies at rest is asked about once and then kept, so what is
left of it is its event: 6,220 of them take 12 us, and 404 us when each was asked
again every step.

Four contact points are worked at once, in the same order as one by one, so the
answer is the same to the bit. On one thread the solve stage of the wall impact
takes 0.35 ms a step that way and 0.57 ms one point at a time.

The 1000 kg box makes no energy. The total never rises above where it began, and
ends 3,527 J below. The load reaches the ground through 15 boxes of 1 kg over five
steps, in which the heavy box sinks 34 mm and gives up 5,128 J. Then it comes back
up at 0.21 m/s at most, twice, which is 2,350 J of the 2,847, and the rest is
overlap being taken up without speed. It is what fifteen iterations leave undone:
30 gain 512 J and 60 gain 63 J, for two and four times the solve. Starting a
struck contact from less than last step's impulse made it worse, 3,800 to 9,800 J,
and so did rows twice as stiff (10,700 J) or half as stiff (4,000 J).

The same two solvers in whole `release` servers, interleaved, best of four runs.
The old server is the build from before this work, so the difference also holds
every other change made since. Single runs on this machine differed by a factor of
two or more, so read these rows as "no slower by much", not as percentages.

| Scene | Ticks | Solver | p50 ms | p95 ms |
|---|---|---|---|---|
| `JointChainStress` | 300 | impulses | 8.56 | 15.8 |
| | | AVBD | 9.68 | 17.1 |
| `StressPhysics` | 200 | impulses | 62.8 | 97.0 |
| | | AVBD | 52.8 | 80.0 |

## Physics roots

Implemented in v0.26. Each physics root has its own physics world: `Workspace`,
and each `ViewportFrame` whose `PhysicsEnabled` property is true. Bodies in two
roots never touch, and a joint or weld between two roots is refused with a
warning. Every pipeline stage takes the root it works on (`PhysicsScope`), and
every query takes the root it asks (Workspace by default). A frame root's state
is created fresh when the frame becomes a root and dropped when it stops. The
design and its rules are in `mono.engine/physics/AGENTS.md`, "One physics world
per physics root".

The roots step one after another on the world's thread today. No root reads or
writes another root's state, so a later change can step roots on threads or in
separate processes. That change needs these things first:

- Defer the structural writes `Publish` makes (taking `Motion` away from a
  sleeper, giving it back on wake) and its change marks, and apply them on the
  owner thread after the roots join.
- A job pool that nests, or one pool per root, for the parallel work inside
  each stage.
- For another process: a copy of the root's rows (transforms, colliders,
  bodies, joints, attachments) and of the baked shapes they name, and a way to
  send back transforms, motions and contact events.

Shared today, and read-only during a step: the world's gravity, the physics
clock, the work limits, `scene::CollisionShapes`, and `scene::FittedShapes` (the
baked shapes placed and sized as each part's mesh is drawn).

## Non-negotiable rules

1. The ECS owns authored, saved, and replicated facts. `PhysicsWorld` owns only
   transient indexes, caches, accumulated impulses, sleeping state, and reports.
2. Simulation advances only on the fixed physics step. Presentation may
   interpolate published transforms but may not feed a later result into an
   earlier tick.
3. Every iteration with visible effects has a canonical order. Entity ids,
   stable names, and explicit sequence numbers break ties.
4. A name crosses a file, process, or network boundary. Dense group bits,
   solver indexes, body slots, and island indexes stay local to one process.
5. No pointer crosses a world boundary. Portal and streaming integration use
   copied descriptions or messages.
6. Scene stores data at L7. Physics at L8 reads and writes permitted scene rows.
   Script, replication, Studio, and product code consume physics through their
   own higher-layer adapters.
7. One body has one motion authority per tick. A character controller,
   constraint drive, vehicle input, or network owner contributes intent or
   impulses to physics rather than running a competing integrator.
8. Parallel work must join inside the same physics step. The output must not
   depend on worker count, job completion order, or wall-clock timing.
9. All untrusted counts, forces, speeds, query sizes, and authored graphs are
   bounded before allocation or simulation.
10. No feature is complete until its old path is removed, its save and wire
    policy is named, and its release-preset cost is measured.

## Body and assembly model

### Body kinds

Keep the current dynamic, kinematic, and static distinction.

- A dynamic body integrates forces and responds to contacts and constraints.
- A kinematic body follows an authority-authored target
  (`physics::SetKinematicTarget`, reached by the end of the next step) and
  contributes velocity at contacts. It has infinite effective mass in the solver.
- A static body has no per-tick motion row and changes only through an authored
  structural edit.

Changing body kind is an owning-thread mutation committed at the structural
barrier. It wakes the complete connected island, invalidates cached manifolds,
updates the correct broadphase index, and clears stale accumulated impulses.
It never leaves the same body in static and dynamic indexes for one tick.

`RigidBody::Mass` remains the solver input. Density-derived mass is resolved by
the existing scene rule when authored physics properties or collider dimensions
change. Mass must be finite and greater than zero for a dynamic body. Invalid
script values are rejected at the setter rather than repaired inside the hot
solver loop.

### Compound bodies and rigid assemblies

A rigid assembly has one canonical root, one integrated linear and angular
state, and any number of collider-bearing child parts. Its mass, centre of mass,
and inertia tensor are derived from all active child colliders in root-local
space, at the start of every step. Nothing is cached, so nothing can go stale
when a part, collider, mass property or rigid edge changes.

The canonical root is selected deterministically: a part nothing may move first
(anchored, kinematic or a character's root), then the lowest entity id in the
connected component. A root selection is process-local derived state and is never
saved.

Rigid links still preserve authored part transforms. The runtime must not
project every child independently before and after contact solving. Contacts on
any child resolve against the assembly body, then one publish pass derives all
child transforms from the solved root pose.

Cycles in rigid links are accepted only if their authored relative transforms
agree to 5 mm and 0.01 rad. Invalid cycles are disabled as a complete
set and produce one bounded diagnostic. Silently choosing one contradictory
edge would make the result depend on traversal order.

### Lifecycle and sleeping

Physics exposes explicit owning-thread operations for:

- wake one body, and with it everything it slept with (`SetSleeping`)
- apply force, torque, impulse, angular impulse, and impulse at position
- set linear and angular velocity
- set a kinematic target
- teleport a body or assembly (`Teleport`)

They are in `physics/BodyMotion.hpp`, and each states whether it wakes the
target. A body woken by one wakes its whole island when the next step begins. A
teleport forgets the contacts and their impulses and wakes what slept against the
part; the sweep reads only the motion of the step under way, so there is no CCD
history to clear. A read-only query never wakes anything.

Sleeping remains solver-owned. An authored `Sleeping` component would duplicate
the fact and force sleeping bodies back into ordinary ECS scans. The solver
tracks rest time, speed thresholds, force changes, and connected-island state.
An island sleeps as a unit, with the contacts and impulses it held itself up
with, and wakes as a unit in the step that disturbs it. A woken stack is therefore
solved at once as if it had never slept (`src/Islands.hpp`).

Static and sleeping bodies perform no integration. They remain queryable and
may still generate a wake when an awake body, moving kinematic body, changed
constraint target, or explicit operation reaches them.

## Constraints and joints

`scene::Constraint` must register before `ecs::Components::Seal()`. A world
that first encounters a saved constraint after startup must be able to load it;
the physics implementation may be unwired while its authored storage is already
part of the world format.

### One six-axis representation

`scene::Constraint` remains the authored representation. Its two attachment
frames define three linear and three angular axes. Each axis is locked, limited,
or free. Drives use the same axes, target frame, stiffness, damping, force cap,
and torque cap.

The registered classes remain presets over that representation:

| Public class | Axis setup |
|---|---|
| `BallSocketConstraint` | Linear axes locked, angular axes free or limited |
| `HingeConstraint` | One angular axis free or limited, all other axes locked |
| `PrismaticConstraint` | One linear axis free or limited, all other axes locked |
| `CylindricalConstraint` | One linear and matching angular axis free or limited |
| `RopeConstraint` | Distance limited on extension with no compression row |
| `SpringConstraint` | Soft limited or driven linear axis |
| `Weld` and `WeldConstraint` | All six axes locked, eligible for rigid assembly folding |

There is no runtime `Kind` switch beside the axis modes. Class construction
copies safe defaults and the visible properties remain the source of truth.

### Prepared joint rows

At the start of each physics step, gather enabled constraints in entity-id order.
Resolve attachments, their owning assembly bodies, and local frames once. Reject
missing, destroyed, cross-world, or self-referential endpoints before row
generation. A null second endpoint means the fixed world frame.

Each active axis produces one row of the shared descent:

- a locked row holds the error where the step began and takes the rest up in the
  settling sweeps
- a limit row exists only near its stop, on that stop's side
- a motor row asks for a velocity, a servo row for a position no faster than
  that, both with a finite impulse cap, and neither asks for anything past a stop
- a spring row is stiffness and damping, implicit once it is stiff for the step

A motor at speed zero is friction: it resists motion up to its cap.

Angular error uses a representation with a documented shortest-arc rule.
Singular configurations must choose a stable fallback axis from attachment
space rather than from floating-point noise.

Warm-start impulses live in a sorted cache keyed by constraint entity and axis.
They are dropped when endpoints, modes, limits, target or actuator change, and
scaled when the step length does. The cache never reaches snapshots or
replication.

### Joints solved whole

Solving one body at a time does not carry a load down a long chain in any number
of sweeps a step has. The bodies joints connect are therefore one system, solved
exactly in every iteration by block elimination in double precision
(`src/JointClusters.hpp`). The order couples the fewest pairs first: a chain or a
ragdoll adds none beyond its joints, a ladder or a net a few. A set that would
couple one body to more than `SOLVER_CLUSTER_FRONT` (16) others is swept like
everything else. An island only such joints hold needs five iterations instead of
fifteen, which only follow the bodies as they turn. Contacts on a jointed body
stay rows of the sweep, and one with another body of its own set is counted twice
as stiff, because both answer it at once.

A joint found open, because a script moved a part or a blow tore it, holds the gap
still and closes it at the correction speed. The gap is no part of the lever its
rows push through, and a hinge bent out of line is read from where it stands.
Counted in, a chain torn one metre open gained 4,000 J in a step. The continuous
sweep stops a jointed set whole, at the first impact any of it has, and leaves two
bodies of one set to the narrow phase. Stopped alone, a link of a whipping chain
tore its joints open by a whole step's motion.

The scenes of `tests/fixtures/JointQuality.hpp` (`just bench suite.engine.physics.bench.rigid-quality
only=chain` and `only=net`), `bench` preset, one thread, ten simulated seconds at
60 Hz unless the row says otherwise, fastest of five runs taken in turn on one
machine. `gap` is how far a joint opened. The impulse solver ran its joints in a
pass after the contacts.

| Links of 1 kg | Solver | worst gap | mean gap | energy gained | ms per step |
|---|---|---|---|---|---|
| Chain of 8 | impulses | 0.21 m | 8.3 mm | 40 J | 0.027 |
| | AVBD | 0 | 0 | 0 | 0.030 |
| Chain of 32 | impulses | 2.5 m | 42 mm | 3,431 J | 0.079 |
| | AVBD | 0.06 mm | 0 | 0 | 0.092 |
| Chain of 128 | impulses | 11 m | 0.43 m | 278 kJ | 0.30 |
| | AVBD | 0 | 0 | 0 | 0.35 |
| 32, the last 100 kg | impulses | 7.0 m | 0.54 m | 231 kJ | 0.085 |
| | AVBD | 0 | 0 | 10 J | 0.094 |
| 16, the last 1,000 kg, 30 Hz | impulses | 301 m | 11 m | 1.3 MJ | 0.045 |
| | AVBD | 2.2 mm | 0.75 mm | 0 | 0.053 |
| 16, the last 1,000 kg | impulses | 327 m | 12 m | 5.8 MJ | 0.048 |
| | AVBD | 0.4 mm | 0.13 mm | 36 J | 0.050 |
| 16, the last 1,000 kg, 120 Hz | impulses | 6.2 m | 0.89 m | 2.0 MJ | 0.044 |
| | AVBD | 0.1 mm | 0.02 mm | 1,508 J | 0.047 |
| Net of 4 by 4, 50 kg in it | impulses | 0.39 m | 52 mm | | 0.06 |
| | AVBD | 0.4 mm | 0.01 mm | | 0.09 |
| Net of 8 by 8, 50 kg in it | impulses | 1.0 m | 44 mm | | 0.22 |
| | AVBD | 0.5 mm | 0.01 mm | | 0.52 |
| Net of 12 by 12, 50 kg in it | impulses | 2.7 m | 60 mm | | 0.56 |
| | AVBD | 1.1 mm | 0.02 mm | | 1.6 |

A gap of 0 is under 0.05 mm. The last chain began with 153 kJ, so what it gained is
one percent of that. A chain costs 5 to 20 percent more than it did and a net two to
three times as much, for joints that hold.

Factoring is the largest part of a net's cost, at 4,400 products of six by six blocks
a sweep for the net of twelve by twelve, so a cluster keeps its factor while it still
stands (`SOLVER_FACTOR_TURN`). That, kernels that stay in registers and levers worked
out without the angles no row reads took that net from 3.5 to 1.6 ms and the chain of
128 from 0.53 to 0.35. What is left of the difference is the sweeps: knots that touch
as the net folds need all fifteen, and a net with no contacts needs five.

### Motors, servos, and limits

`Constraint::LinearActuator` and `AngularActuator` choose a motor or a servo for
the joint's own axis, beside the target velocity each runs at. They take the place
of the spring there. There is no second motor component.

All motors and servos have finite force or torque caps. Limits define lower and
upper bounds in attachment-local units. A joint whose lower bound is above its
upper one is held midway between them, so a script may set the two in either
order. A limit may expose restitution and contact distance, but only after tests
prove a single global slop is insufficient.

Drive targets are inputs to the fixed tick. A Studio preview may scrub them,
but runtime script writes take effect at the next mutation barrier. This keeps a
drive from changing halfway through island solving.

### Breakage

Constraints may opt into finite break force and break torque. The solver adds up
each joint's linear and angular impulse over the step, divides by the step length,
and compares after all iterations. A break decision therefore cannot remove rows
midway through a solve.

Broken constraints become disabled through a deferred owning-thread mutation, in
the same step: `Enabled` goes off and `Broken` on.
Physics emits one ordered break report containing the constraint entity, both
endpoints, measured force and torque, the tick and the physics step in it, and
which of the two loads broke it. The authored instance is
not destroyed automatically. Scripts may repair it, by setting `Enabled`, or
destroy it later. `physics::JointBreaks` reads the tick's reports and
`physics::JointLoadOf` what a joint is carrying now (`physics/Joints.hpp`).

Break thresholds are authoritative and server validated. Clients may predict a
visual break, but the replicated `Enabled` state and event sequence settle the
result.

## Solver islands and bounded parallel work

Build islands from awake dynamic bodies, contacts, and active non-rigid joint
edges. Kinematic and static bodies constrain an island but do not merge two
otherwise independent dynamic islands through a shared immovable body.

Island construction and solving follow a canonical order:

1. gather bodies by entity id
2. gather contact and joint edges by stable key
3. union connected dynamic bodies with deterministic tie breaking
4. sort islands by their lowest body id
5. solve rows within each island in canonical row order
6. publish island results by body id

Independent islands may run on workers. Each job writes only its island's body
and row ranges. The owning thread joins all work before publish. No atomic
floating-point accumulation and no shared work-stealing order may affect the
answer.

Small islands are grouped into whole tasks, and an island of at least
`SOLVER_WIDE_ISLAND` constraints is solved by colour waves across the workers.
Both walk one list of steps, so the route changes no number, and the measurements
are beside the constants in `physics/Solver.hpp`. One cluster of joints is never
split, so a single chain of thousands of links is serial.

Expose counters for island count, largest island bodies, contact rows, joint
rows, serial rows, worker time, join time, and sleeping islands. These counters
describe why a scene is slow without steering runtime decisions.

### Search, then apply

Every per-body stage that only reads shared state runs on workers, writes into
the body's own slot, and is then applied or merged on the owner thread in row
order. The merged arrays and event lists are the ones a serial walk builds, so
recordings stay byte-identical (checked on Cube and StressPhysics).

- Continuous collision: the body gather, the static and dynamic queries with
  their sweeps, and the swept-body apply. Work units come from one shared
  reservoir and are charged once.
- Broad phase sync: the dynamic grid fill writes rows in place when no
  client-local collider filters the walk.
- Solver: bodies the archetype walk misses load in grains of 1024.
- Publish: the correction write, and each manifold's `CanTouch` flags before the
  serial event merge.

The time-of-impact event heap stays serial because each event depends
on the ones before it.

StressPhysics, release, minimum of three runs over ticks 100 to 300, before and
after: `physics.continuous` 51.4 to 9.7 ms, `physics.index-dynamic` 7.7 to
5.3 ms, `physics.solve-bodies-fallback` 3.4 to 0.7 ms, `physics.simulation`
63.1 to 18.7 ms per tick.

## Collision groups and filtering

Done. `mono.complexsims/suites/physics/tests/PairFilter.cpp` holds the order and `scene/tests/CollisionGroups.cpp`
the lifecycle.

### Named authoring, dense runtime masks

Each world holds one `scene::CollisionGroups` resource. Authors and scripts use
stable group names. The registry resolves them to dense local bits used by the
existing `Collider::Layer` and `Collider::Mask` checks.

The registry stores a symmetric collision matrix. Setting whether `Characters`
and `Projectiles` collide changes one authoritative relation, invalidates
affected contact pairs, and wakes affected dynamic bodies. Pair filtering never
performs a string lookup in the broadphase.

Unknown names fail clearly on authoring calls. Deleting a group moves its
colliders to `Default` in one deterministic transaction. The matrix is part of
the world document and replicates, both by name.

There are at most 32 groups, the width of `spatial::LayerMask`. Increasing that
limit is a save and hot-layout change, not a UI-only edit.

### Pair exclusions

Two parts of one assembly never collide. Direct pair exclusions live in a sorted
resource keyed by ordered entity pair, at most 16,384 of them
(`physics::SetPairExcluded`, `PhysicsService:SetPartsCollidable`). They are not a
`NoCollisionConstraint`, because collision filtering is not a solver joint. An
exclusion leaves when either part is destroyed. A snapshot holds it and a world
document does not.

Constraints may request endpoint collision through one authored flag. The
filter resolves this before narrowphase and invalidates the pair when the flag
changes.

Filtering order is fixed: lifecycle validity, same assembly, direct exclusion,
group matrix, mutual layer masks, then trigger or solid narrowphase.
`physics::DiagnosePair` and `PhysicsService:GetPairFilter` name the filter that
decided.

## Continuous collision detection

### Modes

`BasePart.CollisionDetection` (`scene::RigidBody::Detection`) says how a dynamic
body is checked between two steps. It is saved, replicated, shown in Studio's
properties, and reachable from Luau and JavaScript:

- `Swept`, the default and what an older save reads as: the conservative sweep
  holds the body at what it would have passed, and the solver bounces it in the
  same step from there.
- `Discrete`: only overlaps at the end of the step. What meets it may still be
  swept, so a swept platform does not pass through it.
- `Continuous`: each impact is solved at the moment it happens and the body goes
  on through the rest of the step. Opt-in, for small, fast or fast-spinning bodies.

Kinematic bodies are always swept. A character's root stands where its own step put
it, and only `Continuous` bodies are checked against it. Triggers report what
overlaps them at the end of a step.

### Time-of-impact rules

`src/TimeOfImpact` finds the first impact of two moving shapes by conservative
advancement along a held axis, with rotation bounded. It covers sphere, capsule,
cylinder, box, hull and compound pairs. A mesh, which is what terrain collides as,
is met through the triangles its own tree gives for the path, from either side. A pair it cannot
search (a mesh against a mesh), a body with a joint and an advance that does not
settle go to the conservative sweep and count in `ImpactFallbacks`.

`src/ContinuousSegments` runs each island's impacts on one worker, in order of time
and then of the pair:

- one response for both paths: `ResponseOf` gives an impact the friction,
  restitution, conveyor and one-way answer a contact of `Solve` gets
- at most `CONTINUOUS_SEGMENTS` (8) impacts a body a step, and none once less than
  `CONTINUOUS_MINIMUM_MOTION` (1 mm) of the way is left
- a body still under way after its last one is held there and counts in
  `ImpactClamps`
- a weld assembly moves and turns as one body; what joints connect stays with the
  sweep and stops as one set

Everything runs inside the one fixed step and joins before `SyncBroadphase`. The
pairs solved are kept as `SweptContact`, and `Publish` reports them with the
ordinary contacts: one began, persisted or ended transition a pair, in pair order,
with the impulse of every impact of the step.

`PhysicsWorld::PathTurns` keeps where each body was stopped or turned. A wormhole
follows it, so a ball that flies in, hits a wall behind the mouth and is back
outside by the end of the step still went in.

### What it costs

400 planks (1.6 by 0.08 by 0.5 m, 217 m/s, spinning at 100 rad/s) at panes 10 cm
thick, four steps, how many stood behind their pane after each:

| Mode | Behind the pane | Stopped by the sweep | Impacts solved |
|---|---|---|---|
| `Discrete` | 265, 317, 332, 336 | 0 | 0 |
| `Swept` | 0, 0, 5, 10 | 982 | 0 |
| `Continuous` | 0, 0, 0, 0 | 0 | 1,068 |

The few `Swept` loses had already hit: they tumble on while still touching the pane,
where the sweep lets a contact sink a little each step.

The continuous step alone for 4,096 bodies that each meet a wall of their own
(`just bench suite.engine.physics.bench.continuous`, `bench`, Ryzen 9 9900X, 23 workers, median of six
runs on a shared machine): balls 195 us swept and 366 us continuous, boxes 202 and
405. Solving an impact inside the step costs about as much again as the sweep.

A world that leaves every body on `Swept` pays nothing for the modes. Instructions
per step on one worker, before and after they were added: 4,000 boxes in stacks 60.1
and 58.8 million, 4,000 fast bodies 110.1 and 110.3, and 16,000 settled bodies 271.3
and 269.4.

`CollisionModes.luau` fires the same shots at the same pane under all three modes.

## Vehicles

Vehicles are compositions of ordinary bodies, constraints, contact materials,
and a vehicle controller. Physics does not gain a separate vehicle integrator.

The first supported vehicle is a wheeled chassis with:

- one dynamic chassis assembly
- hinge or cylindrical wheel constraints
- suspension drives with travel limits, stiffness, and damping
- wheel motor torque and brake torque
- steering targets on front wheel axes
- per-wheel contact state and slip data
- a bounded `VehicleIntent` sampled on the fixed tick

`VehicleIntent` contains steering, throttle, brake, handbrake, and a monotonic
sequence. Player input, bots, scripts, and replays may produce it. The vehicle
does not store a player reference.

Begin with physical wheel bodies because they exercise the same constraint and
contact stack shipped for every other mechanism. A later raycast-wheel mode may
be added for high vehicle counts, but it must expose compatible suspension and
contact results and must be justified by a release profile.

Tracked vehicles, hover vehicles, boats, and aircraft are not separate solver
types. They may add controllers that apply bounded forces to ordinary bodies.

Network authority for a vehicle covers its complete constrained assembly.
Ownership cannot be split wheel by wheel. The server validates speed, force,
possession, and divergence, and may revoke authority atomically.

Built. `scene/vehicles/Vehicles.hpp` holds the parts: a `VehicleController`
names the chassis, and every `WheelConstraint` whose `Attachment0` is on the
chassis or on a part welded to it is one of its wheels. A `WheelConstraint` is a
`Constraint` with the axle free about X and 0.2 m of sprung travel on Y, so the
suspension is the joint solver's and the tyre is an ordinary contact. Each step,
`physics/src/Vehicles.cpp` turns the controller's `VehicleIntent` into each
wheel's steering (Ackermann about the unsteered axle) and motor speed and torque,
and writes `WheelState` after it: ground, contact, compression, load, spin and
slip. Nothing else moves a body.

`VehicleIntent` is held through one lease at a time, a player, a bot, a script or
a replay, as a character's is. A `Seat` on the chassis gives a sitting
character's walking intent to the car (`scene/vehicles/Seats.hpp`); a script
drives with `VehicleController:Drive` and `:StopDriving`. The same commands give
the same car the same motion whoever writes them.

Authority is whole: `scene::SetNetworkOwner` on any part hands over every part
joined to it, or refuses. On the server, `physics::OwnedStateGuard` judges each
claimed assembly before the step: speed, acceleration, divergence from where the
server had it, and joints pulled apart. A bad claim is put back whole; too many
in a row, or a player who no longer drives, and the server takes the car back.

A client simulates what its player owns and nothing else. After each move it
sends, `physics::StepOwned` steps those bodies alone against everything else held
still, with the same solver and the keys of that move, and the client sends the
rows they end with. The car and the driver on it are drawn from that step, so
steering answers on the next frame. A row that comes back is the client's own
claim when it lies within a metre of where the client had that body in its last 64
steps, and is ignored; any other is the server overruling it, and the whole
assembly takes the server's rows. A character's root is never stepped this way:
the server places it from its player's intent.

`VehicleIntent` and `WheelState` are not replicated. A client that does not own
the car sees its bodies move and reads zeros for the wheel state.

Raycast wheels stay out. No release profile asks for them: 64 cars on physical
wheels step in 58 us driving and 14 us parked (`just bench suite.engine.physics.bench.vehicles`).

Two things this plan does not ask for, so nothing does them:

- Buoyancy. A boat is a controller that pushes ordinary bodies, and fluids are a
  non-goal here. It wants a query for the water volume a body is in first.
- Braking a car whose driver gets out. The controls go neutral, so it coasts,
  slowed by `CoastTorque` at every wheel. A game that wants it parked raises that
  or holds the handbrake with `VehicleController:Drive`.

`DrivingRange.luau` has a car to walk up to and drive, and one a script drives
round a circle.

## Character ragdolls

The character plan keeps the default upright character on one kinematic capsule.
Ragdoll is an explicit controller switch, not a permanent second set of active
bodies.

Entering ragdoll performs one fixed-tick transaction:

1. freeze the last authoritative pose
2. disable capsule motion and solid contact response
3. activate a bounded set of limb bodies at the frozen bone transforms
4. connect them with ball, hinge, or limited six-axis constraints
5. transfer root linear and angular velocity to the ragdoll bodies
6. switch animation output to read-only or additive presentation
7. publish the ragdoll state and revision

The ragdoll rig description names bones, collider shapes, mass fractions,
joint limits, and self-collision groups with stable names. It contains no player
data. NPCs, bots, artificial characters, and player-owned characters use the
same path.

Recovery waits for a bounded pose-validity test. It finds a legal capsule pose,
projects the visual rig toward the recovery animation, transfers aggregate
ragdoll momentum to the capsule, disables limb simulation, and resumes the
character controller at a fixed-tick boundary. Failure to find room leaves the
character ragdolled rather than teleporting through geometry.

Player respawn, camera, possession, and input routing remain in `Players` and
client bindings. Physics reports the bodies and character state only.

Built. A `RagdollController` under a character's model (`Active`, `AutoRecover`,
`MinimumTime`, `RestSpeed`, `Mass`; read-only `Limp`, `Blocked`, `Revision`)
switches it. Its `RagdollLimb` children name each limb's bone, parent bone,
group, shape, size, offset, joint limits in degrees and mass share, at most 32;
with none it uses six R6 limbs. `physics/src/Ragdolls.cpp` makes the limbs in
`character.ragdolls` before the step, from the pose the rig has and the root's
motion, joined by limited ball sockets on the shared solver. Limbs of one named
group do not collide with each other. The capsule is held (`CharacterHold`) and
follows the limbs; the humanoid's state is `Ragdoll`. A world holds at most 256
limp at once.

It gets up once it has been down `MinimumTime` and the limbs move slower than
`RestSpeed`, at the nearest place within four metres the capsule fits with
nothing solid on the way, and with the limbs' momentum. With no such place it
stays down and `Blocked`, and looks again every 15 ticks. A dead character stays
limp.

The limbs replicate as ordinary parts. Every viewer poses the rig from them in
`pose-ragdolls`, blending in and out over 0.25 s. The server plays no
animation, so a player's client reports where it has the limbs of its own
character, ten times a second while there is an enabled controller
(`game/LimbPose.hpp`, 28 bytes a limb). `physics::ReportLimbPose` keeps the last
report if it names each limb once, with finite frames within a metre of the limbs'
reach. A character that goes limp starts from a report under half a second old,
and from the pose its rig has on the server without one: an NPC, or a player whose
client stopped reporting, falls from rest. Only the pose is believed. Where the
body is and how it moves are the server's.

A limb may start at its stops or past them, which then widen to hold it. Its three
angles are read off one turn, so bending about one axis changes what is read about
another, and a stop's push follows the turn that changes its own angle
(`TwistDirection` in `physics/src/JointRows.cpp`).

## Triggers and contact events

Done. `mono.complexsims/suites/physics/tests/ContactReports.cpp` and
`scripthost/tests/PhysicsQueries.cpp` hold it.

Triggers use the same broadphase and exact narrowphase as solids but generate no
solver rows. They still participate in began, persisted, and ended tracking.

`PhysicsWorld::Reports` is one bounded stream. Each report names the two parts in
id order, their materials, whether one is a trigger (`Overlap`), and for a
contact that still exists the point, normal, relative velocity, and normal and
tangent impulse. There are four kinds: began, ended, persisted, and impact.

Event order is pair id, then event kind. Destruction, disablement, group edits,
streaming removal, and teleport all give the one ended event that a delivered
beginning is owed.

`scene::ContactReporting` is the mask of one part. Began and ended are on by
default, and either part of a pair can silence them. Persisted reports and an
impulse threshold are off by default, and either part can ask for them. A tick
holds at most 16,384 reports besides the endings it owes. What did not fit is
counted in `PhysicsWorld::DroppedReports` and in the physics observation records.

Scripts hear `PhysicsService.ContactBegan`, `ContactEnded`, `ContactPersisted` and
`ContactImpact`, and a part's own `Touched` and `TouchEnded`, all from the same
reports. Callbacks run after physics publish. A callback may queue mutations for
the next barrier but cannot change the manifold currently being dispatched.

## Query expansion

Done, apart from the GPU tier. `mono.complexsims/suites/physics/tests/{Query,QueryRaycast,ShapeQuery}.cpp`
hold it and `just bench suite.engine.physics.bench.batch-queries` measures it.

`engine/physics/Query.hpp` keeps the caller-owned output convention and
thread-safe immutable indexes. It has:

- exact block, sphere, cylinder, capsule, convex hull and compound casts, first
  hit (`ShapeCast`) or all (`ShapeCastAll`)
- overlaps of the same shapes (`OverlapShape`)
- every collider on a ray, by distance and then entity id (`RaycastAll`)
- the nearest surface and its signed distance (`ClosestSurface`)
- what a point is inside, and its surface name (`SurfaceAt`)
- batches of rays, casts and overlaps with caller-owned result ranges, split over
  the job pool and equal to the single queries bit for bit

`PhysicsQueryParams` holds the collision group, mask, trigger policy, purpose,
maximum results, and a bounded include or exclude set. A camera or an aim query
passes through parts marked with `scene::QueryPassThrough`, and a movement query
through the open side of a one-way surface. `ResolveQueryParams` turns names into
masks once, before the query. Scripts fill in the same record through
`RaycastParams`.

Every query reports truncation explicitly. A capped result cannot look like a
complete result. First-hit queries break equal-distance ties by entity id.
Querying through portals remains a higher-level composition over single-world
queries, with copied hits at world boundaries.

Queries during a physics step read the last synchronized index. No public query
may race structural mutation. Studio edit queries either synchronize first or
state that they read the last committed snapshot.

Still to do: the batches as a compute dispatch, see
[extreme physics](extreme-physics-streaming-spatial.md), row X5.

## Materials and contact rules

Done. `scene/tests/materials/SurfaceTable.cpp` and
`mono.complexsims/suites/physics/tests/ContactResponse.cpp` hold it.

A part names one `SurfaceTable` row through `Material` or `SurfaceName`. Per-part
`PhysicsProperties` remains the explicit override. A row holds static and dynamic
friction, restitution, rolling resistance, and the velocity of a conveyor. It has
no density, which stays a property of the part.

Every coefficient has its own combine mode: average, minimum, maximum, multiply,
or the geometric mean, which is the default for friction. Restitution and rolling
resistance default to maximum. The mode with the higher authored priority wins,
and at equal priority the mode of the surface whose name sorts first as text. A
surface that is not in the table claims no mode.

Contact modification is a bounded data rule, not an arbitrary callback inside
the solver. A `ContactRule` matches two material names or two collision groups, or
one name against everything, and overrides friction, restitution, one-way
response, or enabled state. Rules compile into a sorted local table outside the
hot loop. A world holds at most 1,024 surfaces and 1,024 rules.

One-way platforms compare the relative approach direction with the platform's
up axis. The decision is made when the pair meets and holds until it separates, so
a body that starts inside falls out instead of being thrown. Conveyor surfaces add
a target tangent velocity through the ordinary friction row.

Material names, combine modes, and contact rules save and replicate. Resolved
coefficients and contact impulses do not.

## Destruction seam

Physics detects stress and reports facts. A gameplay destruction system decides
what breaks, what is replaced, and what damage means.

The seam consists of bounded reports for:

- constraint break force and torque
- contact impulse above an authored threshold
- sustained stress on an assembly or destructible region
- body speed and kinetic energy at impact

Reports contain stable source names, involved entities, tick, contact point,
normal, and measured values. They do not directly subtract health, split a mesh,
spawn debris, or destroy an instance.

Destructible content is authored as a stable graph of pieces and breakable
links, or as a recipe that a separate system can bake into that graph. Runtime
breaks activate an already bounded subset. Arbitrary live mesh fracture, which
has unbounded topology and network cost, is outside the initial system.

New debris receives a total body, collider, replication, and lifetime budget.
When a budget is exhausted, the gameplay system chooses a deterministic
fallback such as visual-only debris or no split. Physics never evicts unrelated
bodies to make room.

Built. `scene/BreakGroup.hpp` holds the graph: the parts below a `BreakGroup`
are its pieces, its enabled `WeldConstraint`s are the links, and a weld to a
part outside the group is a support. `BakePieces` turns one box into a welded
grid. Standing pieces are anchored, and a weld between two anchored parts is
neither solved nor counted under the joint cap. Physics measures each step
against a part's `BreakLimits` (`BreakImpulse`, `BreakStress`,
`BreakStressTime`) and publishes `physics::BreakReport`s; its
`physics.destruction` system, after `physics.contacts`, breaks what a group
with `AutoBreak` was told about. Breaking a piece disables its links and lets
go of everything that has no path left to a support, still welded together. A
piece that fell reports nothing more. Scripts hear `PhysicsService.PartStruck`,
`PartStressed` and `ConstraintBroke`, and call `BreakGroup:BreakPiece`,
`BakePieces` and `Break`.

Bounds: `DestructionLimits` (pieces let go a tick, fallen pieces in the world,
pieces and links in one group, each with a hard ceiling), per-group
`MaximumDebris` and `DebrisLifetime`, and 1,024 break reports a tick with a
dropped count. A piece past a debris limit is removed instead of let go, so the
hole still opens. Work past the tick's share waits for the next tick. A group
over its size limit does not break and is counted as refused.

The host's log says when a bound acts: `DestructionLimits` changed, a group too
large to break, a piece removed by `FallenPieces` or by the group's
`MaximumDebris`, pieces put off by `PiecesPerTick`, and break reports past the
cap. A line gives the limit, the id of the first group or part and whether there
were others, how much was refused, removed, put off or dropped, and the ticks it
happened in. Each limit writes at most one line per world every ten seconds of
world time, and the next line carries what fell between. A replica writes none.

Blocked: characters finding a way through a new opening. The engine has no
navigation system to tell, so this waits for one.

`Demolition` is the example, and `examples/tests/e2e/Demolition.cpp` drives two
rounds of it. A save keeps a half-broken wall as it stands
(`game/tests/PhysicsDocument.cpp`); a client that joins late gets the opening
(`replication/tests/Destruction.cpp`).

`just bench suite.engine.physics.bench.destruction`, bench preset, one run on a loaded machine
(load average 12 to 16), median ns:

| Row | ns |
|---|---|
| a tick with 4,096 standing pieces and 8,064 links, no limits | 308,233 |
| the same with impulse and stress limits on every piece | 344,337 |
| one piece broken out of 4,096 (the whole group is looked at) | 1,904,839 |
| 512 pieces cut loose and four ticks run, with building | 9,464,009 |
| the same 512 built and four ticks run, left standing | 3,767,988 |

Before the change to welds between anchored parts, the first row was
1,793,810 ns and 3,968 of the 8,064 links were left out under the joint cap.

## Tick order

The fixed-step order becomes:

1. apply queued structural, body, group, and constraint mutations
2. resolve changed assembly mass and collision-filter data
3. gather character, vehicle, script, and kinematic intent
4. begin the physics clock step
5. integrate forces and kinematic targets
6. prepare rigid assemblies and general constraints
7. run CCD motion bounds and time-of-impact work
8. synchronize static and dynamic broadphase indexes
9. generate filtered candidate pairs and exact manifolds
10. build contact and joint islands
11. solve islands and join all jobs
12. publish body and rigid-child transforms and velocities
13. update sleeping and contact transition state
14. commit deferred breaks and destruction reports
15. dispatch bounded events after publish

Additional physics substeps repeat steps 5 through 13 within the same world
tick. Input and structural mutations remain frozen for the full world tick.

## Save, replication, and replay

### Saved facts

Save authored body kind and properties, collider shape and group name, surface
name and overrides, enabled constraints and their axis settings, break limits,
vehicle configuration, ragdoll rig descriptions, and destruction recipes.

Do not save broadphase proxies, manifolds, warm-start impulses, island ids,
sleep timers, dense collision-group bits, query scratch, or diagnostic counters.
Loading rebuilds all derived state and begins with a deterministic wake policy.

### Replicated facts

Replicate authoritative body transforms and velocities according to interest,
constraint and group edits, break decisions, active ragdoll state, and relevant
contact or destruction events. Stable names cross the wire. Entity references
use the replication layer's existing stable entity mapping.

The server remains authoritative by default. A client with `NetworkOwner` may
submit bounded state or intent only for the complete assembly granted to it.
The server checks ownership revision, tick window, finite values, speed and
acceleration limits, permitted contacts, and world interest before acceptance.

Ownership transfer is atomic. The old owner stops at one sequence, the server
publishes an authoritative handoff snapshot, and the new owner starts from that
revision. Constraint endpoints cannot be owned by different clients while in
one dynamic island. The server keeps the island or transfers it as one unit.

Prediction and reconciliation must not change server simulation order. Clients
may keep presentation history and replay accepted inputs. They may not replicate
solver caches or claim authoritative break and collision events.

Replay records fixed-tick inputs, structural physics mutations, ownership
transfers, and authoritative external impulses. A replay with the same build and
initial snapshot must reproduce body transforms, velocities, contact transitions,
breaks, and sleep decisions byte for byte where the existing determinism policy
requires it.

## Script surface

Expose simple operations through `PhysicsService` and existing instances:

- done: create, remove, rename and configure named collision groups
- done: surfaces, contact rules, pair exclusions and each part's contact events
- done: raycast, shape cast, overlap and closest-point queries, and their batches
  (at most 4,096 queries and 65,536 parts a call)
- apply force, torque, impulse, and impulse at position
- wake a body and query whether it sleeps
- set kinematic targets and network ownership through validated adapters
- inspect current contacts and constraint state

Constraint classes expose enabled state, attachments, limits, target, drive
settings, force caps, break thresholds, and read-only current force, torque, and
broken state. Vehicle and ragdoll controllers expose their neutral intent and
state rather than player-specific methods.

All property setters reject non-finite values and enforce documented ranges.
Query result caps, include and exclude sets, applied impulse, motor caps, and
per-tick operation counts are bounded. Expensive batch operations yield a clear
error before allocation when the request exceeds its budget.

Events use ordered engine signals with immutable payload values. A script cannot
retain a pointer into a transient manifold or solver array.

The generated Luau and TypeScript declarations remain the single binding
surface. Handwritten declarations that can drift from registered properties are
not added.

## Studio surface

Studio adds editing and diagnostics over the same ECS rows:

- done: collision groups and their matrix, surfaces and contact rules, in the Physics
  Settings panel
- done: the Physics Profiler's Contacts, Joints, Destruction and Problems tabs:
  pairs touching, what each joint carries against its break limits, pieces let
  go and refused, and the problems below; a row selects its instance
- done: viewport overlays for contact points and normals, joint axes and limits,
  centre of mass, and sleeping bodies and islands, each a Topbar and palette toggle
- done: limit handles on hinge and slider constraints; a drag edits the constraint
  live and one undo step is recorded on release
- done: the problem list finds rigid weld and joint cycles, moving shapes that
  continuous collision cannot sweep, and ragdoll limbs that meet at rest without
  a collision group keeping them apart
- done: Insert > Constraint joins the two selected parts with a weld or any
  attachment constraint, making an attachment on each halfway between them, as
  one undo step
- done: handles on a selected constraint for its target, actuator speed and
  break force and torque (on a log scale), and turn rings on its first
  attachment that aim its axis; a selected attachment has move arrows and turn
  rings along its own axes
- done: inertia (radius of gyration), assembly-root, CCD (swept in amber,
  continuous in red), trigger, and network-owner viewport modes; mass, inertia and assembly roots
  cover every dynamic body, falling, resting or asleep
- done: live impulses, the overlay's Contact Impulses, as lines on a log scale
  with each pair's materials, friction and bounce beside them; the Contacts tab
  gives the same numbers for every pair touching
- done: vehicle suspension and wheel-contact diagnostics, the overlay's Wheels
- done: ragdoll limit preview, the overlay's Ragdoll Limbs, and recovery-volume
  validation in the problem list

Properties and Components edit the registered instance data directly. Gizmos
queue the same property mutations as numeric fields, participate in undo, and
never keep a private authoritative copy.

Live simulation diagnostics are read-only. Editing a running world's structure
uses a queued fixed-tick transaction and clearly marks the point at which it
takes effect. Expensive overlays update only when visible and use cached data
until the physics revision changes.

The Problems tab lists today: joints without an attachment or with one that is
not on a part, welds missing a part, limits whose lower end is above the upper,
actuators without a force or torque cap, break limits that are negative or not
finite, break groups over the world's limits, what `physics::CheckVehicles` and
`physics::CheckRagdolls` find wrong with a vehicle or a ragdoll, and all 32
collision groups taken.

Studio validates missing attachments, cross-world endpoints, contradictory
rigid cycles, invalid limits, unbounded motors, unsupported CCD shapes, collision
group exhaustion, and ragdoll self-collision before play.

## Security and resource limits

Hosts configure hard limits for bodies, colliders, active constraints, contact
pairs, trigger events, query candidates, query results, CCD segments, destruction
pieces, and script physics operations per tick.

Server checks include:

- client authority over the complete body assembly
- monotonically increasing input and ownership revisions
- finite transforms, velocities, forces, and constraint properties
- maximum translation and rotation per accepted update
- maximum generated events and debris
- legal collision groups and query scopes
- permitted attachment ancestry and same-world endpoints

Rate limits reject excess work without partially applying a batch. Diagnostics
identify the caller, world, operation, requested count, and configured limit.
Logs must not include secrets or unbounded user-provided strings.

A malformed asset or save file cannot request an unbounded convex hull, compound
body, joint graph, or destruction graph. Import and load validate counts and
referential integrity before creating ECS rows.

## Migration

Migration keeps the engine runnable after every phase.

1. Done: constraints are rows of the contact solve.
2. Done: `Weld` and `WeldConstraint` make rigid assemblies, and the projection
   passes are gone.
3. Done: limited and driven axes, warm starting, break reports and island wake.
4. Done: named collision groups, with the layer and mask as their resolved
   runtime form, and every public filter goes through them.
5. Done: exact query results.
6. Add CCD modes while keeping conservative sweep as the fallback.
7. Build vehicles and ragdolls only after constraints, islands, and ownership
   are stable.
8. Add destruction reports last. They consume physics facts and do not alter the
   solver design.

Temporary comparison code is test-only or compiled out of release. No shipped
world runs two solvers and chooses the answer that looks better.

Snapshot and wire version changes land with explicit migration readers where
the repository supports them. Pre-release formats that intentionally break are
versioned and rejected clearly rather than guessed.

## Delivery phases

### Phase 1: general constraints

Done. `tests/{Joints,JointClusters,Assemblies,Actuators}.cpp` cover it at 30, 60
and 120 Hz.

- prepare attachment and assembly endpoints
- solve locked, free, and limited axes
- warm start joint rows
- expose forces, limits, and diagnostics
- fold welds into the common path

Acceptance requires stable hinge, rope, slider, ball socket, and weld scenes at
multiple supported physics rates.

### Phase 2: drives, breakage, and islands

Done. `tests/{Actuators,JointClusters,Sleep,BodyMotion}.cpp` cover it, the same
break and the same poses for any worker count among them.

- add motors and servos with finite caps
- add break force and torque reports
- build whole-island sleep and wake
- dispatch independent islands with measured thresholds
- publish island and joint counters

Acceptance requires deterministic output across worker counts and no one-tick
lag in wake or break state.

### Phase 3: collision policy and queries

Done. The `ContactRules` example world shows it, and
`examples/tests/e2e/ContactRules.cpp` drives that world.

- done: stable named collision groups
- done: the Studio matrix over `scene::CollisionGroups`, in Physics Settings with the
  surfaces and the contact rules
- done: constraint endpoint collision policy (`Constraint::DisableCollisions`)
- done: exact cast and overlap families
- done: bounded script filters and all-hit ordering
- done: material combine and compiled contact rules

Acceptance requires save, wire, script, and Studio round trips for every authored
field.

### Phase 4: continuous collision

- done: discrete, swept and continuous modes, authored, saved and replicated
- done: bounded time of impact for convex and compound pairs, and against meshes
- done: fallback and exhausted-budget counters, in the step's record too

Accepted by `tests/e2e/ContinuousCollision.cpp`: projectile, rotating obstacle,
thin wall, moving platform and portal seam, without tunnelling or unbounded work.

### Phase 5: vehicles and ragdolls

Done, as in [Vehicles](#vehicles) and [Character ragdolls](#character-ragdolls).

- done: the neutral vehicle controller and physical-wheel reference vehicle
- done: whole-assembly authority, judged, put back and taken back
- done: ragdoll activation, self-collision groups, and recovery
- done: character state (`Seated`, `Ragdoll`) with no player data in physics

Accepted by `mono.complexsims/suites/physics/tests/Vehicles.cpp` ("the same intent drives the same car
whoever writes it"), `mono.complexsims/suites/physics/tests/HeldCharacters.cpp` for a seated driver of
each kind, and `mono.server/tests/e2e/DriveCar.cpp`: a player on another machine walks
to `DrivingRange`'s car, drives it with the keys that walk, turns it by stepping
it on its own machine, is not believed when it claims the car is elsewhere, and is
seen by a second player to fall limp from the pose it reported and get up.

`just bench suite.engine.physics.bench.vehicles` (`bench`, Ryzen 9 9900X, 23 workers, median of six
runs on a loaded machine), one step at 60 Hz:

| Scene | Step |
|---|---|
| 64 cars driving on four floor materials | 58 us |
| The same 64 cars parked, handbrake on | 14 us |
| 64 ragdolls of six limbs, all asleep | 34 us |
| The same 64 characters standing | 14 us |

### Phase 6: destruction seam and tooling

Done, with three things left over:

- nobody has looked at the Studio views in a window; they were checked headless
- `just bench suite.engine.physics.bench.contact-policy` has only been run on a loaded machine, and
  its rows varied by more than the differences between them, so no table is given
- characters do not find a way through a new opening, because the engine has no
  navigation system to tell

- publish impact and stress reports
- add bounded breakable-content recipes in the owning gameplay system
- complete Studio overlays and validation
- add host limits, audit logs, and soak coverage

Acceptance requires hostile-content tests to remain within configured memory,
event, and simulation budgets.

Done: impact and stress reports, baked breakable content with its bounds, and
script access, as in "Destruction seam", and the host's log of every destruction
limit that acts. The Physics Profiler shows contacts, joints, destruction and
the problem list, including rigid cycles, shapes continuous collision cannot
sweep and ragdoll limbs that meet. The viewport overlays contacts, joint axes
and limits, centre of mass, and sleep and islands, and hinge and slider limits
have drag handles. A collapse gives the same reports, places and turns with 1, 2
and 5 workers. `just physics-destruction-soak` shoots down twelve rounds of
walls with a group over its piece limit, limits that are not numbers or below
zero, and welds to removed parts and to themselves, and checks every destruction
limit each tick, that the host's log stays within its rate, and that memory
comes back each round. Constraint handles cover limits, target, speed and break
loads; attachments move and turn in the viewport; Insert > Constraint joins two
parts; inertia, assembly roots, CCD, triggers, network owners and live contact
impulses have viewport modes. Tests feed pointer and menu input through the
editor: one handle drag and one Insert > Constraint are each one undo step, and
undo and redo put back the joint and what it joins.

## Focused test plan

### Components and persistence

- every new public component has its own suite or documented coverage owner
- padding bytes and default construction are deterministic
- stable names survive save and replication round trips
- transient solver state is absent from snapshots
- invalid entity references fail predictably on load

### Bodies and assemblies

- body-kind changes update indexes without a missing or duplicate tick
- compound mass, centre, and inertia match analytic fixtures
- rigid assemblies react at child contact points as one body
- contradictory cycles disable deterministically
- teleport clears contacts, CCD history, and sleep state
- an island sleeps and wakes as one unit

### Constraints

- locked axes preserve relative pose
- each linear and angular limit activates on the correct side
- motors and servos obey force and torque caps
- warm starting stays stable when step rate changes
- a break occurs once, after solve, at the same tick across worker counts
- destroyed or cross-world attachments cannot leave stale rows

### Collision and queries

- named group edits start and end contacts on the correct tick
- mutual masks, assembly filtering, direct exclusions, and trigger policy compose
  in the documented order
- every shape pair has symmetry and edge-contact coverage
- casts return stable nearest-hit and all-hit order
- capped overlaps report truncation
- query batches match individual queries bit for bit

### CCD

- fast spheres, capsules, boxes, and hulls do not cross thin static geometry
- dynamic targets and moving kinematics produce stable time-of-impact order
- multiple impacts respect the segment cap and report exhaustion
- unsupported shapes take the conservative fallback
- CCD contact events match discrete event semantics

### Vehicles and ragdolls

All in `mono.complexsims/suites/physics/tests/{Vehicles,Ragdolls,HeldCharacters,OwnedState,OwnedStep,RigChecks}.cpp`.

- suspension settles under known chassis mass
- steering, motor, and brake inputs are fixed-tick deterministic
- vehicle authority moves as one assembly
- ragdoll entry preserves pose and momentum
- ragdoll self-collision follows its named groups
- blocked recovery stays ragdolled
- successful recovery produces one capsule and no live limb bodies

### Events, destruction, and hostile input

- began, persisted, ended, and break events fire exactly once
- event order is unchanged by worker count
- destruction reports do not mutate gameplay state themselves
- malformed graphs, NaNs, huge query sets, and excessive operations are rejected
- queue overflow is visible and bounded

Prefer focused integration fixtures over repeated smoke suites. Determinism
fixtures run the same scene with different worker counts, supported physics
rates, and serialization boundaries.

## Profiling and release gates

All performance claims use the `release` preset. Each report names platform,
backend, physics rate, worker count, body count, active and sleeping split,
shape mix, contact count, joint count, and largest island.

Required benchmark scenes include:

- settled stacks with mostly sleeping bodies
- a dense awake contact pile
- many independent constrained mechanisms
- one large constrained chain
- high-speed projectile fields
- a vehicle pack on mixed materials
- simultaneous character ragdolls
- trigger and query stress without contacts
- bounded destruction activation

Record broadphase, narrowphase, contact setup, joint setup, island build, solve,
CCD, publish, event, and query time separately. Report allocations, live and
peak bytes, contact and joint rows, sleeping bodies, island spread, CCD segments,
fallbacks, and exhausted budgets.

Parallel work reports producer duration through the existing profiling path
after joining. It must not pretend overlapping worker spans were serial owner
time. A speedup claim includes parity output and the crossover where dispatch
starts paying.

Release gates:

1. architecture and component registration checks pass
2. focused unit and integration suites pass
3. determinism and replay fixtures match across worker counts
4. save and replication compatibility tests pass
5. sanitizer runs report no lifetime, race, or bounds failures
6. release benchmarks show no unexplained regression in existing scenes
7. Studio diagnostics add no cost while hidden
8. old weld, filter, query, or controller paths are removed when replaced

Live Studio inspection is valuable for constraint gizmos, vehicle diagnostics,
and ragdoll recovery. Ask the user before running it at final verification. If
approval is not given, record that specific visual check as skipped while still
running all headless checks.

## Optimisation candidates

These follow the landed broadphase, persistent contacts, speculative contacts,
continuous sweeps and island-coloured solver. Each needs a release-preset
scene, a baseline, a bounded retained-byte cost and an unchanged deterministic
result (pair order, constraint order, contact events) before it replaces the
working path. Broadphase structures stay private to physics or spatial.

- **Settled-pair manifold reuse.** Skip manifold rebuilds while both transforms
  stay inside an explicit position and rotation tolerance; invalidate on shape
  or collision-layer change. Measure a sleep-heavy scene.
- **Warm-started convex distance.** Cache the last separating direction or
  simplex for hull pairs; drop it when degenerate. Only if profiles attribute
  real time to support calls.
- **Cooked mesh midphase.** A private deterministic triangle index built at
  bake or load time for immutable mesh colliders, keeping stable triangle
  feature identities for warm starts.
- **Split one cluster of joints.** Only when a release scene shows one chain or
  net as the limiting span: eliminate its independent branches on workers and
  join them at the trunk, in the same order.
- **Substeps.** Only for a named failing stack, vehicle or fast-contact case;
  needs local-space contact anchors and rescaled cached impulses.
- **Wide traversal.** Packed SIMD box tests and ray-ordered traversal only once
  scalar traversal dominates a measured query workload.
- **Query/update concurrency.** Out of scope until a real query path must
  overlap broadphase mutation.

## Non-goals

The first complete expansion does not include:

- fluids, aerodynamics, or deformable bodies
- cloth simulation
- arbitrary runtime mesh fracture
- a second third-party rigid-body engine
- nondeterministic GPU rigid-body simulation
- cross-world joint solving
- fully coupled train or vehicle simulation across streamed world boundaries
- per-contact script callbacks inside the solver
- unbounded user-defined collision filters
- a separate integrator for vehicles, ragdolls, or characters
- speculative broadphase or solver optimizations without release measurements

These may receive later plans when a real game requires them. The public seams
above preserve room for force-producing controllers, copied cross-world events,
and bounded baked destruction without committing the core solver to those costs.

## Definition of complete

The physics expansion is complete when an author can build a constrained,
motorized, breakable vehicle; drive it with a player, bot, or replay; collide it
reliably at supported speeds; query and filter it by stable names; transfer
authority safely; ragdoll and recover its occupants; inspect every relevant fact
in Studio; save and replicate the scene; and replay the same fixed-tick outcome
without a parallel physics path or unbounded work.
