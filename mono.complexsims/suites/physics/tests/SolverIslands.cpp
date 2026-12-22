// The order the block descent works in: islands, waves, and the same answer for
// any number of workers.

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/physics/Broadphase.hpp>
#include <engine/physics/NarrowPhase.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/physics/Solver.hpp>
#include <engine/scene/Components.hpp>
#include <engine/testing/Suite.hpp>

// Private: the order is the solver's working set, and this suite is about its
// shape.
#include "PipelineInternals.hpp"
#include "RigidSolverState.hpp"
#include "SolveOrder.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <set>
#include <vector>

TEST_SUITE_ID("engine.physics.solverislands")
TEST_DEPENDS("engine.physics.narrowphase")
TEST_DEPENDS("engine.physics.solver")
TEST_DEPENDS("engine.parallel.jobs")

using namespace engine;
using core::CFrame;
using core::Vector3;
using ecs::Entity;
using ecs::Store;
using physics::BlockEdge;
using physics::BlockOrder;
using physics::PhysicsWorld;
using physics::PipelineInternals;
using physics::RigidBlocks;

namespace {
	Entity AddBox(Store &store, const Vector3 &position) {
		const Entity box = store.Create();
		store.Set<scene::Transform>(box, scene::Transform{CFrame{position}});
		store.Set<scene::Simulated>(box, scene::Simulated{});
		store.Set<scene::Motion>(box, scene::Motion{});
		store.Set<scene::RigidBody>(box, scene::RigidBody{});
		scene::Collider shape;
		shape.Extent = Vector3{0.5f, 0.5f, 0.5f};
		store.Set<scene::Collider>(box, shape);
		return box;
	}

	// Columns on one anchored floor, far enough apart to never touch.
	std::unique_ptr<Store> Columns(size_t columns, size_t height) {
		auto owned = std::make_unique<Store>("physics.solverislands");
		physics::PreparePhysicsWorld(*owned, 1.0f);
		const Entity floor = owned->Create();
		owned->Set<scene::Transform>(floor, scene::Transform{CFrame{Vector3{0.0f, -1.0f, 0.0f}}});
		scene::Collider ground;
		ground.Extent = Vector3{128.0f, 1.0f, 128.0f};
		owned->Set<scene::Collider>(floor, ground);
		for (size_t column = 0; column < columns; column++)
			for (size_t level = 0; level < height; level++)
				AddBox(
					*owned,
					Vector3{
						static_cast<float>(column % 16) * 6.0f - 48.0f,
						static_cast<float>(level) * 0.98f + 0.49f,
						static_cast<float>(column / 16) * 6.0f - 48.0f,
					}
				);
		return owned;
	}

	// One connected sheet of overlapping boxes: a single wide island.
	std::unique_ptr<Store> Sheet(size_t side) {
		auto owned = std::make_unique<Store>("physics.solverislands.sheet");
		physics::PreparePhysicsWorld(*owned, 1.0f);
		for (size_t z = 0; z < side; z++)
			for (size_t x = 0; x < side; x++)
				AddBox(*owned, Vector3{static_cast<float>(x) * 0.98f, 0.0f, static_cast<float>(z) * 0.98f});
		return owned;
	}

	void StepOnce(Store &store) {
		store.Each<scene::Motion>([](Entity, scene::Motion &motion) { motion.Linear.Y -= 9.81f / 60.0f; });
		physics::SyncBroadphase(store);
		physics::BroadPhase(store);
		physics::NarrowPhase(store);
		physics::Solve(store);
		physics::Publish(store);
	}

	// Checks every promise the order makes and returns how many islands it made.
	size_t CheckOrder(
		const std::vector<uint8_t> &movable,
		const std::vector<BlockEdge> &contacts,
		const std::vector<BlockEdge> &joints
	) {
		BlockOrder order;
		RigidBlocks blocks;
		physics::OrderBlocks(movable, contacts, joints, order, blocks);

		// Slots and bodies are one permutation, constrained movable bodies first.
		REQUIRE(order.Slot.size() == movable.size());
		for (uint32_t body = 0; body < movable.size(); body++) {
			REQUIRE(order.Body[order.Slot[body]] == body);
			CHECK((order.Slot[body] < order.MovableSlots) == (order.Island[body] != BlockOrder::NONE));
			if (movable[body] == 0) CHECK(order.Island[body] == BlockOrder::NONE);
		}

		std::vector<uint32_t> wave(order.MovableSlots, UINT32_MAX);
		uint32_t nextBody = 0, nextWave = 0, nextContact = 0, nextJoint = 0;
		uint32_t lowest = 0;
		for (const physics::BlockIsland &island : blocks.Islands) {
			CHECK(island.FirstBody == nextBody);
			CHECK(island.FirstWave == nextWave);
			CHECK(island.FirstContact == nextContact);
			CHECK(island.FirstJoint == nextJoint);
			uint32_t least = UINT32_MAX;
			for (uint32_t at = 0; at < island.WaveCount; at++) {
				const physics::BlockWave &run = blocks.Waves[island.FirstWave + at];
				CHECK(run.Count > 0);
				CHECK(run.First == nextBody);
				for (uint32_t slot = run.First; slot < run.First + run.Count; slot++) {
					wave[slot] = island.FirstWave + at;
					least = std::min(least, order.Body[slot]);
				}
				nextBody += run.Count;
			}
			CHECK(nextBody == island.FirstBody + island.BodyCount);
			// Canonical: islands come by their lowest body.
			CHECK((&island == &blocks.Islands.front() || least > lowest));
			lowest = least;
			nextWave += island.WaveCount;
			nextContact += island.ContactCount;
			nextJoint += island.JointCount;
		}
		CHECK(nextBody == order.MovableSlots);
		CHECK(nextContact == contacts.size());
		CHECK(nextJoint == joints.size());

		const auto checkEdges = [&](const std::vector<BlockEdge> &edges,
									const std::vector<uint32_t> &sorted) {
			CHECK(std::set<uint32_t>(sorted.begin(), sorted.end()).size() == edges.size());
			for (const BlockEdge &edge : edges) {
				if (movable[edge.A] == 0 || movable[edge.B] == 0) continue;
				CHECK(order.Island[edge.A] == order.Island[edge.B]);
				CHECK(wave[order.Slot[edge.A]] != wave[order.Slot[edge.B]]);
			}
		};
		checkEdges(contacts, order.Contacts);
		checkEdges(joints, order.Joints);
		return blocks.Islands.size();
	}
}

