// The midair demo: pairs of fast bodies that should meet at a known point and
// moment, flown from Luau under the real physics step, and the errors the demo
// itself measures.

#include <engine/core/Paths.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

TEST_SUITE_ID("engine.examples.e2e.midaircollision")
TEST_TIER("e2e")
TEST_DEPENDS("engine.physics.continuous-segments")

using engine::ecs::Entity;
using engine::ecs::Store;

namespace {
	struct MidairAssets {
		std::filesystem::path Previous = engine::core::Paths::Assets();

		MidairAssets() {
			engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");
		}

		~MidairAssets() {
			engine::core::Paths::SetAssetsOverride(Previous);
		}
	};

	// One measured value of a mode and case, the worst over the speeds.
	double Measured(Store &world, std::string_view mode, std::string_view lane, std::string_view name) {
		const Entity folder = world.FindFirstChild(engine::scene::WorkspaceOf(world), mode);
		const Entity value = world.FindFirstChild(world.FindFirstChild(folder, lane), name);
		INFO(mode << "." << lane << "." << name);
		REQUIRE(world.Alive(value));
		return world.Get<engine::scene::NumberValue>(value)->Value;
	}
}

TEST_CASE(
	"bodies that should meet in midair do, where and when they should", "[examples][scene][physics][ccd]"
) {
	const MidairAssets assets;
	Store world{"midair.collision"};
	engine::ecs::Scheduler systems;
	std::shared_ptr<engine::script::Runtime> runtime;
	std::string error;
	const bool loaded = engine::examples::LoadScene(
		world, systems, engine::examples::ExamplePath("MidairCollision.luau"), error, &runtime
	);
	INFO(error);
	REQUIRE(loaded);
	REQUIRE(runtime != nullptr);
	engine::physics::PreparePhysicsWorld(world);
	engine::physics::RegisterPhysicsSystems(systems);
	engine::scene::PrepareGravity(world);
	engine::scene::RegisterGravitySystem(systems);

	// Four cycles of three modes, with gravity and without.
	for (int tick = 0; tick < 13 * 60; ++tick) {
		systems.Tick(world, 1.0f / 60.0f);
		world.FlushSignals();
		INFO("tick " << tick << ": " << runtime->LastError());
		REQUIRE(runtime->LastError().empty());
	}

	for (const std::string_view mode : {"Swept", "Continuous"}) {
		const bool inside = mode == "Continuous";
		for (const std::string_view lane : {"head on", "crossing", "graze", "plate"}) {
			INFO(mode << " " << lane);
			CHECK(Measured(world, mode, lane, "Shots") == 4 * 2 * 4);
			CHECK(Measured(world, mode, lane, "Hits") == Measured(world, mode, lane, "Shots"));
			CHECK(Measured(world, mode, lane, "Point") < (inside ? 0.5 : 1.5));
			CHECK(Measured(world, mode, lane, "Velocity") < (inside ? 0.3 : 1.5));
			CHECK(Measured(world, mode, lane, "Momentum") < (inside ? 0.01 : 1.5));
			// Microseconds: a quarter of a millimetre early, or up to a step late.
			CHECK(Measured(world, mode, lane, "Time") < (inside ? 50.0 : 17000.0));
		}
		INFO(mode << " near miss");
		CHECK(Measured(world, mode, "near miss", "Shots") == 4 * 2 * 4);
		CHECK(Measured(world, mode, "near miss", "Hits") == 0);
		CHECK(Measured(world, mode, "near miss", "Velocity") < 0.001);
	}
	// The control: looking only at where a step ends loses most of them.
	CHECK(Measured(world, "Discrete", "head on", "Hits") < Measured(world, "Discrete", "head on", "Shots"));
}
