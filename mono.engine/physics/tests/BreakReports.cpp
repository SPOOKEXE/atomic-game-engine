#include <engine/core/Name.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/physics/BodyMotion.hpp>
#include <engine/physics/BreakReport.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/BreakGroup.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <vector>

TEST_SUITE_ID("engine.physics.breakreports")
TEST_DEPENDS("engine.physics.contactreports")
TEST_DEPENDS("engine.scene.breakgroup")

using namespace engine;
using Catch::Approx;
using core::CFrame;
using core::Name;
using core::Vector3;
using ecs::Entity;
using physics::BreakReport;
using physics::BreakReportKind;

namespace {
	constexpr float TICK = 1.0f / 60.0f;

	struct World {
		ecs::Store Store{"physics.breakreports"};
		ecs::Scheduler Scheduler;
		Entity Workspace;
		Entity Group;
		Entity Floor;

		World() {
			scene::RegisterSceneComponents();
			scene::RegisterSceneClasses();
			physics::PreparePhysicsWorld(Store, 4.0f);
			physics::RegisterPhysicsSystems(Scheduler);
			scene::InstallServices(Store);
			scene::PrepareGravity(Store);
			scene::RegisterGravitySystem(Scheduler);
			Workspace = scene::WorkspaceOf(Store);
			Floor = Box({0, -0.5f, 0}, {40, 1, 40}, 1.0f, true);
			Group = Store.CreateInstance(ecs::Classes::Find(Name("BreakGroup")), "Wall");
			REQUIRE(Store.SetParent(Group, Workspace));
		}

		Entity Box(const Vector3 &position, const Vector3 &size, float mass, bool anchored) {
			scene::PartDesc description;
			description.Frame = CFrame{position};
			description.Size = size;
			description.Simulated = !anchored;
			const Entity part = scene::MakePart(Store, description);
			Store.GetMutable<scene::RigidBody>(part)->Mass = mass;
			REQUIRE(Store.SetParent(part, Workspace));
			return part;
		}

		// A wall six wide and four high, each piece half a kilogram to break off.
		void Wall(const scene::BreakLimits &limits) {
			const Entity whole = Box({0, 2, 0}, {6, 4, 0.5f}, 48.0f, true);
			Store.Set(whole, limits);
			REQUIRE(scene::BakePieces(Store, Group, whole, {6, 4, 1}, Floor) == 24);
		}

		std::vector<BreakReport> Tick() {
			Scheduler.Tick(Store, TICK);
			const auto reports = physics::BreakReports(Store);
			return {reports.begin(), reports.end()};
		}

		size_t Fallen() {
			return Store.CountMatching<const scene::FallenPiece>();
		}
	};
}

TEST_CASE("a ball breaks the piece it hits and goes on through the hole", "[physics][breakreports]") {
	World world;
	world.Wall({20.0f, 0.0f, 0.0f});
	const Entity ball = world.Box({0.5f, 1.75f, 3.0f}, {0.6f, 0.6f, 0.6f}, 10.0f, false);
	REQUIRE(physics::SetLinearVelocity(world.Store, ball, {0, 0, -12}));

	std::vector<BreakReport> first;
	for (int tick = 0; tick < 30 && first.empty(); tick++)
		first = world.Tick();
	REQUIRE(first.size() == 1);
	const BreakReport &report = first[0];
	CHECK(report.Kind == BreakReportKind::Impact);
	CHECK(report.Other == ball);
	CHECK(scene::BreakGroupOf(world.Store, report.Part) == world.Group);
	CHECK(report.Normal.Z == Approx(-1.0f));
	CHECK(report.Point.Z == Approx(0.25f).margin(0.2f));
	CHECK(report.Impulse >= 20.0f);
	CHECK(report.Speed == Approx(12.0f).epsilon(0.05f));
	// Ten kilograms against something that does not move.
	CHECK(report.Energy == Approx(0.5f * 10.0f * report.Speed * report.Speed).epsilon(0.01f));
	// The piece is let go the same tick, with the push and no faster than the ball was.
	CHECK(world.Fallen() == 1);
	REQUIRE(world.Store.Has<scene::Simulated>(report.Part));
	const float left = physics::LinearVelocity(world.Store, report.Part).Z;
	CHECK(left < -5.0f);
	CHECK(left >= -report.Speed - 0.01f);
	// One report for the blow, and the wall around the hole still stands.
	for (int tick = 0; tick < 120; tick++)
		(void)world.Tick();
	CHECK(world.Store.Get<scene::Transform>(report.Part)->Frame.Position.Z < -1.0f);
	CHECK(world.Fallen() < 6);
	CHECK(physics::DroppedBreakReports(world.Store) == 0);
}

