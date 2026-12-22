// A whole physics tick, and the scenes that make one go wrong.
//
// **The other four suites here each measure one phase, and a tick is not the
// sum of them.** `Broadphase.cpp` knows what building the pair list costs,
// `NarrowPhase.cpp` what generating a manifold costs, `Solver.cpp` what a
// contact costs to solve and `Integrate.cpp` what stepping a body costs. What
// none of them can say is what a *frame* of physics costs, because each of the
// phases feeds the next: a broad phase that produces twice the pairs makes the
// narrow phase do twice the work and the solver do more than twice, and the
// only place that compounding is visible is a row that runs all of them.
//
// So every row here runs the tick the scheduler actually registers, in the order
// `Pipeline.cpp` composes it - integrate, sweep the fast bodies, sync the index,
// broad phase, narrow phase, solve, publish - and changes only the *scene*.
//
// **The scene shapes are the point, not the body count.** Physics does not get
// slow because a world is large; it gets slow because of what is in it, and the
// cases that hurt are cases a game reaches by accident:
//
// - **Everything in one pile.** A broad-phase grid is a constant factor right up
//   until every body lands in one cell, at which point the pair list is
//   quadratic and the narrow phase inherits it. A game reaches this by dropping
//   a crate spawner in a corner and forgetting about it.
// - **Everything asleep.** A steady world is mostly bodies that have not moved
//   for a second, and the whole reason the resting list exists is to keep them
//   out of the solve. Whether that actually saves anything is a claim nothing
//   here checked before this file.
// - **Everything woken every tick.** The other side of the same claim, and what
//   a script that writes a velocity to every body per tick produces.
// - **Fast bodies.** `SweepFastBodies` runs a swept test for anything moving far
//   enough to tunnel, and it runs between the integrate and the index rebuild
//   where nothing was measuring it.
//
// **The sleep pair is the most valuable rows in the file.** A sixteen-thousand-
// body world with every body asleep ticks in under a millisecond; the same world
// with every body woken before each tick costs about thirty times that. A
// sleeping body loses its `Motion`, so it leaves the integrate and the dynamic
// index, and a contact between two of them is never generated.
//
// Every scene is built once, ticked a few times so the warm start is warm and
// the resting list has settled, and then measured. A first tick is the one tick
// a game never spends most of its time in.

#include "../tests/fixtures/SteppingScene.hpp"

#include <engine/core/Random.hpp>
#include <engine/core/types/Ray.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/BodyMotion.hpp>
#include <engine/physics/Broadphase.hpp>
#include <engine/physics/Integrate.hpp>
#include <engine/physics/NarrowPhase.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/physics/Query.hpp>
#include <engine/physics/Solver.hpp>
#include <engine/scene/Components.hpp>
#include <engine/testing/Bench.hpp>

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

// Private: the resting list is what the sleep rows read and the wake row
// empties, and emptying it is the only way to measure an awake scene without
// changing what is in it.
#include "HookNumbers.hpp"

TEST_SUITE_ID("engine.physics.bench.stepping")

using engine::core::Random;
using engine::core::Ray;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::physics::BroadPhase;
using engine::physics::IntegrateMotion;
using engine::physics::NarrowPhase;
using engine::physics::PhysicsWorld;
using engine::physics::Publish;
using engine::physics::Raycast;
using engine::physics::Solve;
using engine::physics::SyncBroadphase;
using engine::scene::Motion;
using engine::scene::Transform;
using engine::testing::Consume;

namespace stepping_bench {
	using engine::physics::testing::BuildScene;
	using engine::physics::testing::LARGE;
	using engine::physics::testing::Layout;
	using engine::physics::testing::MEDIUM;
	using engine::physics::testing::SMALL;
	using engine::physics::testing::Tick;

