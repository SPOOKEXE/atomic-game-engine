// The joint chain stress scene: chains past the physics joint cap load and
// keep simulating, with the joints past the cap counted through `Active`.

#include <engine/core/Paths.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/physics/WorkBudget.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <memory>
#include <string>

TEST_SUITE_ID("engine.examples.e2e.joint-chain-stress")
TEST_TIER("e2e")
TEST_DEPENDS("engine.scripthost.scripting")
TEST_DEPENDS("engine.physics.welds")

using engine::core::Name;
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

	// A Luau number arrives as a double; an integer type is accepted too.
	int64_t IntAttribute(const Store &store, const char *name) {
		engine::ecs::AttributeValue value;
		INFO(name);
		REQUIRE(engine::ecs::GetAttribute(store, engine::scene::WorkspaceOf(store), Name(name), value));
		switch (value.Type) {
		case engine::ecs::PropertyType::Int32:
			return value.Int32;
		case engine::ecs::PropertyType::Int64:
			return value.Int64;
		default:
			return static_cast<int64_t>(value.Double);
		}
	}
}

TEST_CASE("the joint chains run past the cap with the excess inactive", "[examples][scene][physics]") {
	const StagedAssets assets;
	Store world("joint-chain-stress");
	engine::ecs::Scheduler systems;
	std::shared_ptr<engine::script::Runtime> runtime;
	std::string error;
	const bool loaded = engine::examples::LoadScene(
		world, systems, engine::examples::ExamplePath("JointChainStress.luau"), error, &runtime
	);
	INFO(error);
	REQUIRE(loaded);
	engine::physics::PreparePhysicsWorld(world);
	engine::physics::RegisterPhysicsSystems(systems);
	engine::scene::PrepareGravity(world);
	engine::scene::RegisterGravitySystem(systems);

	// Past one second, so the scene has counted after physics admitted.
	for (int tick = 0; tick < 70; ++tick) {
		REQUIRE_NOTHROW(systems.Tick(world, 1.0f / 60.0f));
		world.FlushSignals();
	}
	INFO(runtime->LastError());
	CHECK(runtime->LastError().empty());

	const uint64_t cap = engine::physics::PhysicsWorkBudgetOf(world)->Limits.Joints;
	CHECK_FALSE(engine::physics::PhysicsWorkBudgetOf(world)->Blocked);
	const auto *admission = world.Resource<engine::scene::JointAdmission>();
	REQUIRE(admission != nullptr);
	CHECK(admission->Joints == 4200);
	CHECK(admission->Inactive == 4200 - cap);
	CHECK(IntAttribute(world, "JointChainActive") == static_cast<int64_t>(cap));
	CHECK(IntAttribute(world, "JointChainInactive") == static_cast<int64_t>(4200 - cap));
}
