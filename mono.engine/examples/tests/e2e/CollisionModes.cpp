// The collision modes ranges: the same fast, thin shots at the same thin pane
// under each `CollisionDetection`, set from Luau and run under the real physics
// step.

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

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

TEST_SUITE_ID("engine.examples.e2e.collisionmodes")
TEST_TIER("e2e")
TEST_DEPENDS("engine.physics.continuous-segments")

using Catch::Approx;
using engine::ecs::Entity;
using engine::ecs::Store;

namespace {
	struct RangeAssets {
		std::filesystem::path Previous = engine::core::Paths::Assets();

		RangeAssets() {
			engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");
		}

		~RangeAssets() {
			engine::core::Paths::SetAssetsOverride(Previous);
		}
	};

	struct Ranges {
		Store World{"collision.modes"};
		engine::ecs::Scheduler Systems;
		std::shared_ptr<engine::script::Runtime> Runtime;

		Ranges() {
			std::string error;
			const bool loaded = engine::examples::LoadScene(
				World, Systems, engine::examples::ExamplePath("CollisionModes.luau"), error, &Runtime
			);
			INFO(error);
			REQUIRE(loaded);
			REQUIRE(Runtime != nullptr);
			engine::physics::PreparePhysicsWorld(World);
			engine::physics::RegisterPhysicsSystems(Systems);
			engine::scene::PrepareGravity(World);
			engine::scene::RegisterGravitySystem(Systems);
		}

		Entity In(std::string_view range, std::string_view name) {
			const Entity folder = World.FindFirstChild(engine::scene::WorkspaceOf(World), range);
			const Entity found = World.FindFirstChild(folder, name);
			INFO(range << "." << name);
			REQUIRE(World.Alive(found));
			return found;
		}

		int64_t Count(std::string_view range, std::string_view name) {
			return World.Get<engine::scene::IntValue>(In(range, name))->Value;
		}

		bool Rallying(std::string_view range) {
			return World.Get<engine::scene::BoolValue>(In(range, "Rallying"))->Value;
		}
	};
}

TEST_CASE("only the discrete range lets its shots through", "[examples][scene][physics][ccd]") {
	const RangeAssets assets;
	Ranges ranges;
	for (int tick = 0; tick < 8 * 60; ++tick) {
		ranges.Systems.Tick(ranges.World, 1.0f / 60.0f);
		ranges.World.FlushSignals();
		INFO("tick " << tick << ": " << ranges.Runtime->LastError());
		REQUIRE(ranges.Runtime->LastError().empty());
	}
	for (const std::string_view range : {"Discrete", "Swept", "Continuous"}) {
		INFO(range);
		const bool holds = range != "Discrete";
		CHECK(ranges.Count(range, holds ? "Held" : "Through") >= 7);
		CHECK(ranges.Count(range, holds ? "Through" : "Held") == 0);
		CHECK(ranges.Rallying(range) == holds);
	}

	// A lossless rally keeps its speed, and only the continuous range solves
	// impacts inside a step: the ball's two a step and one for every shot.
	const auto *rally = ranges.World.Get<engine::scene::Motion>(ranges.In("Continuous", "Rally"));
	REQUIRE(rally != nullptr);
	CHECK(rally->Linear.Magnitude() == Approx(240.0f).epsilon(0.01));
	const auto *physics = ranges.World.Resource<engine::physics::PhysicsWorld>();
	REQUIRE(physics != nullptr);
	CHECK(physics->ImpactSegments() > 8 * 60);
	CHECK(physics->ImpactFallbacks() == 0);
}
