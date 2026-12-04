// The WormholeBalls demo, ticked as a host would: balls through every shape
// arrive in room B, and frame shots at the full range of speeds bounce off
// every doorway's frame and never get through.

#include <engine/core/Paths.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/physics/Wormholes.hpp>
#include <engine/scene/Services.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <filesystem>
#include <iostream>
#include <string>

TEST_SUITE_ID("engine.examples.wormholeballs")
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

	double Count(const engine::ecs::Store &store, const std::string &name) {
		engine::ecs::AttributeValue value;
		if (!engine::ecs::GetAttribute(
				store, engine::scene::WorkspaceOf(store), engine::core::Name(name), value
			))
			return -1.0;
		if (value.Type == engine::ecs::PropertyType::Double) return value.Double;
		if (value.Type == engine::ecs::PropertyType::Int64) return double(value.Int64);
		if (value.Type == engine::ecs::PropertyType::Int32) return double(value.Int32);
		return -1.0;
	}
}

TEST_CASE("wormhole balls arrive through every shape and frame shots bounce", "[examples][wormhole]") {
	using namespace engine;
	const int rate = GENERATE(30, 60, 144, 240);
	CAPTURE(rate);
	const StagedAssets assets;
	ecs::Store store("wormhole.balls");
	ecs::Scheduler systems;
	physics::PreparePhysicsWorld(store);
	physics::RegisterPhysicsSystems(systems);
	physics::RegisterWormholeSystems(systems);
	std::string failure;
	const bool loaded =
		examples::LoadScene(store, systems, examples::ExamplePath("WormholeBalls.luau"), failure);
	INFO(failure);
	REQUIRE(loaded);
	for (int tick = 0; tick < rate * 14; ++tick)
		systems.Tick(store, 1.0f / float(rate));
	for (const char *shape : {"Sphere", "Disc", "Box", "Prism", "Torus", "Cylinder"}) {
		const double arrived = Count(store, std::string("Arrived") + shape);
		const double bounced = Count(store, std::string("Bounced") + shape);
		const double leaked = Count(store, std::string("Leaked") + shape);
		std::cout << "wormhole balls at " << rate << " " << shape << ": arrived=" << arrived
				  << " bounced=" << bounced << " leaked=" << leaked << '\n';
		INFO(shape);
		CHECK(arrived >= 15.0);
		CHECK(leaked == 0.0);
		const bool framed =
			std::string(shape) == "Disc" || std::string(shape) == "Box" || std::string(shape) == "Prism";
		if (framed) {
			// Five frame shots by the end, at 2 to 40 studs per second; those
			// whose lifetime ended are counted.
			CHECK(bounced >= 2.0);
		} else {
			CHECK(bounced == 0.0);
		}
	}
}
