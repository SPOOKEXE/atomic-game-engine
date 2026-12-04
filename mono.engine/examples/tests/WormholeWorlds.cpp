#include <engine/core/Paths.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/scene/portals/WormholeRider.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <filesystem>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.examples.wormholeworlds")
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
	"wormhole worlds demo pairs each real mouth with a stand-in where the other is", "[examples][wormhole]"
) {
	using namespace engine;
	const StagedAssets assets;
	world::Universe worlds;
	const std::array names{core::Name("wormhole.near"), core::Name("wormhole.far")};
	std::array<scene::WormholeRoute, 2> routes;
	for (size_t index = 0; index < names.size(); ++index) {
		const auto id = worlds.Create({.Name = names[index]});
		REQUIRE(id.IsValid());
		worlds.Enter(id, [&](ecs::Store &store, ecs::Scheduler &systems) {
			std::string failure;
			const bool loaded =
				examples::LoadScene(store, systems, examples::ExamplePath("WormholeWorlds.luau"), failure);
			INFO(failure);
			REQUIRE(loaded);
			std::vector<scene::WormholeRoute> found;
			scene::GatherWormholeRoutes(store, found);
			REQUIRE(found.size() == 1);
			routes[index] = found.front();
		});
	}
	for (size_t index = 0; index < routes.size(); ++index) {
		CAPTURE(index);
		CHECK(routes[index].DestinationWorld == names[1 - index]);
		// Shared frame: each stand-in sits exactly on the other world's real mouth.
		CHECK(
			(routes[index].StandInFrame.Position - routes[1 - index].MouthFrame.Position).Magnitude() < 1e-4f
		);
		CHECK(routes[index].Reach > 0.0f);
	}
}
