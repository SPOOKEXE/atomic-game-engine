#pragma once

// arch-waiver public-header: forward physics API. Simulation hosts share this
// complete constraint-solver contract.

// Resolving the contacts, and telling the world what happened.
//
// Two steps of the `Phase::PostSimulation` chain, and they are here together
// because they are the two halves of one job: `Solve` decides what every
// velocity should become and `Publish` is the pass that makes it so.
//
// **Sequential impulse remains ordered where contacts conflict.** A persistent
// greedy colouring assigns whole manifolds to fixed waves. Tasks in one wave
// write disjoint movable bodies, and the barrier before the next wave preserves
// a deterministic order for contacts that share one. Independent components
// run as persistent islands. Dense, high-degree, oversized and below-threshold
// shapes retain the measured chunk fallback.
//
// **Sleeping lives here, and `scene::RigidBody` no longer carries a flag for
// it.** A body that has been still long enough loses its `scene::Motion`, which
// moves its row out of the dynamic archetype so `IntegrateMotion` and the
// dynamic half of the broad phase stop visiting it at all - the archetype move,
// done with the components that already exist rather than with a tag no query
// could exclude. `AGENTS.md` in this directory carries the whole of that
// decision.
//
// @tier L8 · shared

#include <cstddef>

namespace engine::ecs {
	class Store;
}

namespace engine::physics {

	// How many times the solver sweeps the contact list.
	//
	// **Measured**, and from two directions, because the two disagree about
	// which way to move it. Solver cost per contact is the number below.
	//
	// Cost is `benchmarks/Solver.cpp` in the `bench` preset, 3520 contacts over
	// 200 stacks of four, minimum sample with the spread beside it. Error is a
	// six-box tower dropped a millimetre apart and left for four seconds in the
	// `dev` preset, measured as the furthest any box ends up from the column it
	// started in - the number that says whether a stack stands up.
	//
	// The cost column was re-measured after the row layout changed in v0.14; the
	// error column is from the original run, because the change was arithmetic
	// - the same sweeps in the same order - and not an algorithm the drift
	// would answer differently.
	//
	// | Iterations | Solve, 3520 contacts | Per contact | Tower drift | Bottom sink |
	// |---|---|---|---|---|
	// | 4 | 819 us ± 87 | 0.23 us | 143 mm | 0.4 mm |
	// | 8 | 1118 us ± 129 | 0.32 us | 32 mm | 2.1 mm |
	// | 12 | 1473 us ± 128 | 0.42 us | 16 mm | 1.9 mm |
	// | **16** | **1785 us ± 226** | **0.51 us** | **13 mm** | **1.5 mm** |
	// | 24 | 2385 us ± 129 | 0.68 us | 24 mm | 0.7 mm |
	//
	// Sixteen, because the drift curve flattens between twelve and sixteen and
	// does not improve after - twenty-four is worse, which is a toppling tower
	// being chaotic rather than the solver getting worse, and either way it is
	// not an argument for paying a third more. Below twelve the tower visibly
	// slumps.
	//
	// Cost per contact is flat across scene size - 0.51 us at 3520 contacts,
	// 0.56 at 18040, 0.55 at 10688 in taller stacks - so it really is a
	// per-contact figure and a scene's solver budget is a multiplication.
	//
	// **The warm start is what makes sixteen enough, and it costs nothing.**
	// The same benchmark with the impulse cache emptied every tick runs in
	// 1619 us ± 114, which is inside the spread: the lookup is a binary search
	// over a sorted array. What it buys is accuracy - the same tower drifts
	// 105 mm instead of 13 with the cache emptied, because every tick starts
	// its search from zero instead of from the answer the previous tick found.
	inline constexpr size_t SOLVER_ITERATIONS = 16;

	// How much two colliders may overlap before the solver is asked to care.
	//
	// Half a millimetre. Under it the contact is reported and solved but the
	// position correction leaves it alone, which is what stops a resting stack
	// being pushed apart and falling back every tick - the shiver that has no
	// visible cause. Contacts are reported below it because a stack that only
	// notices its neighbours once they have sunk half a millimetre falls half a
	// millimetre first.
	inline constexpr float PENETRATION_SLOP = 0.0005f;