TEST_CASE("islands share only immovable bodies and waves share no constraint", "[physics][solverislands]") {
	// Body 0 is a floor under three pairs, and a joint links two of them.
	const std::vector<uint8_t> movable{0, 1, 1, 1, 1, 1, 1, 1};
	std::vector<BlockEdge> contacts{{0, 1}, {1, 2}, {0, 3}, {3, 4}, {0, 5}, {5, 6}};
	CHECK(CheckOrder(movable, contacts, {}) == 3);
	CHECK(CheckOrder(movable, contacts, {{2, 5}}) == 2);
	// A joint to an immovable body links nothing.
	CHECK(CheckOrder(movable, contacts, {{0, 2}, {0, 5}}) == 3);
	// A body nothing touches is in no island.
	CHECK(CheckOrder(movable, {}, {{6, 7}}) == 1);
	CHECK(CheckOrder(movable, {}, {}) == 0);

	// One body touching more others than there are shared colours, all of which
	// touch each other.
	std::vector<uint8_t> clique(80, 1);
	std::vector<BlockEdge> all;
	for (uint32_t a = 0; a < clique.size(); a++)
		for (uint32_t b = a + 1; b < clique.size(); b++)
			all.push_back({a, b});
	CHECK(CheckOrder(clique, all, {}) == 1);
}

TEST_CASE("the solve counts its islands and gives its memory back", "[physics][solverislands][memory]") {
	std::unique_ptr<Store> store = Columns(48, 6);
	StepOnce(*store);
	const PhysicsWorld &world = *store->Resource<PhysicsWorld>();
	CHECK(world.Counters().Islands == 48);
	CHECK(world.Counters().LargestIslandBodies == 6);
	CHECK(world.Counters().Waves == 2);
	CHECK(world.Counters().ContactRows == 48 * 6 * 4);
	const auto warmed = world.MemoryStats();

	std::vector<Entity> boxes;
	store->Each<const scene::Motion>([&](Entity entity, const scene::Motion &) { boxes.push_back(entity); });
	for (const Entity box : boxes)
		store->Destroy(box);
	StepOnce(*store);
	CHECK(world.Counters().Islands == 0);
	CHECK(world.Counters().ContactRows == 0);
	CHECK(world.MemoryStats().Solver.LiveBytes < warmed.Solver.LiveBytes);
}

TEST_CASE("the solve gives the same answer for any worker count", "[physics][solverislands]") {
	// A sheet is one island solved by waves across workers, and columns are many
	// islands solved as whole tasks. Both must match a solve with no pool.
	const auto run = [](bool sheet, unsigned workers, bool pooled) {
		if (pooled) parallel::Jobs::Start(workers);
		std::unique_ptr<Store> store = sheet ? Sheet(32) : Columns(64, 6);
		std::vector<float> state;
		for (int tick = 0; tick < 4; tick++)
			StepOnce(*store);
		if (sheet)
			REQUIRE(store->Resource<PhysicsWorld>()->Manifolds().size() >= physics::SOLVER_WIDE_ISLAND);
		for (const physics::SolverBody &body : store->Resource<PhysicsWorld>()->Bodies()) {
			for (const Vector3 &value :
				 {body.LinearVelocity, body.AngularVelocity, body.CorrectionLinear, body.CorrectionAngular}) {
				state.push_back(value.X);
				state.push_back(value.Y);
				state.push_back(value.Z);
			}
		}
		if (pooled) parallel::Jobs::Stop();
		return state;
	};
	for (const bool sheet : {true, false}) {
		const std::vector<float> alone = run(sheet, 0, false);
		REQUIRE(alone.size() > 1000);
		CHECK(run(sheet, 2, true) == alone);
		CHECK(run(sheet, 0, true) == alone);
	}
}

TEST_CASE("the impulse cache is sorted whatever order islands solve in", "[physics][solverislands]") {
	std::unique_ptr<Store> store = Columns(64, 6);
	StepOnce(*store);
	StepOnce(*store);
	const auto impulses = store->Resource<PhysicsWorld>()->Impulses();
	REQUIRE(impulses.size() == 64 * 6 * 4);
	CHECK(std::is_sorted(impulses.begin(), impulses.end()));
	CHECK(std::all_of(impulses.begin(), impulses.end(), [](const physics::ContactImpulse &impulse) {
		return impulse.Normal >= 0.0f;
	}));
}