	// A scene, built once per shape and kept.
	//
	// Deterministic - every position comes from `Random::Range` on the body's
	// own index rather than from a stream - so two runs measure the same world.
	//
	// `copy` keeps a second, separate world of the same shape, for a row that
	// changes its world in a way the rows after it must not inherit.
	Store &World(Layout layout, size_t count, int copy = 0) {
		static std::vector<std::pair<std::tuple<int, size_t, int>, std::unique_ptr<Store>>> built;
		const auto key = std::make_tuple(static_cast<int>(layout), count, copy);
		for (auto &[held, store] : built) {
			if (held == key) {
				return *store;
			}
		}

		auto store = BuildScene(layout, count, 4.0f);

		// Settle. Ten ticks is enough that the warm start is warm; for the
		// stacked layouts it is also enough that most of the scene has stopped
		// moving, which is the state the sleep rows below are about.
		// The last of them prints what its stages did.
		for (int tick = 0; tick < 9; tick++) {
			Tick(*store);
		}
		static constexpr const char *LAYOUTS[] = {"stacks", "pile", "scattered", "mixed"};
		const auto shape = static_cast<size_t>(layout);
		const std::string label =
			std::to_string(count) + " bodies, " +
			(shape < std::size(LAYOUTS) ? LAYOUTS[shape] : "layout " + std::to_string(shape));
		engine::physics::bench::PrintHookNumbers(*store, label, [](Store &world) { Tick(world); });

		built.emplace_back(key, std::move(store));
		return *built.back().second;
	}

	// How many bodies the world holds asleep.
	size_t RestingCount(const Store &store) {
		return store.Resource<PhysicsWorld>()->SleepingBodies();
	}

	// Writes every body's own velocity back through `SetLinearVelocity`, which
	// is what a script doing that each tick does: the body leaves the resting
	// list and gets its `Motion` back, so the next tick integrates, indexes and
	// solves all of them.
	//
	// **Emptying the resting list alone wakes nothing.** A sleeping body has
	// already lost its `Motion`, and only `Publish` gives one back, to a body
	// the solver found in a contact - so a settled world with its list cleared
	// still has no moving rows and ticks in microseconds.
	void WakeEverything(Store &store) {
		static std::vector<Entity> bodies;
		bodies.clear();
		store.Query<const engine::scene::RigidBody>().Each(
			[](Entity entity, const engine::scene::RigidBody &) { bodies.push_back(entity); }
		);
		for (const Entity body : bodies) {
			engine::physics::SetLinearVelocity(store, body, engine::physics::LinearVelocity(store, body));
		}
	}
}

using namespace stepping_bench;

// --- how a whole tick grows ---------------------------------------------------
//
// Four times the bodies between the first two rows and four again to the third.
// A tick that grows fourfold each time is one whose phases are all linear in the
// body count; anything steeper is the pair list growing faster than the scene,
// which is what the pile row below shows on purpose.

BENCH("Tick · 1000 bodies in stacks", 1) {
	Store &store = World(Layout::Stacks, SMALL);
	Tick(store);
	Consume(store.Resource<PhysicsWorld>()->Manifolds().size());
}

BENCH("Tick · 4000 bodies in stacks", 1) {
	Store &store = World(Layout::Stacks, MEDIUM);
	Tick(store);
	Consume(store.Resource<PhysicsWorld>()->Manifolds().size());
}

BENCH("Tick · 16,000 bodies in stacks", 1) {
	Store &store = World(Layout::Stacks, LARGE);
	Tick(store);
	Consume(store.Resource<PhysicsWorld>()->Manifolds().size());
}

// --- the scene shapes ---------------------------------------------------------

BENCH("Tick · 4000 bodies spread out, each touching only the floor", 1) {
	// **The floor cost of a tick**, with body-against-body contact taken out of
	// it. Every body has exactly one contact - the ground - where a stack has
	// several, so against the stacked row of the same size the difference is
	// what *stacking* costs rather than what physics costs. As measured that is
	// most of it: a spread-out world is around an eighth of a stacked one at the
	// same body count.
	Store &store = World(Layout::Scattered, MEDIUM);
	Tick(store);
	Consume(store.Resource<PhysicsWorld>()->Manifolds().size());
}

