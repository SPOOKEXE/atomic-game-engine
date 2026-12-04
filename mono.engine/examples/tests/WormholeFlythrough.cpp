// The WormholeFlythrough demo, ticked as a client would: its scripted camera
// is carried into the sphere throat, stops near the middle (w = 0) and turns.

#include <engine/core/Paths.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/physics/Wormholes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/portals/WormholeRider.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>

TEST_SUITE_ID("engine.examples.wormholeflythrough")
TEST_DEPENDS("engine.examples.scene")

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

TEST_CASE(
	"the wormhole flythrough camera stops in the throat's middle and looks sideways", "[examples][wormhole]"
) {
	using namespace engine;
	const StagedAssets assets;
	ecs::Store store("wormhole.flythrough");
	ecs::Scheduler systems;
	physics::PreparePhysicsWorld(store);
	physics::RegisterPhysicsSystems(systems);
	physics::RegisterWormholeSystems(systems);
	script::RuntimeLimits limits;
	limits.Role = script::HostRole::OfBoth();
	std::shared_ptr<script::Runtime> runtime;
	std::string error;
	INFO(error);
	REQUIRE(
		examples::LoadScene(
			store, systems, examples::ExamplePath("WormholeFlythrough.luau"), error, &runtime, &limits
		)
	);
	const auto camera = [&] {
		const auto *active = store.Resource<scene::ActiveCamera>();
		REQUIRE(active != nullptr);
		return active->Entity;
	};
	REQUIRE(store.Get<scene::Transform>(camera()) != nullptr);
	const core::Vector3 look = store.Get<scene::Transform>(camera())->Frame.LookVector();
	// Long enough to fly in (about four seconds) and turn.
	for (int tick = 0; tick < 60 * 9; ++tick)
		systems.Tick(store, 1.0f / 60.0f);
	const auto *rider = store.Get<scene::WormholeRider>(camera());
	REQUIRE(rider != nullptr);
	std::cout << "wormhole flythrough: w=" << rider->Position[3] << " of depth " << rider->Depth << '\n';
	// Near the middle of the throat, well inside either half.
	CHECK(std::abs(rider->Position[3]) < 0.35 * rider->Depth);
	// Looking sideways: a quarter turn from the way it flew in.
	const core::Vector3 now = store.Get<scene::Transform>(camera())->Frame.LookVector();
	CHECK(std::abs(now.Dot(look)) < 0.2f);
}
