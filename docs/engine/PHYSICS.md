# How physics works and why

Rigid bodies, joints, contacts and queries in `mono.engine/physics`. This page is for somebody who changes the engine:
which solver it is, what runs where, where the time goes, and what was tried and refused. To use physics in a game read
the [Physics skill](../../skills/atomic-physics/SKILL.md). The rules for the code are in
`mono.engine/physics/AGENTS.md`.
What is missing is in [the plan](../system-plans/physics.md).

## Two tiers

| Tier | Where | What it may decide |
|---|---|---|
| Gameplay bodies | the processor, in the fixed tick | everything: scripts, replication, replays |
| Device bodies, a `GpuBodyField` | the viewer's graphics card | nothing in a tick: rubble, chips, loose props |

A result from the card comes frames late and differs between makers of cards. So a tick never reads one, and a replay
is the same bytes with or without debris. Device bodies collide with the gameplay world. Gameplay bodies do not feel
them. Scripts and limits: [GpuBodyField](../../mono.engine/scene/docs/GpuBodyField.md).

The world's colliders and the device bodies use the same trees that rays of the picture use. Physics in the tick keeps
indexes of its own, because it cannot wait for a device.

## What binds every change

- The ECS owns what is authored, saved and sent. `PhysicsWorld` owns what can be made again: indexes, manifolds, kept
  impulses, sleep timers, islands. None of that is saved or sent.
- One body has one thing that moves it. Characters, vehicles, drives and cloth give intent or impulses, and do not
  write a pose after physics has published the tick.
- The same binary on the same platform gives the same bytes, for any number of workers.
- Names cross files and wires. Group bits, slots and island numbers stay in one process.
- Counts, forces and sizes that come from outside are bounded before anything is allocated.
- A new path replaces the old one. No world runs two solvers.

## The solver

Contacts, joints and welded assemblies are solved together by one augmented vertex block descent (AVBD, Giles, Diaz and
Yuksel, SIGGRAPH 2025). It took the place of sequential impulses, with their split correction, their cap on mass ratio
and a pass that held stacks up. Every sweep solves the six by six system of each body against all that touches it, then
turns what each constraint failed to hold into its multiplier.

It differs from the paper, each time for something that was measured:

- The unknown is the speed at the end of the step, in metres per second. So a multiplier is an impulse and a penalty
  is a mass.
- Penalties follow the load: `mass + impulse / 0.2 m/s`. The paper's ramp from a fixed start needs many steps before a
  light box carries a heavy one.
- A sweep keeps the stiffness of a row that is off at the moment. Without it a light body dived through a contact and
  was thrown back, and a heavy stack gained energy without end.
- A body starts from its speed before gravity, and not from last step's impulses. A light box between two large
  impulses turned an error of one percent into a kick.
- Overlap from before the step is taken up by settling sweeps after the speeds are kept. It moves bodies and adds no
  speed.

`rigid-quality`, `bench` preset, 24 threads, 300 ticks. The impulse solver against this one:

| Scene | Solver | p95 ms | Deepest overlap | Asleep at the end |
|---|---|---|---|---|
| 256 boxes in stacks of 16 | impulses | 0.442 | 8.6 mm | 100% |
| | AVBD | 0.293 | 0.7 mm | 100% |
| 1000 kg box on stacks of 1 kg | impulses | 0.922 | 88 mm | 67% |
| | AVBD | 0.375 | 1.6 mm | 100% |
| Stacks thrown at a wall | impulses | 1.193 | 7.2 mm | 8% |
| | AVBD | 0.667 | 7.5 mm | 43% |
| 20,000 boxes, 8 high | impulses | 5.484 | 2.7 mm | 100% |
| | AVBD | 0.192 | 0.5 mm | 100% |

Fifteen iterations leave something undone under the 1000 kg box: speed and height together gain 2,847 J in small steps,
and never rise above where they began. 30 iterations gain 512 J and 60 gain 63 J, for two and four times the solve.
Rows twice as stiff or half as stiff were worse, and so was a struck contact that starts from less than last step's
impulse.

### Joints

Solving one body at a time does not carry a load down a long chain in the sweeps a step has. So the bodies that joints
connect are one system, solved exactly in each iteration by block elimination in double precision
(`src/JointClusters.hpp`). The order couples the fewest pairs first. A set that would couple one body to more than
`SOLVER_CLUSTER_FRONT` (16) others is swept like everything else.

| Links of 1 kg, 60 Hz | Solver | Worst gap | ms a step |
|---|---|---|---|
| Chain of 32 | impulses, in a pass of their own | 2.5 m | 0.079 |
| | AVBD | 0.06 mm | 0.092 |
| Chain of 128 | impulses | 11 m | 0.30 |
| | AVBD | under 0.05 mm | 0.35 |
| 16, the last 1,000 kg | impulses | 327 m | 0.048 |
| | AVBD | 0.4 mm | 0.050 |
| Net of 12 by 12 with 50 kg in it | impulses | 2.7 m | 0.56 |
| | AVBD | 1.1 mm | 1.6 |

