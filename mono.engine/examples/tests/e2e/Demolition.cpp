// The demolition yard: a wall that opens where it is hit and stands elsewhere, a
// tower cut down by a script, a shelf that gives way under crates and a rope that
// snaps, run under the real physics step for two rounds.

#include <engine/core/Paths.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/BreakGroup.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

TEST_SUITE_ID("engine.examples.e2e.demolition")
TEST_TIER("e2e")
TEST_DEPENDS("engine.scripthost.physicsqueries")
TEST_DEPENDS("engine.physics.breakreports")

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
		Store World{"demolition"};
		engine::ecs::Scheduler Systems;
		std::shared_ptr<engine::script::Runtime> Runtime;

		Yard() {
			std::string error;
			const bool loaded = engine::examples::LoadScene(
				World, Systems, engine::examples::ExamplePath("Demolition.luau"), error, &Runtime
			);
			INFO(error);
			REQUIRE(loaded);
			REQUIRE(Runtime != nullptr);
			engine::physics::PreparePhysicsWorld(World);
			engine::physics::RegisterPhysicsSystems(Systems);
			engine::scene::PrepareGravity(World);
			engine::scene::RegisterGravitySystem(Systems);
		}

		void Run(float seconds) {
			for (int tick = 0; tick < static_cast<int>(seconds * 60.0f); ++tick) {
				Systems.Tick(World, 1.0f / 60.0f);
				World.FlushSignals();
				INFO("tick " << tick << ": " << Runtime->LastError());
				REQUIRE(Runtime->LastError().empty());
				MostFallen = std::max(MostFallen, World.CountMatching<const engine::scene::FallenPiece>());
			}
		}

		Entity Child(std::string_view parent, std::string_view name) {
			const Entity stage = World.FindFirstChild(engine::scene::WorkspaceOf(World), parent);
			return World.FindFirstChild(stage, name);
		}

		int64_t Count(std::string_view name) {
			INFO(name);
			const auto *value = World.Get<engine::scene::IntValue>(Child("Scoreboard", name));
			REQUIRE(value != nullptr);
			return value->Value;
		}

		// Pieces of a structure still standing, and those lying about.
		size_t Standing(std::string_view group, bool loose = false) {
			size_t count = 0;
			World.EachDescendant(Child("Stage", group), [&](Entity part) {
				if (World.Get<engine::scene::Transform>(part) == nullptr) return;
				count += World.Has<engine::scene::Simulated>(part) == loose ? 1 : 0;
			});
			return count;
		}

		size_t MostFallen = 0;
	};
}

TEST_CASE(
	"the demolition yard comes apart where it should, and is built again", "[examples][scene][physics]"
) {
	const YardAssets assets;
	Yard yard;

	yard.Run(1.4f);
	CHECK(yard.Standing("Wall") == 80);
	CHECK(yard.Standing("Tower") == 32);
	CHECK(yard.Standing("Rack") == 1);
	CHECK(yard.MostFallen == 0);
	CHECK(yard.Count("Snapped") == 0);

	// Three balls later the wall has a hole and is still a wall. The tower lost
	// its foot and nothing of it stands.
	yard.Run(8.6f);
	CHECK(yard.Count("Struck") >= 3);
	CHECK(yard.Standing("Wall") < 78);
	CHECK(yard.Standing("Wall") > 40);
	CHECK(yard.Count("Felled") >= 4);
	CHECK(yard.Standing("Tower") == 0);
	CHECK(yard.Standing("Rack") == 0);
	CHECK(yard.Count("Overloaded") == 1);
	CHECK(yard.Count("Snapped") == 1);

	// The second round starts whole and ends the same way.
	yard.Run(6.0f);
	CHECK(yard.Count("Rounds") == 2);
	CHECK(yard.Standing("Wall") == 80);
	yard.Run(9.0f);
	CHECK(yard.Count("Overloaded") == 2);
	CHECK(yard.Count("Snapped") == 2);
	CHECK(yard.Standing("Wall") < 78);
	CHECK(yard.MostFallen > 32);
	CHECK(yard.MostFallen <= 300);
}
