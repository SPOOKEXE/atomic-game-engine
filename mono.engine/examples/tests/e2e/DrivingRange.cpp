// The driving range: a car a script drives and a car a player sits in, and
// people who fall limp where a car reaches them and stand up again, all from
// Luau under the real physics and character steps.

#include <engine/core/Paths.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/physics/Characters.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Intent.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/vehicles/Seats.hpp>
#include <engine/scene/vehicles/Vehicles.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

TEST_SUITE_ID("engine.examples.e2e.drivingrange")
TEST_TIER("e2e")
TEST_DEPENDS("engine.physics.vehicles")
TEST_DEPENDS("engine.physics.held-characters")
TEST_DEPENDS("engine.physics.ragdolls")

using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::Store;

namespace {
	struct DrivingAssets {
		std::filesystem::path Previous = engine::core::Paths::Assets();

		DrivingAssets() {
			engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");
		}

		~DrivingAssets() {
			engine::core::Paths::SetAssetsOverride(Previous);
		}
	};

	struct Range {
		Store World{"driving.range"};
		engine::ecs::Scheduler Systems;
		std::shared_ptr<engine::script::Runtime> Runtime;

		Range() {
			std::string error;
			const bool loaded = engine::examples::LoadScene(
				World, Systems, engine::examples::ExamplePath("DrivingRange.luau"), error, &Runtime
			);
			INFO(error);
			REQUIRE(loaded);
			REQUIRE(Runtime != nullptr);
			engine::physics::PreparePhysicsWorld(World);
			engine::physics::RegisterPhysicsSystems(Systems);
			engine::physics::RegisterCharacterSystems(Systems);
			engine::scene::PrepareGravity(World);
			engine::scene::RegisterGravitySystem(Systems);
		}

		void Tick() {
			Systems.Tick(World, 1.0f / 60.0f);
			World.FlushSignals();
			INFO(Runtime->LastError());
			REQUIRE(Runtime->LastError().empty());
		}

		Entity Find(std::string_view model, std::string_view part) {
			const Entity folder = World.FindFirstChild(engine::scene::WorkspaceOf(World), model);
			const Entity found = World.FindFirstChild(folder, part);
			INFO(model << "." << part);
			REQUIRE(World.Alive(found));
			return found;
		}

		int64_t Count(std::string_view name) {
			const Entity value = World.FindFirstChild(engine::scene::WorkspaceOf(World), name);
			REQUIRE(World.Alive(value));
			return World.Get<engine::scene::IntValue>(value)->Value;
		}

		Vector3 At(Entity part) {
			return World.Get<engine::scene::Transform>(part)->Frame.Position;
		}
	};
}

TEST_CASE(
	"the red car keeps to its circle and people get up behind it", "[examples][scene][physics][vehicles]"
) {
	const DrivingAssets assets;
	Range range;
	const Entity red = range.Find("RedCar", "Chassis");
	const Vector3 middle{0, 0, -30};
	float nearest = 1e9f, farthest = 0.0f, travelled = 0.0f;
	Vector3 before = range.At(red);
	for (int tick = 0; tick < 24 * 60; ++tick) {
		range.Tick();
		const Vector3 now = range.At(red);
		const float radius = std::hypot(now.X - middle.X, now.Z - middle.Z);
		nearest = std::min(nearest, radius);
		farthest = std::max(farthest, radius);
		travelled += (now - before).Magnitude();
		before = now;
	}
	INFO("radius " << nearest << " to " << farthest << ", travelled " << travelled);
	INFO("fallen " << range.Count("Fallen") << ", risen " << range.Count("Risen"));
	CHECK(nearest > 12.0f);
	CHECK(farthest < 24.0f);
	CHECK(travelled > 100.0f);
	CHECK(range.Count("Fallen") >= 3);
	CHECK(range.Count("Risen") >= 2);
}

TEST_CASE("a player walks up to the blue car, drives it and gets out", "[examples][scene][physics][seats]") {
	const DrivingAssets assets;
	Range range;
	namespace scene = engine::scene;
	const Entity blue = range.Find("BlueCar", "Chassis");
	const Entity seat = range.World.FindFirstChild(blue, "Seat");
	REQUIRE(range.World.Alive(seat));
	const Entity ada = scene::AddPlayer(range.World, "Ada");
	range.Tick();
	const Entity model = scene::LoadCharacter(range.World, ada, engine::core::CFrame(Vector3{-14, 1, 14}));
	REQUIRE(range.World.Alive(model));
	const Entity humanoid = range.World.Get<scene::Character>(model)->Humanoid;
	const uint32_t lease = scene::PlayerDriverOf(range.World, humanoid, ada);
	const auto walk = [&](const Vector3 &move, bool jump, int ticks) {
		for (int tick = 0; tick < ticks; ++tick) {
			(void)scene::WriteIntent(range.World, humanoid, lease, move, jump, {});
			range.Tick();
		}
	};

	int walked = 0;
	while (scene::SeatOf(range.World, humanoid) != seat && walked++ < 300)
		walk({1, 0, 0}, false, 1);
	INFO("walked " << walked);
	REQUIRE(scene::SeatOf(range.World, humanoid) == seat);

	const Vector3 start = range.At(blue);
	walk({0, 0, -1}, false, 120);
	INFO("moved " << (range.At(blue) - start).Magnitude());
	CHECK(range.At(blue).Z < start.Z - 4.0f);

	walk({}, true, 2);
	CHECK(scene::SeatOf(range.World, humanoid) == engine::ecs::NULL_ENTITY);
	walk({}, false, 60);
	CHECK(scene::SeatOf(range.World, humanoid) == engine::ecs::NULL_ENTITY);
}