- `Constraint` is one joint with six axes, and the joint classes are presets of it. There is no kind beside the axes.
- A joint found open holds its gap and closes it at the correction speed. The gap is no part of the lever its rows push
  through. Counted in, a chain torn open by a metre gained 4,000 J in a step.
- The sweep for fast bodies stops a jointed set whole. Stopped alone, a link of a whipping chain tore its joints open.
- Breaking is decided after all iterations, from the sum of the step. A solve never loses rows half way.
- Welds that contradict each other by more than 5 mm or 0.01 rad are switched off as a set. To drop one of them would
  make the result hang on the order of a walk.
- A weld between two anchored parts is not solved and does not count under the cap of joints.

### Fast bodies

`CollisionDetection` is `Swept` by default, `Discrete` or `Continuous`. 400 planks at 217 m/s, spinning, against panes
10 cm thick, and how many stood behind their pane after four steps:

| Mode | Behind the pane | Cost for 4,096 balls that each hit a wall |
|---|---|---|
| `Discrete` | 336 | |
| `Swept` | 10 | 195 us |
| `Continuous` | 0 | 366 us |

The few that `Swept` loses had already hit, and tumble on while still touching the pane. Device bodies use speculative
contacts alone: a touch that is not there is only a flaw in a picture.

### Vehicles, ragdolls, breaking

- A vehicle is ordinary parts, `WheelConstraint`s and a controller. The suspension is the joint solver's and the tyre
  is an ordinary contact. 64 cars driving take 58 us a step, parked 14 us.
- Ownership goes by the whole joined assembly, never wheel by wheel. The owner steps its own bodies alone against
  everything else held still, and the server judges what it claims (`OwnedState.hpp`, `OwnedStep.hpp`).
- A limp character falls from the pose its player's client last reported, if that is under half a second old. Only the
  pose is believed. With no room to get up it stays down and is not moved through walls.
- A car whose driver gets out coasts, slowed by `CoastTorque`. A game that wants it parked holds the handbrake.
- Physics reports blows, stress and broken joints. What they mean is the game's. A `BreakGroup` is the built-in answer.
  Its parts are pieces, its welds are links, and a weld to a part outside it is a support.
- Three things bound debris: pieces let go in a tick, fallen pieces in the world, and a group's own limits. A piece past
  a limit is removed and not let go, so the hole still opens. Physics never takes away other bodies to make room.

## Out of work

A tick may spend `PhysicsWorkLimits::WorkPerTick` units. They count work and not time, so every machine and every replay
runs out at the same place. A scheduled tick that needs more does this (`mono.engine/physics/src/StepUndo.hpp`):

1. The step under way is undone. Bodies, speeds and driven joints go back to where the step found them, and bodies it
   woke sleep by the usual rules again. Steps of the tick that were already solved stand.
2. The rest of the tick's physics is left out. Nobody sees a half-solved step, and a replica is never sent one.
3. The bodies a region may move go down to a quarter, and physics tries again 1, 2, 4 and so on up to 32 ticks later.
   Until then bodies hold still, keep their speed and take no weight. Raycasts and characters go on.

One error goes to the log as it begins and one line as physics runs again. A frame root of its own stops alone, and
Workspace goes on. `PhysicsWorkBudget::Blocked` is left for a stage that somebody calls directly, and for a snapshot taken
in the middle of a tick: there nobody knows where the bodies stood.

## The world's origin

Positions are `float`. To stay exact far out, a world has an origin that can move: a whole number of steps on each axis,
with a step that is a power of two (1,024 m by default). A place in the world is `Steps * Step + Transform`
(`world/WorldOrigin.hpp`). Near the origin a position is exact to 0.25 mm at 2 km.

**A shift loses nothing where it matters.** It takes a multiple of a power of two from every root position. For what
ends up nearer the origin no bit is lost. It runs at the `PreSimulation` barrier, before physics. Nothing wakes and no
contact is lost. A row left more than 4,096 m behind keeps its place in double (`world::FarPlace`), so a trip out and
home gives it back to the bit.

**Who moves what.** Each module that keeps positions of the world outside `Transform` registers its part once with
`world::RegisterOriginShift`: contact points and world-pinned joints, particles, trails, cloth, tweens, the history of
snapshots, particles on the card. What is made again from `Transform` in each tick needs nothing. What nobody can move
registers a hold with `world::RegisterOriginHold`. The world then keeps its origin, and the log says why. The holds are
weather, a `GpuBodyField`, a far model stored outside the world, and a wormhole to another world.

**When it moves.** `WorldStreamingService.OriginDistance` is zero by default, which means never, or from 2,048 m in a
world with a `TerrainPlanet`. Past that distance the origin goes to the step nearest the middle of everybody: the
players' characters, or the streaming leases with no characters, or the camera with neither. If they lie too far apart
it stays. Only the authority decides. A replica follows, and adopts the origin before it writes a row. Play in Studio
tells its authority where the clients look from (`scene::OriginOnlookers`), so there an eye with no body counts as the
camera does. A server over the network does not hear of such an eye.

