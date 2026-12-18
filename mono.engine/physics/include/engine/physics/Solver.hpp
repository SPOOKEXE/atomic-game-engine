#pragma once

// arch-waiver public-header: forward physics API. Simulation hosts share this
// complete constraint-solver contract.

// Resolving the contacts, and telling the world what happened.
//
// Two steps of the `Phase::PostSimulation` chain, and they are here together
// because they are the two halves of one job: `Solve` decides what every
// velocity should become and `Publish` is the pass that makes it so.
//
// **One augmented vertex block descent over bodies.** Every iteration solves each
// body's six by six system against everything touching it, then turns what each
// constraint still failed to hold into its multiplier. Bodies that share no
// constraint are solved side by side: islands as whole tasks, and one large
// island by waves of bodies no two of which touch. Every order is canonical, so
// the answer does not depend on how many workers there are. The comparison that
// chose it is in `docs/system-plans/physics-expansion.md`.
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

	// How many times the solver visits every body in one step.
	//
	// Fifteen. Multipliers are warm started, so a resting scene needs very few;
	// the rest buy stiffness when load arrives suddenly. Measured on
	// `rigid-quality`: ten let the 1000 kg box sink 4 mm into 1 kg stacks and
	// fifteen 3 mm, and twenty changed nothing a scene would show.
	inline constexpr size_t SOLVER_ITERATIONS = 15;

	// The same for an island only joints hold, each solved with all the others.
	// What is left to repeat is following the bodies as they turn.
	inline constexpr size_t SOLVER_CLUSTER_ITERATIONS = 5;

	// The most bodies one may be coupled to when its turn comes in solving a
	// joint cluster whole. The work of a body is the square of this. A chain and
	// a ragdoll need one, a ladder two, a net of twelve by twelve about ten; past
	// it the set is swept like everything else.
	inline constexpr size_t SOLVER_CLUSTER_FRONT = 16;

	// How many times stiffer than the mass it moves a joint's row is when the
	// bodies on both sides are solved together. Between two that are not, a row
	// this stiff would hold each where the other stood a sweep ago.
	inline constexpr float SOLVER_CLUSTER_STIFFNESS = 1e4f;

	// How far a cluster's equations may move before they are factored again: the
	// share of its own size a joint's directions and levers may change by, and the
	// share by which everything else that holds a body may stiffen or give. A sweep
	// answers with the factor it has, and the next starts from what that missed.
	//
	// A turn is missed by its square times `SOLVER_CLUSTER_STIFFNESS`, one part in a
	// hundred here. At ten times this turn a chain wedged in its post came apart,
	// and at thirty every chain did.
	//@{
	inline constexpr float SOLVER_FACTOR_TURN = 1e-3f;
	inline constexpr float SOLVER_FACTOR_HOLD = 0.25f;
	//@}

	// Visits after a body's velocity is decided, which only move it. They take up
	// overlap and joint error left over from earlier steps, so doing it adds no
	// speed to anything.
	inline constexpr size_t SOLVER_SETTLING_SWEEPS = 2;

	// How much speed a constraint's load is worth, in metres per second (radians
	// for an angular row). A row is as stiff as the mass it moves plus its
	// impulse over this: a light box under a heavy one then holds it as firmly
	// as another heavy one would. Lower is stiffer, and below a tenth the sweeps
	// no longer converge in fifteen iterations.
	//
	// A pair that closes fast uses a share of its closing speed instead, because
	// the impulse of a blow is a mass times that speed. Without it a ball struck
	// at 40 m/s gets a row a hundred times stiffer than the balls, and the sweeps
	// end before the momentum has changed hands.
	inline constexpr float SOLVER_LOAD_SPEED = 0.2f;

	// That share. At a quarter two equal balls settle to a thousandth of their
	// speed, and a pile struck hard still holds itself apart.
	inline constexpr float SOLVER_BLOW_SHARE = 0.25f;

	// The most load a row answers, as a multiple of the mass it moves. A body
	// squeezed between two things that will not move has no answer, and its rows
	// would otherwise push harder every step for as long as it is held there.
	// Real loads stay far below it: a tonne resting on a gram reaches a tenth.
	inline constexpr float SOLVER_LOAD_LIMIT = 1e7f;

	// How many constraints along a blow's closing speed is felt, halved at each.
	inline constexpr size_t SOLVER_BLOW_REACH = 4;

	// How nearly last step's constraints must cancel what has pushed a body since
	// for the solve to start from last step's velocity. A resting body has gained
	// one step of gravity that its contacts are about to take away again, so
	// starting before it leaves the solve almost nothing to do. Starting a body
	// nothing holds that way makes its neighbours answer a push that is not there.
	inline constexpr float SOLVER_STEADY_FRACTION = 0.5f;

	// How much two colliders may overlap before the solver is asked to care.
	//
	// Half a millimetre. Under it the contact is reported and solved but the
	// position correction leaves it alone, which is what stops a resting stack
	// being pushed apart and falling back every tick - the shiver that has no
	// visible cause. Contacts are reported below it because a stack that only
	// notices its neighbours once they have sunk half a millimetre falls half a
	// millimetre first.
	inline constexpr float PENETRATION_SLOP = 0.0005f;

	// How much of an overlap, or of a joint's error, the settling sweeps take up
	// per step, as a fraction. Less than one, so a deep overlap unwinds over a few
	// steps rather than in one jump.
	inline constexpr float POSITION_CORRECTION = 0.3f;

	// The fastest a penetration may be unwound, in metres per second.
	//
	// A body that has been teleported into a wall, or spawned inside one, has
	// a penetration measured in metres rather than millimetres, and a third of
	// it in one tick is a shape crossing the screen. The cap turns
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

	// An island with at least this many constraints is solved by waves across the
	// workers. Smaller ones are whole tasks for one worker each.
	//
	// **A property of the scene, never of the machine**: both paths do the same
	// arithmetic in the same order, so this is only a matter of cost.
	//
	// One block of touching boxes four high, `bench`, 23 workers on a loaded
	// 24 thread machine, fastest solves: 1,078 contacts take 2.1 ms whole and
	// 2.9 ms by waves, 2,356 take 4.6 and 4.2, and 4,972 take 10.1 and 5.1. A wave
	// of a small island is a few bodies, which cost less than handing them out.
	inline constexpr size_t SOLVER_WIDE_ISLAND = 2048;

	// The constraints that make one task of small islands. A solve with less than
	// two tasks' worth stays on the calling thread.
	//
	// Stacks of four boxes measured the same way: 64 contacts take 157 us on one
	// thread and 97 in tasks of 32, 256 take 629 and 191, and 1,024 take 2.5 ms and
	// 0.52. Tasks of 128 took twice as long up to 256 contacts, and tasks of 16
	// gain under 50 us at any size.
	inline constexpr size_t SOLVER_ISLAND_TASK = 32;

	// Bodies of a wave, and constraints of a multiplier update, one worker claims
	// at a time.
	//@{
	inline constexpr size_t SOLVER_BODY_CLAIM = 16;
	inline constexpr size_t SOLVER_CONSTRAINT_CLAIM = 64;
	//@}

	// Manifolds one worker takes at a time while contacts are prepared or stored.
	inline constexpr size_t SOLVER_PREPARE_GRAIN = 64;

	// How far a contact point may move between ticks and still inherit last
	// tick's impulse, in metres.
	//
	// Two centimetres. A resting contact moves by fractions of a millimetre, so
	// this only has to be wider than the jitter, and narrower than the gap
	// between two points of one manifold on any shape worth stacking. A point
	// sliding faster than 1.2 m/s at sixty hertz starts cold, which costs
	// nothing: sliding friction sits at its Coulomb limit within one sweep.
	inline constexpr float WARM_START_MATCH_DISTANCE = 0.02f;

	// How fast a neighbour has to be moving to wake a sleeping body.
	//
	// Deliberately above `SLEEP_LINEAR_SPEED`: a body that is itself about to
	// fall asleep must not keep waking the one it is resting on, which is a
	// pair that never settles and never stops costing a solve.
	inline constexpr float WAKE_SPEED = 0.1f;

	// Solves every contact of this step.
	//
	// `Phase::PostSimulation`, after `NarrowPhase` and before `Publish`. Gathers
	// the bodies the manifolds name, orders them into islands and waves, starts
	// from the previous step's impulses matched by contact position, and runs the
	// block descent. Writes `PhysicsWorld::Bodies` and leaves the components
	// alone; `Publish` is what touches the store.
	//
	// Trigger manifolds are gathered and never solved - a trigger reports and
	// applies no impulse.
	//
	// @param store The world to solve.
	// @tick
	void Solve(ecs::Store &store);

	// Whether bodies that have rested `SLEEP_SETTLE_SECONDS` may sleep while
	// other bodies of their island still move. Off, the default, an island
	// sleeps whole. On, each still part of a moving island that touches no
	// moving body sleeps as one set; the still bodies between it and the movers
	// stay awake, and wake it once they move faster than `WAKE_SPEED`. A slower
	// one meets it as a floor. Changes behaviour, so replays differ. Workspace's
	// world only. Does nothing to a world with no physics prepared.
	//
	// @param store The world.
	// @param on    Whether still parts of moving islands sleep.
	void SetSleepInMovingIslands(ecs::Store &store, bool on);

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