BENCH("Tick · 4000 bodies in one pile", 1) {
	// **The failure a grid is supposed to prevent, arranged so it cannot.**
	// Every body sits inside one four-metre cell, so the broad phase has nothing
	// to separate and hands the narrow phase a pair list that grows with the
	// square of the pile. A game reaches this by putting a spawner in a corner.
	//
	// Read against the stacked row: as measured it is over ten times the cost
	// for the same four thousand bodies, off the back of about seven times the
	// contacts - so the pipeline is worse than linear in the pile as well as the
	// pile being worse than linear in the bodies. That ratio is the number to
	// quote at anybody who wants to know why the cell size is a parameter.
	Store &store = World(Layout::Pile, MEDIUM);
	Tick(store);
	Consume(store.Resource<PhysicsWorld>()->Manifolds().size());
}

BENCH("Tick · 4000 fast bodies needing a sweep", 1) {
	// `SweepFastBodies` runs between the integrate and the index rebuild and
	// nothing measured it before this row. A body moving further per step than
	// its own depth would tunnel without it, so the cost is the price of walls
	// that hold, paid per fast body per step - which a game full of projectiles
	// pays a lot of.
	//
	// **Not a subtraction against the stacked row.** Bodies falling at sixty
	// metres a second never settle into stacks, so this scene has different
	// contacts in it and reads *cheaper* than the settled one despite doing
	// strictly more work per body. Take it as the absolute cost of a tick full
	// of sweeping, not as what a sweep adds.
	Store &store = World(Layout::Fast, MEDIUM);
	Tick(store);
	Consume(store.Resource<PhysicsWorld>()->Manifolds().size());
}

// --- what sleeping is worth ---------------------------------------------------
//
// The same scene, the same tick, and the only difference is whether the resting
// list is allowed to hold anything. This is the ratio between what a shipped
// game pays and what a benchmark of a falling scene would have predicted.

BENCH("Tick · 16,000 bodies settled and mostly asleep", 1) {
	// A steady world: props that have not moved for a second, which is what a
	// room looks like once a player has stopped throwing things at it.
	Store &store = World(Layout::Stacks, LARGE);
	Tick(store);
	Consume(RestingCount(store));
}

BENCH("Tick · 16,000 bodies woken every tick", 1) {
	// **The same scene with every body woken before every tick**, which is
	// what a script writing a velocity to everything produces and what the
	// engine would cost if resting did nothing.
	//
	// The velocity writes are inside the measurement, which makes this row a
	// slight over-estimate rather than an under-estimate - the safe direction
	// for a figure being used to justify a mechanism.
	// Its own copy of the scene, so the settled rows below still read a world
	// that is asleep.
	Store &store = World(Layout::Stacks, LARGE, 1);
	WakeEverything(store);
	Tick(store);
	Consume(store.Resource<PhysicsWorld>()->Manifolds().size());
}

BENCH("Resting count · 16,000 bodies settled", 1) {
	// Not a cost, a denominator. The pair of rows above is only meaningful
	// alongside how much of the scene was actually asleep for them, and for this
	// scene it is all sixteen thousand of them.
	Store &store = World(Layout::Stacks, LARGE);
	Consume(RestingCount(store));
}

// --- where a settled tick actually goes ---------------------------------------
//
// Each phase alone over the fully-settled world, in the order the tick runs
// them. Every one is near zero, which is the sleep pair above seen phase by
// phase: an asleep world hands every phase almost nothing to do.

BENCH("SyncBroadphase only · 16,000 bodies settled", 1) {
	Store &store = World(Layout::Stacks, LARGE);
	SyncBroadphase(store);
	Consume(store.Resource<PhysicsWorld>()->Manifolds().size());
}

BENCH("BroadPhase only · 16,000 bodies settled", 1) {
	Store &store = World(Layout::Stacks, LARGE);
	BroadPhase(store);
	Consume(store.Resource<PhysicsWorld>()->Manifolds().size());
}

BENCH("NarrowPhase only · 16,000 bodies settled", 1) {
	Store &store = World(Layout::Stacks, LARGE);
	NarrowPhase(store);
	Consume(store.Resource<PhysicsWorld>()->Manifolds().size());
}