**One world has one origin.** One for each island would give `Transform` two meanings in one store. It serves 4,096 m to
each side. Players who part for good get a world for each region, joined by a `Wormhole` with a `DestinationWorld`. The
host warns once when players are more than 8.2 km apart.

**Scripts** read positions relative to the origin. Add the `shift` of `WorldStreamingService.OriginMoved` to each one
that is kept in a variable. It fires before any other signal of that tick. A place that is saved or sent goes as
`ToAbsolute(position)`, a table of doubles, and comes back through `FromAbsolute`. A client's origin follows the
server's a little later, so a plain `Vector3` in a remote event can be a whole step off.

**Wire and saves.** Every delta and every chunk of a snapshot begins with the origin it is relative to. Saves, stored
cells and baked bundles name theirs too, and a file made at zero has the bytes it always had. A
position crosses as 16 bits an axis within 2,048 m of the origin and as three floats past that, so nothing is clamped.

**Far from the origin** two things each stand at a rounded place. Between a poster and its wall leave about 0.15 mm at
1.3 km and 0.6 mm at 5 km.

`mono.complexsims/suites/physics/tests/e2e/WorldOrigin.cpp` runs one scene at zero and 1,000 km out. The paths agree to
0.05 mm. In plain `float` they drift 0.46 m.

## Where the time goes

Release server of `StressPhysics`, 100,000 blocks in a tray that never stops tilting, 24 threads under load, ms a tick:

| Stage | ms |
|---|---|
| whole tick | 41.6 |
| `physics.contacts` | 24.1 |
| of it `physics.solve`, the descent alone | 13.5, 6.8 |
| of it `physics.narrowphase` | 3.8 |
| of it `physics.broadphase` | 3.1 |
| `physics.simulation`, mostly `physics.continuous` | 15.4, 11.8 |
| `physics.index-dynamic` | 3.1 |
| `physics.publish` | 3.7 |

Later changes took a little off several rows. What sleeps costs nothing: a town of 1,000,000 parts with 10,000 moving
takes 10.6 ms a tick, and 7.3 ms with 100,000 parts.

Device bodies, 100,000 mixed, one 1/60 s step on an RTX 4090: 1.3 ms falling, 2.9 landing, 6.4 piled, 2.0 asleep.

Measure with `just bench suite.engine.physics.bench.stress-replay`, which replays moments of the demo and hashes the
state. Compare two binaries in turns (`just bench --a ... --b ...`), because single runs differ by a factor of two on a
busy machine. A change that should alter no result must give the same hash at every moment and with 0, 1 and many
workers. Short recordings are not enough: one change was equal for 60 ticks and differed from tick 145.

## Tried and refused

Each was built and measured unless it says otherwise. Do not build it again without a new reason.

**The descent**

- Packing rows of several contacts into lanes (row solver): the sweeps won 1.2 to 1.8 ms, packing lost 3.1 to 4.3.
- Updating a contact right after its later body, for fewer waits: 5% slower at best tick. The waits are not the cost.
- One count of finished blocks for each worker and step: no change.
- Bodies of a wave in Morton order: 1.1% more cycles. Entity order keeps neighbours close already.
- 12 or 16 workers and not 24: fewer cycles in `Cube`, 17.5% slower when 100,000 blocks churn.
- Prefetching a body's contacts, and forced inlining: nothing. It waits for arithmetic and not for memory.
- Making the body order on workers: slower. Making the links there: 0.14 ms, too little for the code.

**Contacts and setup**

- Finding each contact's kept impulses in one walk before setup: setup 14% slower.
- Skipping the second axis test of a box pair that does not touch: not built, it is 0.7% of cycles.
- Writing the solver's order of manifolds on workers: level in two of three rounds.
- Friction kept in world space between steps: a heap settles no differently.

**Indexes**

- A dynamic grid that is edited and not built again: not built. 5 to 40% of the bodies change cells in a tick.
- A box walk that reads a proxy's first cell from its bounds: 7.4% more cycles.
- Charging the work budget inline in grid walks: fewer instructions, the same cycles.
- Copying the proxies and measuring the cell size on workers: the whole build took as long or longer.
- A box with room ahead for a still part that a script keeps moving: faster in `StressMirrors`, and another result in
  `StressPhysics`. Likely because a query is charged for each node, so the shape of the tree reaches the work budget.

**Fast bodies**

- Skipping the gather for slow bodies: not built. The casts are not symmetric, and the charges decide which bodies are
  parked, so the answer would change.
- Keeping the axes of a swept shape that does not turn, or a ball test before a new sweep: no change.

**Sleep inside an island that moves**

A part of a heap slept while the rest moved, with a rested body beside each mover kept awake as its edge.

| | Off | On |
|---|---|---|
| `Cube`, 440 ticks, asleep at the end | 0 | about 1,250 of 10,000 |
| `Cube`, wall time | 7.40 s | 8.89 s |
| impact overlap, worst | 5.6 mm | 10.3 mm |

The descent gained less than lying down and being woken cost. A later try needs a wake watch of its own for such a part:
the broad phase pairs a moving body with a still one only when their boxes overlap, and without the watch a shoved
plank left a sleeping column in the air.
