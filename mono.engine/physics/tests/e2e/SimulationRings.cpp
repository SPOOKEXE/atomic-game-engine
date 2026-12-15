// A pile and a falling crate in a cell that stops and starts again.

#include <engine/core/Name.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/ContactReport.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/scene/streaming/StreamingLeases.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.physics.e2e.simulationrings")
TEST_TIER("e2e")
TEST_DEPENDS("engine.physics.solver")

using namespace engine;
using core::Name;
using core::Vector3;
using ecs::Entity;

namespace {
	constexpr float RING_TICK = 1.0f / 60.0f;

	struct RingWorld {
		ecs::Store Store{"Rings"};
		ecs::Scheduler Systems;
		Entity Service;
		std::vector<Entity> Crates;
		uint32_t Lease = 0;
		size_t Began = 0;
		size_t Ended = 0;

		explicit RingWorld(std::string_view simulation) {
			scene::RegisterSceneComponents();
			scene::RegisterSceneClasses();
			const Entity workspace = scene::InstallServices(Store);
			Service = scene::WorldStreamingServiceOf(Store);
			Set(Service, "CellSize", Vector3{32.0f, 32.0f, 32.0f});
			Set(Service, "GraceSeconds", 0.5f);
			Set(Service, "Simulation", Name(simulation));
			Set(Service, "Enabled", true);
			physics::PreparePhysicsWorld(Store);
			scene::PrepareGravity(Store);
			scene::RegisterGravitySystem(Systems);
			physics::RegisterPhysicsSystems(Systems);
			scene::RegisterCellSimulationSystem(Systems, {});
			(void)Part(workspace, {1008.0f, 0.5f, 16.0f}, {30.0f, 1.0f, 30.0f}, true);
			for (int level = 0; level < 5; level++)
				Crates.push_back(Part(
					workspace, {1006.0f, 2.05f + 2.05f * static_cast<float>(level), 16.0f}, {2, 2, 2}, false
				));
			Crates.push_back(Part(workspace, {1014.0f, 24.0f, 16.0f}, {2, 2, 2}, false));
			(void)scene::DeclareCells(Store);
			Near(true);
		}

		template <class T> void Set(Entity instance, std::string_view property, const T &value) {
			REQUIRE(Store.SetProperty(instance, Name(property), &value, sizeof(T)));
		}
		Entity Part(Entity parent, const Vector3 &at, const Vector3 &size, bool anchored) {
			const Entity part = Store.CreateInstance(ecs::Classes::Find(Name("Part")), "part");
			REQUIRE(Store.SetParent(part, parent));
			Set(part, "Size", size);
			Set(part, "Position", at);
			Set(part, "Anchored", anchored);
			return part;
		}
		// Somebody stands by the pile, or leaves it.
		void Near(bool near) {
			scene::StreamingLease lease;
			lease.Centre = {1008.0f, 16.0f, 16.0f};
			lease.HalfExtent = {15.0f, 15.0f, 15.0f};
			if (near)
				Lease = scene::TakeStreamingLease(Store, lease, 600.0f);
			else
				REQUIRE(scene::ReleaseStreamingLease(Store, Lease, ecs::NULL_ENTITY));
		}
		void Run(int ticks) {
			for (int tick = 0; tick < ticks; tick++) {
				Systems.Tick(Store, RING_TICK);
				for (const physics::ContactReport &report :
					 Store.Resource<physics::PhysicsWorld>()->Reports()) {
					Began += report.Kind == physics::ContactReportKind::Began;
					Ended += report.Kind == physics::ContactReportKind::Ended;
				}
			}
		}
		std::vector<Vector3> Places() const {
			std::vector<Vector3> places;
			for (const Entity crate : Crates)
				if (const auto *placed = Store.Get<scene::Transform>(crate))
					places.push_back(placed->Frame.Position);
			return places;
		}
	};

	float Furthest(const std::vector<Vector3> &left, const std::vector<Vector3> &right) {
		REQUIRE(left.size() == right.size());
		float most = 0.0f;
		for (size_t index = 0; index < left.size(); index++)
			most = std::max(most, (left[index] - right[index]).Magnitude());
		return most;
	}
}

