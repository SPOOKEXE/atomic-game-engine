// The valley: a boat rides a lake, crates go down a river and over its fall, and
// a dam holds a pool back until a script pulls it out, under the real server
// steps.

#include <engine/core/Paths.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/environment/WaterBody.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/water/WaterRegion.hpp>
#include <engine/water/WaterStep.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

TEST_SUITE_ID("engine.examples.e2e.water")
TEST_TIER("e2e")
TEST_DEPENDS("engine.water.region")

using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::Store;
namespace scene = engine::scene;
namespace water = engine::water;

namespace {
	struct ValleyAssets {
		std::filesystem::path Previous = engine::core::Paths::Assets();

		ValleyAssets() {
			engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");
		}

		~ValleyAssets() {
			engine::core::Paths::SetAssetsOverride(Previous);
		}
	};

	struct Valley {
		Store World{"valley"};
		engine::ecs::Scheduler Systems;
		std::shared_ptr<engine::script::Runtime> Runtime;

		Valley() {
			water::RegisterWaterTypes();
			std::string error;
			const bool loaded = engine::examples::LoadScene(
				World, Systems, engine::examples::ExamplePath("Water.luau"), error, &Runtime
			);
			INFO(error);
			REQUIRE(loaded);
			REQUIRE(Runtime != nullptr);
			engine::physics::PreparePhysicsWorld(World);
			engine::physics::RegisterPhysicsSystems(Systems);
			scene::PrepareGravity(World);
			scene::RegisterGravitySystem(Systems);
			water::RegisterWaterSystem(Systems);
		}

		void Tick() {
			Systems.Tick(World, 1.0f / 60.0f);
			World.FlushSignals();
			INFO(Runtime->LastError());
			REQUIRE(Runtime->LastError().empty());
		}

		Entity Named(std::string_view name) {
			return World.FindFirstChild(scene::WorkspaceOf(World), name);
		}

		const engine::core::CFrame &FrameOf(Entity part) {
			return World.Get<scene::Transform>(part)->Frame;
		}

		// Asked from a metre up, since a place at the bed is not in the water.
		float DepthAt(Vector3 place) {
			const auto found = water::CurrentWater(World).At(place + Vector3{0.0f, 1.0f, 0.0f});
			return found ? found->Depth : 0.0f;
		}
	};
}

TEST_CASE(
	"a boat rides the lake, a river carries crates over its fall and a dam floods a meadow",
	"[examples][scene][physics][water]"
) {
	const ValleyAssets assets;
	Valley valley;
	// The script builds the ground over a few ticks where the machine is slow.
	for (int tick = 0; tick < 600 && !valley.World.Alive(valley.Named("Dam")); tick++)
		valley.Tick();
	constexpr Vector3 UPPER{56.0f, 1.6f, 14.0f}, LOWER{38.0f, -0.6f, 32.0f};
	float leastUpright = 1.0f, highest = -100.0f, lowest = 100.0f, lowestCrate = 100.0f;
	float upperPeak = 0.0f, upperBefore = 0.0f, lowerBefore = 0.0f, upperAfter = 0.0f, lowerAfter = 0.0f;
	bool damStood = false, damGone = false;
	for (int tick = 0; tick < 60 * 60; tick++) {
		valley.Tick();
		const float seconds = static_cast<float>(tick) / 60.0f;
		const Entity boat = valley.Named("Boat");
		REQUIRE(valley.World.Alive(boat));
		if (seconds > 8.0f) {
			leastUpright = std::min(leastUpright, valley.FrameOf(boat).UpVector().Y);
			highest = std::max(highest, valley.FrameOf(boat).Position.Y);
			lowest = std::min(lowest, valley.FrameOf(boat).Position.Y);
		}
		valley.World.EachChild(scene::WorkspaceOf(valley.World), [&](Entity child) {
			if (valley.World.InstanceNameOf(child) == engine::core::Name("Carried"))
				lowestCrate = std::min(lowestCrate, valley.FrameOf(child).Position.Y);
		});
		if (tick == 38 * 60) {
			damStood = valley.World.Alive(valley.Named("Dam"));
			upperBefore = valley.DepthAt(UPPER);
			lowerBefore = valley.DepthAt(LOWER);
		}
		upperPeak = std::max(upperPeak, valley.DepthAt(UPPER));
		if (tick == 45 * 60) damGone = !valley.World.Alive(valley.Named("Dam"));
	}
	upperAfter = valley.DepthAt(UPPER);
	lowerAfter = valley.DepthAt(LOWER);

	INFO("boat upright " << leastUpright << ", between " << lowest << " and " << highest);
	CHECK(leastUpright > 0.85f);
	CHECK(lowest > -0.7f);
	CHECK(highest < 1.0f);
	const Entity boulder = valley.Named("Boulder");
	REQUIRE(valley.World.Alive(boulder));
	CHECK(valley.FrameOf(boulder).Position.Y < -3.0f);

	// The river starts 8 metres up, and its fall ends one metre over the lake.
	INFO("lowest crate " << lowestCrate);
	CHECK(lowestCrate < 1.5f);

	INFO(
		"upper " << upperBefore << " to " << upperAfter << ", lower " << lowerBefore << " to " << lowerAfter
	);
	CHECK(damStood);
	CHECK(damGone);
	CHECK(upperBefore > 0.5f);
	CHECK(lowerBefore < 0.2f);
	CHECK(upperAfter < upperPeak);
	CHECK(lowerAfter > lowerBefore + 0.1f);

	const Entity lake = valley.Named("Lake");
	CHECK(valley.World.Get<scene::WaterBody>(lake)->Level > 0.0f);
}