	// How much of a penetration is corrected per tick, as a fraction.
	//
	// **The correction is a separate solve against a second set of velocities
	// that only ever move positions**, which is what lets this be eight tenths
	// rather than the two tenths a correction folded into the real velocity has
	// to settle for. Folded in, the correction is energy: the bodies leave the
	// contact faster than they arrived, so a stack bounces and - worse - a box
	// at rest reports a permanent upward velocity of one tick's gravity, which
	// no sleeping threshold can tell apart from a box that is genuinely
	// creeping.
	//
	// Kept a little under one so that a deep overlap unwinds over two or three
	// ticks rather than in a single jump, which reads as a shove.
	inline constexpr float POSITION_CORRECTION = 0.8f;

	// The fastest a penetration may be unwound, in metres per second.
	//
	// A body that has been teleported into a wall, or spawned inside one, has
	// a penetration measured in metres rather than millimetres, and eight
	// tenths of it in one tick is a shape crossing the screen. The cap turns
	// that into a firm push over several ticks. It bounds only the correction,
	// never the contact itself, so nothing passes through anything while it
	// unwinds.
	inline constexpr float MAXIMUM_CORRECTION_SPEED = 3.0f;

	// Below this closing speed a contact does not bounce.
	//
	// A metre a second. Restitution applied to the small closing speed gravity
	// produces in one tick is what makes a resting box hum in place forever,
	// and the threshold is the standard answer: a real impact is well above it
	// and a resting contact is well below.
	inline constexpr float BOUNCE_THRESHOLD = 1.0f;

	// The speed under which a body counts as still, in metres per second.
	inline constexpr float SLEEP_LINEAR_SPEED = 0.05f;

	// The turn rate under which a body counts as still, in radians per second.
	inline constexpr float SLEEP_ANGULAR_SPEED = 0.15f;

	// How long a body has to stay still before it is put to sleep, in seconds.
	//
	// Half a second, which is thirty ticks at the default rate. Long enough
	// that a box bouncing gently down a slope does not sleep between bounces,
	// short enough that a settled scene is quiet before anybody notices.
	inline constexpr float SLEEP_SETTLE_SECONDS = 0.5f;

	// The fewest contact rows a solve will cut into groups.
	//
	// **Below this the solve is one run in manifold order, which is what it was
	// before v0.17 and is bit-for-bit the same answer.** Partitioning costs a
	// pass over the bodies, a sort and a counting pass, and it buys nothing at
	// all when there is one group to be had; a scene of a dozen crates is every
	// scene in every suite in this module, and none of them should pay for a
	// machine they cannot use.
	//
	// **It is a row count and not a worker count, and that is the load-bearing
	// half.** Choosing the path from `Jobs::WorkerCount()` would make the
	// trajectory of a scene a function of the machine it ran on: a recording
	// taken with a pool and replayed without one would take the other path and
	// diverge, and nothing would say so. A row count is a property of the scene,
	// so the two runs agree.
	//
	// Two thousand is where `engine.physics.bench.solver` puts the crossover:
	// the partition costs about as much as one sweep of the rows it partitions,
	// and there are sixteen sweeps to win it back from.
	//
	// @since v0.17
	inline constexpr size_t PARALLEL_SOLVE_ROWS = 2048;

	// How many groups a partitioned solve aims to produce.
	//
	// **A constant rather than a multiple of the worker count**, for
	// `PARALLEL_SOLVE_ROWS`' reason: the chunk size is derived from this, the
	// groups are derived from the chunk size, and the row order is derived from
	// the groups - so a number that moved with the machine would move the
	// answer with it.
	//
	// Comfortably more than the widest pool this engine expects, because groups
	// are not the same size as each other: a chunk holding a pile has many times
	// the rows of one holding a wall, and a dispatch with one group per worker
	// finishes when the largest finishes. Several per worker is what lets the
	// short ones fill in around the long ones.
	//
	// @since v0.17
	inline constexpr size_t SOLVE_GROUP_TARGET = 64;