TEST_CASE("a load has to last before it breaks a piece, asleep or not", "[physics][breakreports]") {
	World world;
	const Entity shelf = world.Box({0, 3, 0}, {3, 0.5f, 3}, 1.0f, true);
	world.Store.Set(shelf, scene::BreakLimits{0.0f, 300.0f, 2.0f});
	REQUIRE(world.Store.SetParent(shelf, world.Group));
	// Four hundred newtons of crate, which is asleep long before two seconds.
	const Entity crate = world.Box({0, 3.76f, 0}, {1, 1, 1}, 40.0f, false);

	std::vector<BreakReport> told;
	int ticks = 0;
	bool slept = false;
	for (; ticks < 240 && told.empty(); ticks++) {
		told = world.Tick();
		slept = slept || physics::Sleeping(world.Store, crate);
	}
	REQUIRE(told.size() == 1);
	CHECK(slept);
	CHECK(told[0].Kind == BreakReportKind::Stress);
	CHECK(told[0].Part == shelf);
	CHECK(told[0].Force == Approx(40.0f * 9.81f).epsilon(0.1f));
	CHECK(told[0].Seconds == Approx(2.0f).margin(TICK));
	CHECK(ticks >= 119);
	CHECK(ticks < 150);
	// The shelf is gone from under it, and the crate notices.
	for (int tick = 0; tick < 120; tick++)
		(void)world.Tick();
	CHECK(world.Store.Get<scene::Transform>(crate)->Frame.Position.Y < 2.0f);

	// A group that is not automatic hears and does nothing.
	World quiet;
	scene::BreakGroup policy;
	policy.Automatic = false;
	quiet.Store.Set(quiet.Group, policy);
	quiet.Wall({20.0f, 0.0f, 0.0f});
	const Entity ball = quiet.Box({0.5f, 1.5f, 3.0f}, {0.6f, 0.6f, 0.6f}, 10.0f, false);
	REQUIRE(physics::SetLinearVelocity(quiet.Store, ball, {0, 0, -12}));
	size_t heard = 0;
	for (int tick = 0; tick < 60; tick++)
		heard += quiet.Tick().size();
	CHECK(heard >= 1);
	CHECK(quiet.Fallen() == 0);
}

TEST_CASE(
	"a collapse is the same for any worker count and stays inside its limits", "[physics][breakreports]"
) {
	struct Outcome {
		std::vector<uint64_t> Reports;
		std::vector<Vector3> Places;
		bool operator==(const Outcome &) const = default;
	};
	const auto run = [](uint32_t workers) {
		parallel::Jobs::Start(workers);
		Outcome outcome;
		{
			World world;
			world.Store.SetResource(scene::DestructionLimits{.PiecesPerTick = 4, .FallenPieces = 12});
			scene::BreakGroup policy;
			policy.DebrisLifetime = 1.0f;
			world.Store.Set(world.Group, policy);
			world.Wall({8.0f, 0.0f, 0.0f});
			for (int at = 0; at < 6; at++) {
				const float x = static_cast<float>(at) - 2.5f;
				const Entity ball = world.Box({x, 0.5f, 3.0f}, {0.6f, 0.6f, 0.6f}, 20.0f, false);
				REQUIRE(physics::SetLinearVelocity(world.Store, ball, {0, 0, -15}));
			}
			for (int tick = 0; tick < 240; tick++) {
				for (const BreakReport &report : world.Tick()) {
					outcome.Reports.push_back(report.Part.Id);
					outcome.Reports.push_back(report.Tick);
				}
				CHECK(world.Fallen() <= 12);
			}
			const auto &state = *world.Store.Resource<scene::DestructionState>();
			CHECK(state.Released + state.Removed == 24);
			CHECK(state.Removed > 0);
			CHECK(world.Fallen() == 0);
			world.Store.Each<const scene::Transform, const scene::Simulated>(
				[&](Entity, const scene::Transform &placed, const scene::Simulated &) {
					outcome.Places.push_back(placed.Frame.Position);
				}
			);
		}
		parallel::Jobs::Stop();
		return outcome;
	};
	const Outcome one = run(1);
	CHECK_FALSE(one.Reports.empty());
	CHECK(one == run(4));
}