BENCH("Solve only · 16,000 bodies settled", 1) {
	Store &store = World(Layout::Stacks, LARGE);
	Solve(store);
	Consume(store.Resource<PhysicsWorld>()->Manifolds().size());
}

// --- what a script asks the world ---------------------------------------------

BENCH("Raycast · 10k rays into a 16,000 body world", 10'000) {
	// **Per script call, and a script can make thousands per tick.** A weapon
	// trace, a ground check, a line of sight - each is one of these, and they
	// run against the same index the broad phase just rebuilt. It is the only
	// physics call a game makes that is not on the tick's own critical path,
	// which is exactly why it is the one that gets called carelessly.
	Store &store = World(Layout::Stacks, LARGE);
	size_t hits = 0;
	for (uint32_t cast = 0; cast < 10'000; cast++) {
		const Ray ray{
			Vector3{Random::Range(cast, 3, -48.0f, 48.0f), 40.0f, Random::Range(cast, 5, -48.0f, 48.0f)},
			Vector3{0.0f, -1.0f, 0.0f},
		};
		hits += Raycast(store, ray, 100.0f).has_value() ? 1 : 0;
	}
	Consume(hits);
}

BENCH("RaycastBatch · 10k rays into a 16,000 body world", 10'000) {
	// The same rays as the single-cast row above, handed over as one batch:
	// what particles and weather columns do now. The difference between the
	// two rows is the job pool's share.
	Store &store = World(Layout::Stacks, LARGE);
	static std::vector<engine::physics::RaycastRequest> rays;
	static std::vector<std::optional<engine::physics::ColliderHit>> hits;
	rays.clear();
	for (uint32_t cast = 0; cast < 10'000; cast++) {
		rays.push_back({
			Ray{
				Vector3{Random::Range(cast, 3, -48.0f, 48.0f), 40.0f, Random::Range(cast, 5, -48.0f, 48.0f)},
				Vector3{0.0f, -1.0f, 0.0f},
			},
			100.0f,
		});
	}
	hits.assign(rays.size(), std::nullopt);
	engine::physics::RaycastBatch(store, rays, {}, hits);
	size_t found = 0;
	for (const auto &hit : hits)
		found += hit.has_value() ? 1 : 0;
	Consume(found);
}

BENCH("Raycast · 1k diagonal rays across a 16,000 body world", 1'000) {
	// Long rays at a shallow angle, so their segment bounds cover the world:
	// a line-of-sight or a tracer, and the case a walk by bounding box
	// rather than by the ray itself turns into a scan of every body.
	Store &store = World(Layout::Stacks, LARGE);
	size_t hits = 0;
	for (uint32_t cast = 0; cast < 1'000; cast++) {
		const Vector3 from{
			-60.0f, Random::Range(cast, 7, 0.5f, 30.0f), Random::Range(cast, 9, -60.0f, 60.0f)
		};
		const Vector3 to{60.0f, Random::Range(cast, 11, 0.5f, 30.0f), Random::Range(cast, 13, -60.0f, 60.0f)};
		const Ray ray{from, (to - from).Unit()};
		hits += Raycast(store, ray, (to - from).Magnitude()).has_value() ? 1 : 0;
	}
	Consume(hits);
}

BENCH("Raycast · 10k rays that hit nothing", 10'000) {
	// A miss walks the index and returns, which is the shape a line-of-sight
	// check has whenever there is a line of sight. It must not cost more than a
	// hit, because a hit stops early and a miss does not.
	Store &store = World(Layout::Stacks, LARGE);
	size_t hits = 0;
	for (uint32_t cast = 0; cast < 10'000; cast++) {
		const Ray ray{
			Vector3{Random::Range(cast, 3, -48.0f, 48.0f), 400.0f, Random::Range(cast, 5, -48.0f, 48.0f)},
			Vector3{0.0f, 1.0f, 0.0f},
		};
		hits += Raycast(store, ray, 100.0f).has_value() ? 1 : 0;
	}
	Consume(hits);
}