TEST_CASE("a pile goes on from where its cell stopped", "[physics][streaming][simulation]") {
	for (const std::string_view simulation : {"SuspendWhenEmpty", "PersistAndUnload"}) {
		INFO(simulation);
		RingWorld always(simulation);
		RingWorld world(simulation);
		const bool stores = simulation == "PersistAndUnload";
		// Stopped with the crate in the air, with the pile settling, and once
		// everything is asleep.
		for (const int ran : {40, 24, 400}) {
			always.Run(ran);
			world.Run(ran);
			CHECK(Furthest(always.Places(), world.Places()) == 0.0f);
			world.Near(false);
			// Cells are looked at every few ticks, here and when somebody returns.
			world.Run(static_cast<int>(scene::CELL_SIMULATION_INTERVAL));
			const size_t began = world.Began;
			const size_t ended = world.Ended;
			const std::vector<Vector3> stopped = world.Places();
			world.Run(16);
			CHECK(Furthest(world.Places(), stopped) == 0.0f);
			world.Run(60);
			const auto *activity = world.Store.Resource<scene::CellActivities>()->Find({31, 0, 0});
			REQUIRE(activity != nullptr);
			CHECK(activity->Ring == (stores ? scene::CellRing::Stored : scene::CellRing::Resting));
			if (!stores) {
				CHECK(Furthest(world.Places(), stopped) == 0.0f);
				CHECK(world.Began == began);
				CHECK(world.Ended == ended);
			}
			world.Near(true);
		}
		always.Run(120);
		world.Run(120);
		// Nothing popped or sank, and the pile stands.
		CHECK(Furthest(always.Places(), world.Places()) < 0.01f);
		if (!stores) {
			CHECK(world.Began == always.Began);
			CHECK(world.Ended == always.Ended);
		}
		CHECK(always.Began > 4);
		CHECK(world.Places()[4].Y > 9.0f);
		if (!stores) continue;

		// Stored, the world's origin moves a step, and the pile comes back
		// where it was in the world, in the same cell.
		world.Run(400);
		const std::vector<Vector3> placed = world.Places();
		world.Near(false);
		world.Run(static_cast<int>(scene::CELL_SIMULATION_INTERVAL) + 60);
		REQUIRE(
			world.Store.Resource<scene::CellActivities>()->Find({31, 0, 0})->Ring == scene::CellRing::Stored
		);
		world::WorldOrigin origin;
		origin.Step = 1'024.0f;
		world.Store.SetResource(origin);
		REQUIRE(world::ShiftWorldOrigin(world.Store, {1, 0, 0}));
		scene::StreamingLease lease;
		lease.Centre = {1008.0f - 1'024.0f, 16.0f, 16.0f};
		lease.HalfExtent = {15.0f, 15.0f, 15.0f};
		world.Lease = scene::TakeStreamingLease(world.Store, lease, 600.0f);
		world.Run(static_cast<int>(scene::CELL_SIMULATION_INTERVAL) * 2);
		CHECK(
			world.Store.Resource<scene::CellActivities>()->Find({31, 0, 0})->Ring != scene::CellRing::Stored
		);
		const std::vector<Vector3> back = world.Places();
		REQUIRE(back.size() == placed.size());
		for (size_t index = 0; index < back.size(); index++) {
			const Vector3 off = back[index] - (placed[index] - Vector3{1'024.0f, 0.0f, 0.0f});
			INFO(index << ": " << off.X << ", " << off.Y << ", " << off.Z);
			CHECK(off.Magnitude() < 0.01f);
		}
	}
}

TEST_CASE(
	"a crate thrown out of the running ring waits at its edge and lands later",
	"[physics][streaming][simulation]"
) {
	RingWorld world("SuspendWhenEmpty");
	world.Near(false);
	world.Set(world.Service, "SimulationRange", 8.0f);
	scene::StreamingLease lease;
	lease.Centre = {1000.0f, 8.0f, 16.0f};
	lease.HalfExtent = {4.0f, 4.0f, 4.0f};
	world.Lease = scene::TakeStreamingLease(world.Store, lease, 600.0f);
	const Entity workspace = world.Store.ParentOf(world.Crates.front());
	(void)world.Part(workspace, {1056.0f, 0.5f, 16.0f}, {64.0f, 1.0f, 30.0f}, true);
	(void)scene::DeclareCells(world.Store);
	// The pile is asleep first, so every contact after this is the crate's.
	world.Run(400);
	const Entity thrown = world.Part(workspace, {1018.0f, 8.0f, 16.0f}, {2, 2, 2}, false);
	scene::Motion flying;
	flying.Linear = {12.0f, 0.0f, 0.0f};
	world.Store.Set(thrown, flying);

	// It flies, crosses into the resting cell and stops there, with no jump.
	const auto at = [&] { return world.Store.Get<scene::Transform>(thrown)->Frame.Position; };
	Vector3 last = at();
	float step = 0.0f;
	for (int tick = 0; tick < 60; tick++) {
		world.Run(1);
		step = std::max(step, (at() - last).Magnitude());
		last = at();
	}
	CHECK(world.Store.Has<scene::Suspended>(thrown));
	CHECK(at().X >= 1024.0f);
	CHECK(at().X < 1024.0f + 12.0f * RING_TICK * static_cast<float>(scene::CELL_SIMULATION_INTERVAL + 1));
	CHECK(at().Y > 2.5f);
	CHECK(step < 12.0f * RING_TICK * 2.0f);
	const Vector3 waiting = at();
	const size_t began = world.Began;
	world.Run(120);
	CHECK(at() == waiting);
	CHECK(world.Began == began);
	REQUIRE(world.Store.Has<scene::Motion>(thrown));
	CHECK(world.Store.Get<scene::Motion>(thrown)->Linear.X > 10.0f);

	// Somebody comes: it goes on as it was going, lands and stays on the floor.
	REQUIRE(scene::ReleaseStreamingLease(world.Store, world.Lease, ecs::NULL_ENTITY));
	lease.Centre = waiting;
	world.Lease = scene::TakeStreamingLease(world.Store, lease, 600.0f);
	world.Run(static_cast<int>(scene::CELL_SIMULATION_INTERVAL));
	CHECK_FALSE(world.Store.Has<scene::Suspended>(thrown));
	last = at();
	world.Run(1);
	CHECK((at() - last).X > 12.0f * RING_TICK * 0.8f);
	world.Run(240);
	CHECK(world.Began > began);
	CHECK(at().Y > 1.9f);
	CHECK(at().Y < 2.5f);
}