	// The most colours a contact graph may take, which is the width of the
	// per-body claim mask. A dense pile settles at about thirty; the waves all
	// run in one dispatch, so a wave costs a counter rather than a handover.
	// A graph needing more, such as a high-degree star, keeps the chunk path.
	inline constexpr size_t SOLVER_COLOR_MAX_WAVES = 64;
	// Two-wave chains are faster through the chunk path on the release benchmark.
	// A lattice needs at least three waves before its eliminated border work pays
	// for the fixed colour barriers.
	inline constexpr size_t SOLVER_COLOR_MIN_WAVES = 3;
	// Solvercolorminblocksperwave used by this object.
	inline constexpr size_t SOLVER_COLOR_MIN_BLOCKS_PER_WAVE = 4;
	// Below this many rows, the fixed colour-wave barriers do not repay their
	// setup. The rejected decision is still cached by the exact topology key.
	inline constexpr size_t SOLVER_COLOR_MIN_ROWS = 8192;
	// Colouring is for a large connected island. Many separate stacks produce
	// valid colours but too many barriers, so one movable component must own at
	// least this fraction of dynamic-dynamic manifold blocks before it is used.
	inline constexpr size_t SOLVER_COLOR_MIN_COMPONENT_BLOCK_FRACTION_DENOMINATOR = 2;
	// One task keeps several independent manifold blocks together. The unit is
	// still a block, never a point row, while amortising queue claims on chains
	// and lattices whose individual contacts are deliberately tiny.
	inline constexpr size_t SOLVER_COLOR_BLOCKS_PER_TASK = 64;
	// Manifold blocks per claim in the colour sweeps, where one dispatch serves
	// every wave and a claim is one atomic add. Smaller than the per-task count
	// above because a dense pile's wave holds under a thousand blocks and has
	// to spread across the whole pool; 16 measured best on the pile rows
	// against 64.
	inline constexpr size_t SOLVER_COLOR_SWEEP_BLOCK = 16;

	// Several independent islands avoid both chunk-border work and colour-wave
	// barriers. These fixed scene-shape gates were measured in the release solver
	// rows: fewer than four tasks loses to one chunk dispatch, while a dominant
	// island is better served by persistent colouring or the chunk fallback.
	//
	// @since v0.22
	inline constexpr size_t SOLVER_ISLAND_MINIMUM = 4;
	// Configured limit for solverislandmaximum.
	inline constexpr size_t SOLVER_ISLAND_MAXIMUM = 1024;
	// A huge active world already has enough chunk work. Its full exact graph is
	// expensive to rebuild while contact pairs churn, so it retains the proven
	// chunk path before allocating or walking island state.
	inline constexpr size_t SOLVER_ISLAND_DISCOVERY_MAXIMUM_BODIES = 8192;
	// Solverislandlargestsharenumerator used by this object.
	inline constexpr size_t SOLVER_ISLAND_LARGEST_SHARE_NUMERATOR = 1;
	// Solverislandlargestsharedenominator used by this object.
	inline constexpr size_t SOLVER_ISLAND_LARGEST_SHARE_DENOMINATOR = 2;

