// The WormholeLab demo's controls: the client panel forwards each control to
// the scene script through `WormholeLabControl`, which steps, sets and clamps
// mouth A's throat and size, cycles its shape, and holds the automatic cycle.

#include <engine/core/Paths.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/portals/Wormhole.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

TEST_SUITE_ID("engine.examples.e2e.wormholelab")
TEST_TIER("e2e")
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

	// Sends one control the way the client panel does, then lets it land.
	void Control(engine::script::Runtime &runtime, std::string_view payload) {
		const std::string forward = "game:GetService('ReplicatedStorage').WormholeLabControl:FireServer('" +
									std::string(payload) + "')";
		INFO(runtime.LastError());
		REQUIRE(runtime.Run(forward));
		REQUIRE(runtime.Heartbeat(0.0f));
		REQUIRE(runtime.Heartbeat(0.0f));
	}
}

TEST_CASE("wormhole lab controls step, set and clamp the mouth and cycle its shape", "[examples][wormhole]") {
	using namespace engine;
	const StagedAssets assets;
	ecs::Store store("wormhole.lab");
	ecs::Scheduler systems;
	script::RuntimeLimits limits;
	limits.Role = script::HostRole::OfBoth();
	std::shared_ptr<script::Runtime> runtime;
	std::string error;
	INFO(error);
	REQUIRE(
		examples::LoadScene(
			store, systems, examples::ExamplePath("WormholeLab.luau"), error, &runtime, &limits
		)
	);
	REQUIRE(runtime);
	const ecs::Entity mouth = store.FindFirstChild(scene::WorkspaceOf(store), "MouthA");
	REQUIRE(mouth != ecs::NULL_ENTITY);
	const auto wormhole = [&] { return *store.Get<scene::Wormhole>(mouth); };

	const float depth = wormhole().Depth;
	Control(*runtime, "Depth+");
	CHECK(wormhole().Depth == Catch::Approx(depth + 0.1f));
	Control(*runtime, "Squash=0.5");
	CHECK(wormhole().Squash == Catch::Approx(0.5f));
	// Out of range and malformed values are clamped or ignored.
	Control(*runtime, "Softness=40");
	CHECK(wormhole().Softness == Catch::Approx(1.0f));
	Control(*runtime, "Softness=nan");
	CHECK(wormhole().Softness == Catch::Approx(1.0f));
	Control(*runtime, "Bogus+");
	const core::Vector3 size = wormhole().Size;
	Control(*runtime, "Size=2");
	CHECK(wormhole().Size.X == Catch::Approx(size.X * 2.0f));

	const scene::WormholeShape before = wormhole().Shape;
	Control(*runtime, "Shape");
	CHECK(wormhole().Shape != before);
	ecs::AttributeValue hold;
	REQUIRE(ecs::GetAttribute(store, scene::WorkspaceOf(store), core::Name("WormholeLabHold"), hold));
	CHECK(hold.Bool);
	// Held: the automatic cycle no longer moves the shape on.
	const scene::WormholeShape held = wormhole().Shape;
	for (int beat = 0; beat < 10; ++beat)
		REQUIRE(runtime->Heartbeat(1.0f));
	CHECK(wormhole().Shape == held);
	ecs::AttributeValue published;
	REQUIRE(ecs::GetAttribute(store, scene::WorkspaceOf(store), core::Name("WormholeLabSquash"), published));
	CHECK(published.Double == Catch::Approx(0.5));
}
