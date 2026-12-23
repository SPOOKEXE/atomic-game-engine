// The painted hill: every marker the demo stands up is on red ground, on the
// hill's surface and clear of its neighbours, and the clearing holds none.

#include <engine/core/Paths.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/SurfaceMasks.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <limits>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.examples.e2e.surfacemasks")
TEST_TIER("e2e")
TEST_DEPENDS("engine.scripthost.maskservice")

namespace {
	using engine::core::Name;
	using engine::core::Vector3;
	using engine::ecs::Entity;
	using engine::ecs::Store;
	namespace scene = engine::scene;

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

TEST_CASE("the painted hill grows markers on its paint alone", "[examples][scene][surface-masks]") {
	const StagedAssets assets;
	Store store("surface_masks_demo");
	engine::ecs::Scheduler systems;
	engine::script::RuntimeLimits limits;
	limits.Role = engine::script::HostRole::OfBoth();
	std::string error;
	const bool loaded = engine::examples::LoadScene(
		store, systems, engine::examples::ExamplePath("SurfaceMasks.luau"), error, nullptr, &limits
	);
	INFO(error);
	REQUIRE(loaded);

	const Name mask("Vegetation");
	CHECK(scene::SurfaceMaskColour(store, mask) == engine::core::Color3{1.0f, 0.0f, 0.0f});
	const std::vector<Entity> painted = scene::PaintedSurfaces(store, mask);
	REQUIRE(painted.size() == 1);
	const Entity hill = painted.front();
	CHECK(store.InstanceNameOf(hill) == Name("Hill"));

	std::vector<Vector3> feet;
	const Entity markers = store.FindFirstChild(scene::WorkspaceOf(store), "Markers");
	REQUIRE(markers != engine::ecs::NULL_ENTITY);
	store.EachChild(markers, [&](Entity marker) {
		const auto *at = store.Get<scene::Transform>(marker);
		const auto *extent = store.Get<scene::Collider>(marker);
		REQUIRE(at != nullptr);
		REQUIRE(extent != nullptr);
		feet.push_back(at->Frame.Position - Vector3{0.0f, extent->Extent.Y, 0.0f});
	});
	CHECK(feet.size() > 200);

	float nearest = std::numeric_limits<float>::max();
	float inClearing = std::numeric_limits<float>::max();
	for (size_t at = 0; at < feet.size(); at++) {
		const auto ground = scene::ClosestSurface(store, hill, feet[at]);
		REQUIRE(ground);
		CHECK((ground->Position - feet[at]).Magnitude() < 0.01f);
		CHECK(scene::SampleSurfaceMask(store, hill, mask, feet[at], ground->Normal) > 0.0f);
		inClearing = std::min(inClearing, std::hypot(feet[at].X, feet[at].Z));
		for (size_t other = 0; other < at; other++)
			nearest = std::min(nearest, (feet[at] - feet[other]).Magnitude());
	}
	CHECK(nearest >= 1.1f - 0.001f);
	CHECK(inClearing > 1.5f);
}
