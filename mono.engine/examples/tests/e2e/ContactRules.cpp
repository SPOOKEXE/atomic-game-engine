// The contact rules yard: a belt that moves what lies on it, a hazard that
// reports and pushes nothing, balls that leave the launcher they start inside, a
// grate with one way through it and a scanner of batched queries, run under the
// real physics step.

#include <engine/core/Paths.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

TEST_SUITE_ID("engine.examples.e2e.contactrules")
TEST_TIER("e2e")
TEST_DEPENDS("engine.scripthost.physicsqueries")
TEST_DEPENDS("engine.physics.contactresponse")
TEST_DEPENDS("engine.physics.pairfilter")

using Catch::Approx;
using engine::ecs::Entity;
using engine::ecs::Store;

namespace {
	struct YardAssets {
		std::filesystem::path Previous = engine::core::Paths::Assets();

		YardAssets() {
			engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");
		}

		~YardAssets() {
			engine::core::Paths::SetAssetsOverride(Previous);
		}
	};

	struct Yard {
		Store World{"contact.rules"};
		engine::ecs::Scheduler Systems;
		std::shared_ptr<engine::script::Runtime> Runtime;

		Yard() {
			std::string error;
			const bool loaded = engine::examples::LoadScene(
				World, Systems, engine::examples::ExamplePath("ContactRules.luau"), error, &Runtime
			);
			INFO(error);
			REQUIRE(loaded);
			REQUIRE(Runtime != nullptr);
			engine::physics::PreparePhysicsWorld(World);
			engine::physics::RegisterPhysicsSystems(Systems);
			engine::scene::PrepareGravity(World);
			engine::scene::RegisterGravitySystem(Systems);
		}

		void Tick() {
			Systems.Tick(World, 1.0f / 60.0f);
			World.FlushSignals();
		}

		Entity Part(std::string_view name) {
			return World.FindFirstChild(engine::scene::WorkspaceOf(World), name);
		}

		engine::core::Vector3 At(Entity part) {
			const auto *transform = World.Get<engine::scene::Transform>(part);
			REQUIRE(transform != nullptr);
			return transform->Frame.Position;
		}

		int64_t Count(std::string_view name) {
			INFO(name);
			const auto *value =
				World.Get<engine::scene::IntValue>(World.FindFirstChild(Part("Scoreboard"), name));
			REQUIRE(value != nullptr);
			return value->Value;
		}
	};
}

TEST_CASE("the contact rules yard carries, burns, shoots, filters and scans", "[examples][scene][physics]") {
	const YardAssets assets;
	Yard yard;
	Store &world = yard.World;

	const engine::core::Vector3 belt = yard.At(yard.Part("Belt"));
	float climberHighest = 0.0f;
	float blockedHighest = 0.0f;
	float crateFastest = 0.0f;
	float crateHighest = 0.0f;
	int64_t climberResting = 0;
	int64_t mostBurning = 0;
	float shotFurthest = -100.0f;
	for (int tick = 0; tick < 10 * 60; ++tick) {
		yard.Tick();
		INFO("tick " << tick << ": " << yard.Runtime->LastError());
		REQUIRE(yard.Runtime->LastError().empty());
		mostBurning = std::max(mostBurning, yard.Count("Burning"));
		if (const Entity climber = yard.Part("Climber"); world.Alive(climber)) {
			const float height = yard.At(climber).Y;
			climberHighest = std::max(climberHighest, height);
			climberResting += std::abs(height - 5.75f) < 0.02f ? 1 : 0;
		}
		if (const Entity blocked = yard.Part("Blocked"); world.Alive(blocked))
			blockedHighest = std::max(blockedHighest, yard.At(blocked).Y);
		if (const Entity shot = yard.Part("Shot"); world.Alive(shot))
			shotFurthest = std::max(shotFurthest, yard.At(shot).X);
		if (const Entity crate = yard.Part("Crate"); world.Alive(crate) && yard.At(crate).X < 11.0f) {
			crateHighest = std::max(crateHighest, yard.At(crate).Y);
			if (const auto *motion = world.Get<engine::scene::Motion>(crate))
				crateFastest = std::max(crateFastest, motion->Linear.X);
		}
	}

	// The belt stood still and carried its crates at its own speed, through a
	// slab that reported them and pushed none of them.
	CHECK(yard.At(yard.Part("Belt")).X == belt.X);
	CHECK(crateFastest == Approx(4.0f).margin(0.2f));
	CHECK(crateHighest < 3.2f);
	CHECK(yard.Count("Delivered") >= 1);
	CHECK(yard.Count("Burned") >= yard.Count("Delivered"));
	CHECK(mostBurning >= 1);
	CHECK(yard.Count("Burning") <= 1);

	// Every ball left the launcher it started inside, and the target heard each
	// one that reached it.
	CHECK(yard.Count("Shots") == 7);
	CHECK(yard.Count("Hits") >= 5);
	CHECK(shotFurthest > 10.0f);
	const auto *hardest =
		world.Get<engine::scene::NumberValue>(world.FindFirstChild(yard.Part("Scoreboard"), "HardestHit"));
	REQUIRE(hardest != nullptr);
	CHECK(hardest->Value > 10.0);

	// The green ball went up through the grate, came down on it and stayed. The
	// red one never passed its underside.
	CHECK(climberHighest > 6.5f);
	CHECK(climberResting > 30);
	CHECK(blockedHighest < 4.55f);
	CHECK(yard.Count("Climbed") >= 2);
	CHECK(yard.Count("Blocked") >= 2);

	// The scanner found the stations and looked through the glass roof, which
	// covers about 150 of the cells at eleven metres.
	const int64_t raised = yard.Count("RayHits");
	CHECK(raised > 40);
	CHECK(raised < 300);
	CHECK(yard.Count("BallHits") >= raised);
	CHECK(yard.Count("Occupied") > 20);
	float tallest = 0.0f;
	const Entity relief = yard.Part("Relief");
	REQUIRE(world.Alive(relief));
	world.EachChild(relief, [&](Entity tile) {
		const auto *bounds = world.Get<engine::scene::Bounds>(tile);
		REQUIRE(bounds != nullptr);
		tallest = std::max(tallest, bounds->HalfExtent.Y * 2.0f);
	});
	CHECK(tallest == Approx(0.1f + 7.0f * 0.2f).margin(0.05f));
}
