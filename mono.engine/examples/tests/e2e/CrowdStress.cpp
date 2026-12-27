// The crowd stress scene: a smaller crowd loads headless, walks under bot
// leases, wears the skinned body on every second character, and fills every
// simulation tier around the camera.

#include <engine/core/Paths.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/physics/Characters.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Fidelity.hpp>
#include <engine/scene/characters/Intent.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/meshes/Skinning.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.examples.e2e.crowd-stress")
TEST_TIER("e2e")
TEST_DEPENDS("engine.scripthost.scripting")
TEST_DEPENDS("engine.game.charactercontroller")
TEST_DEPENDS("engine.scene.fidelity")

using engine::core::Name;
using engine::ecs::Entity;
using engine::ecs::Store;

namespace {
	struct StagedAssets {
		std::filesystem::path Previous = engine::core::Paths::Assets();

		StagedAssets() {
			engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");
		}

		~StagedAssets() {
			engine::core::Paths::SetAssetsOverride(Previous);
		}
	};
}

TEST_CASE("the crowd walks in skinned bodies and fills every tier", "[examples][scene][characters]") {
	const StagedAssets assets;
	Store world("crowd-stress");
	engine::ecs::Scheduler systems;
	// A local player makes the camera the viewer, as a client's is.
	engine::scene::InstallServices(world);
	REQUIRE(engine::scene::AddPlayer(world, "Viewer", true) != engine::ecs::NULL_ENTITY);
	engine::ecs::AttributeValue count;
	count.Type = engine::ecs::PropertyType::Double;
	count.Double = 64;
	REQUIRE(engine::ecs::SetAttribute(world, engine::scene::WorkspaceOf(world), Name("CrowdCount"), count));

	std::shared_ptr<engine::script::Runtime> runtime;
	std::string error;
	engine::physics::PreparePhysicsWorld(world);
	// Both roles in one world, so that the companion makes the player's camera.
	engine::script::RuntimeLimits limits;
	limits.Role = engine::script::HostRole::OfBoth();
	const bool loaded = engine::examples::LoadScene(
		world, systems, engine::examples::ExamplePath("CrowdStress.luau"), error, &runtime, &limits
	);
	INFO(error);
	REQUIRE(loaded);
	engine::physics::RegisterPhysicsSystems(systems);
	engine::physics::RegisterCharacterSystems(systems);
	engine::scene::PrepareGravity(world);
	engine::scene::RegisterGravitySystem(systems);

	std::vector<Entity> humanoids;
	std::vector<engine::core::Vector3> before;
	size_t skinned = 0;
	world.Each<const engine::scene::Character>([&](Entity model, const engine::scene::Character &rig) {
		humanoids.push_back(rig.Humanoid);
		before.push_back(world.Get<engine::scene::Transform>(rig.Root)->Frame.Position);
		CHECK(engine::scene::DriverOf(world, rig.Humanoid) == engine::scene::DriverKind::Bot);
		const Entity worn = world.FindFirstChild(model, "Skinned Body");
		if (worn == engine::ecs::NULL_ENTITY) return;
		// The body carries the R6 skeleton the animator poses.
		const Entity body = world.FindFirstChild(worn, "Handle");
		const auto *skeleton = world.Get<engine::scene::Skeleton>(body);
		REQUIRE(skeleton != nullptr);
		CHECK(skeleton->JointCount == 7);
		const Entity animator =
			world.FindFirstChildWhichIsA(rig.Humanoid, engine::scene::AnimatorClass(), false);
		CHECK(engine::scene::RigFor(world, animator) == body);
		skinned++;
	});
	REQUIRE(humanoids.size() == 64);
	CHECK(skinned == 32);

	for (int tick = 0; tick < 120; ++tick) {
		REQUIRE_NOTHROW(systems.Tick(world, 1.0f / 60.0f));
		world.FlushSignals();
	}
	INFO(runtime->LastError());
	CHECK(runtime->LastError().empty());

	const auto *view = world.Resource<engine::scene::ActiveCamera>();
	REQUIRE(view != nullptr);
	const auto *eye = world.Get<engine::scene::Transform>(view->Entity);
	REQUIRE(eye != nullptr);
	CHECK(eye->Frame.Position.Z == Catch::Approx(-70.0f));

	size_t moved = 0;
	std::array<size_t, 4> tiers{};
	for (size_t index = 0; index < humanoids.size(); ++index) {
		const Entity root = world.Get<engine::scene::Humanoid>(humanoids[index])->RootPart;
		const auto now = world.Get<engine::scene::Transform>(root)->Frame.Position;
		const float level =
			engine::core::Vector3{now.X - before[index].X, 0.0f, now.Z - before[index].Z}.Magnitude();
		if (level > 1.0f) moved++;
		const auto *fidelity = engine::scene::FidelityOf(world, humanoids[index]);
		REQUIRE(fidelity != nullptr);
		tiers[static_cast<size_t>(fidelity->Tier)]++;
	}
	// Everything but the dormant edge of the plaza walks.
	CHECK(moved >= humanoids.size() - tiers[3]);
	CHECK(moved > humanoids.size() / 2);
	for (size_t tier = 0; tier < tiers.size(); ++tier) {
		INFO(tier);
		CHECK(tiers[tier] > 0);
	}
	engine::ecs::AttributeValue shown;
	REQUIRE(
		engine::ecs::GetAttribute(world, engine::scene::WorkspaceOf(world), Name("CrowdCharacters"), shown)
	);
	CHECK(shown.Double == 64.0);
}