	// How many sweeps a worker does over its own group before rejoining.
	//
	// **A handover costs about as much as a sweep, so sixteen of them would
	// spend half the solve starting.** Measured on ten thousand boxes in
	// `engine.physics.bench.solver`, one dispatch of the groups is 2.9 ms of
	// worker time finished in 376 us of wall - of which roughly 190 us is
	// waking twenty-three threads and joining them again. Sixteen dispatches is
	// three milliseconds of that, against a solve that is eight.
	//
	// **It is sound because the groups are independent, not because it is
	// approximately sound.** No two groups name a body the solver may write, so
	// a worker sweeping its own group has nothing to hear from any other worker
	// between one sweep and the next. The only rows that couple two groups are
	// the border ones, and the barrier before those is the one that is kept.
	//
	// What it costs is how fast news crosses a chunk face: with four sweeps per
	// round there are four rounds rather than sixteen, so a stack straddling a
	// chunk boundary hears about the load above it four times instead of
	// sixteen. Every row still gets `SOLVER_ITERATIONS` sweeps.
	//
	// **Four, and both quality columns are what chose it.** Cost is
	// `engine.physics.bench.solver`'s tallest row in the `bench` preset - ten
	// thousand boxes in five hundred stacks of twenty, about fifty thousand
	// contact rows. Accuracy is `tests/SolverGroups.cpp`'s "a partitioned stack
	// still stands up" in the `ci` preset: a hundred and twenty-eight towers of
	// eight, two simulated seconds, drift being the furthest any box ends up
	// from the column it started in and sink being the furthest any box ends up
	// below where it started.
	//
	// | Sweeps | Rounds | Solve, 10k boxes | Drift | Sink |
	// |---|---|---|---|---|
	// | 1 | 16 | 8.45 ms | 142 mm | 0 mm |
	// | 2 | 8 | 7.72 ms | 110 mm | 0 mm |
	// | **4** | **4** | **7.57 ms** | **206 mm** | **0 mm** |
	// | 8 | 2 | 7.10 ms | 438 mm | 28 mm |
	//
	// **Sink is the column that decides it and drift is the one that looks like
	// it should.** A toppling tower is chaotic, so drift moves in both
	// directions for reasons that are not the solver - 110 mm at two sweeps is
	// below the sixteen-round figure and means nothing. Sink is convergence: it
	// is zero for as long as the contacts are being solved enough, and at eight
	// sweeps per round it is not. Eight is also where drift leaves the band the
	// other three sit in.
	//
	// Above four the curve is flat anyway - 7.10 ms against 7.57 is six per cent
	// for a stack that has started to sag.
	//
	// **Must divide `SOLVER_ITERATIONS`**, which a `static_assert` in `Solve`
	// enforces: it would otherwise silently give every row fewer sweeps than the
	// constant beside it promises.
	//
	// @since v0.17
	inline constexpr size_t SOLVE_SWEEPS_PER_BATCH = 4;

	// How many manifolds one worker takes at a time while their bodies are
	// located.
	//
	// Two binary searches over an array that has outgrown the cache, which is
	// two chains of dependent loads and almost no arithmetic. Wider than
	// `GATHER_GRAIN` because each index is cheaper.
	//
	// @since v0.17
	inline constexpr size_t LOCATE_GRAIN = 256;

	// How many manifolds one worker takes at a time while setting rows up.
	//
	// **Chosen against the shape of the body rather than measured to the row**,
	// which `parallel/AGENTS.md` allows for a body this size: setting up one
	// manifold is up to four contacts, each three prepared axes - six angular
	// responses and two cross products apiece - and a binary search over the
	// impulse cache. That is hundreds of nanoseconds, so the handover pays at a
	// few dozen and the default 4096 would refuse to dispatch a scene of ten
	// thousand contacts at all.
	//
	// Sixty-four rather than one because a range claim is an atomic and a
	// manifold is not expensive enough to be worth one each.
	//
	// @since v0.17
	inline constexpr size_t SETUP_GRAIN = 64;

	// How far a contact point may move between ticks and still inherit last
	// tick's impulse, in metres.
	//
	// Two centimetres. A resting contact moves by fractions of a millimetre, so
	// this only has to be wider than the jitter, and narrower than the gap
	// between two points of one manifold on any shape worth stacking. A point
	// sliding faster than 1.2 m/s at sixty hertz starts cold, which costs
	// nothing: sliding friction sits at its Coulomb limit within one sweep.
	inline constexpr float WARM_START_MATCH_DISTANCE = 0.02f;

	// The heaviest a body may present itself, against a body it rests on, as a
	// multiple of that body's mass.
	//
	// **Sequential impulse cannot carry a heavy body on a light one**: each
	// sweep moves a load through a contact in proportion to the lighter mass,
	// so a 1000 kg crate on a column of 1 kg boxes sank through it at close to
	// free fall and the column burst sideways. Where a body rests on (is deeper
	// than, by `SolverBody::Depth`) one more than four times lighter, its
	// inverse mass and inertia are scaled up in that contact's rows until the
	// ratio is four. The column then stands; the price is that the contact
	// transmits the load of a body four times the lighter one's mass rather
	// than the real one, so the bodies below feel less weight - and less
	// friction - than they would. Bodies side by side are never scaled.
	//
	// Four, from `benchmarks/RigidQuality.cpp`'s mass-ratio scene (sixteen-box
	// columns with a 1000 kg top) over 960 ticks: at 2 and 4 no column fell;
	// at 3, 5 and 10 some leaned over during the long tail and at 20 most did.
	// The tail is chaotic, so the single run per value is a guide and not a
	// curve.
	inline constexpr float SOLVER_MASS_RATIO = 4.0f;

	// Sweeps the support pass makes over one body's supporting contacts.
	// The lower bodies are fixed by then, so this is one body against
	// immovable ones - four points of a face settle in a few sweeps.
	inline constexpr size_t SOLVER_SUPPORT_SWEEPS = 4;

	// The fastest a supporting body may move for the support pass to hold the
	// body on it, in metres per second. The pass treats the support as
	// immovable, which conserves nothing: applied to a box knocked into
	// another at speed it launches the struck one. Measured on the wall-impact
	// scene, where without this limit boxes were still flying at 13 m/s after
	// four seconds.
	inline constexpr float SUPPORT_MAXIMUM_SPEED = 1.0f;

	// How many of one body's supporting rows the support pass applies
	// friction on. Sixteen is four face contacts.
	inline constexpr size_t SUPPORT_FRICTION_ROWS = 16;

	// The closing speed, in metres per second, below which the support pass
	// leaves a body alone. A resting body the sweeps have already settled
	// costs one probe per supporting row and no solve.
	inline constexpr float SUPPORT_SLACK = 0.001f;

	// Bodies per worker claim in one depth level of the support pass.
	inline constexpr size_t SUPPORT_GRAIN = 512;

	// The fewest bodies one depth level of the support pass needs before it is
	// dispatched. A level is a few rows per body and a column has one level
	// per box, so dispatching every level cost a pool handover per box of
	// height: 256 columns of sixteen paid 2 ms in `engine.physics.bench.solver`
	// for work worth a tenth of that.
	inline constexpr size_t SUPPORT_DISPATCH_BODIES = 4096;

	// How fast a neighbour has to be moving to wake a sleeping body.
	//
	// Deliberately above `SLEEP_LINEAR_SPEED`: a body that is itself about to
	// fall asleep must not keep waking the one it is resting on, which is a
	// pair that never settles and never stops costing a solve.
	inline constexpr float WAKE_SPEED = 0.1f;

	// Applies contact impulses to every body a manifold names.
	//
	// `Phase::PostSimulation`, after `NarrowPhase` and before `Publish`.
	// Gathers the bodies, layers them by contact depth from immovable ones,
	// sets up one row per contact point, warm-starts from the previous tick's
	// impulses matched by contact position, sweeps `SOLVER_ITERATIONS` times,
	// then runs the support pass from the ground up. Writes
	// `PhysicsWorld::Bodies` and leaves the components alone; `Publish` is what
	// touches the store.
	//
	// Trigger manifolds are gathered and never solved - a trigger reports and
	// applies no impulse.
	//
	// @param store The world to solve.
	// @tick
	void Solve(ecs::Store &store);

	// Writes the solved velocities back and emits the contact events.
	//
	// `Phase::PostSimulation`, last. Three jobs, all of them writes the earlier
	// steps deliberately did not make: `scene::Motion` for every body the
	// solver moved, `PhysicsWorld::Events` for every pair that began, persisted
	// or ended, and the archetype move for a body that fell asleep or woke up.
	//
	// @param store The world to write to.
	// @tick
	void Publish(ecs::Store &store);
}
