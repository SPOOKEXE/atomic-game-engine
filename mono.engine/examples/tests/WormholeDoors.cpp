// The WormholeDoors demo, ticked as a host would: a ball rolled through each
// door arrives where that door leads, heading the same way.

#include <engine/core/Paths.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/physics/Wormholes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/portals/Wormhole.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>

TEST_SUITE_ID("engine.examples.wormholedoors")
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

	// One ball: where it starts, its velocity, and the box it must end in.
	struct Shot {
		const char *Name;
		engine::core::Vector3 Start;
		engine::core::Vector3 Velocity;
		engine::core::Vector3 Low;
		engine::core::Vector3 High;
	};
}

TEST_CASE("wormhole doors lead to their gardens, the hall and the hallway's far half", "[examples][wormhole]") {
	using namespace engine;
	const StagedAssets assets;
	ecs::Store store("wormhole.doors");
	ecs::Scheduler systems;
	physics::PreparePhysicsWorld(store);
	physics::RegisterPhysicsSystems(systems);
	physics::RegisterWormholeSystems(systems);
	script::RuntimeLimits limits;
	limits.Role = script::HostRole::OfBoth();
	std::shared_ptr<script::Runtime> runtime;
	std::string error;
	INFO(error);
	REQUIRE(examples::LoadScene(store, systems, examples::ExamplePath("WormholeDoors.luau"), error, &runtime, &limits));
	REQUIRE(runtime);
	std::array<scene::WormholeState, scene::MAX_SCENE_WORMHOLES> pairs{};
	CHECK(scene::ResolveWormholes(store, pairs) == 5);

	// Doors lead along -Z (hub, shed) or -X (hallway); each ball keeps going.
	const std::array shots{
		Shot{"SquareBall", {-8, 1.5f, 4}, {0, 0, -8}, {990, 0, -60}, {1010, 4, -1}},
		Shot{"CircleBall", {0, 1.5f, 4}, {0, 0, -8}, {990, 0, 140}, {1010, 4, 199}},
		Shot{"TriangleBall", {8, 1.2f, 4}, {0, 0, -8}, {990, 0, 340}, {1010, 4, 399}},
		Shot{"ShedBall", {-24, 1.5f, 22}, {0, 0, -8}, {1990, 0, -40}, {2010, 4, -1}},
		Shot{"HallwayBall", {35, 1.5f, 24}, {-8, 0, 0}, {2990, 0, -2}, {2999, 4, 2}},
	};
	std::string spawn = "workspace.Gravity = 0\n";
	for (const Shot &shot : shots) {
		spawn += std::string("do local ball = Instance.new('MeshPart') ball.Name = '") + shot.Name +
				 "' ball.MeshId = 'engine.Sphere' ball.CollisionShape = Enum.ShapeKind.Sphere ball.Anchored = false"
				 " ball.Size = Vector3.new(0.3, 0.3, 0.3) ball.Position = Vector3.new(" +
				 std::to_string(shot.Start.X) + "," + std::to_string(shot.Start.Y) + "," + std::to_string(shot.Start.Z) +
				 ") ball.Parent = workspace ball:SetLinearVelocity(Vector3.new(" + std::to_string(shot.Velocity.X) +
				 "," + std::to_string(shot.Velocity.Y) + "," + std::to_string(shot.Velocity.Z) + ")) end\n";
	}
	INFO(runtime->LastError());
	REQUIRE(runtime->Run(spawn));
	// Long enough to cross about six studs at eight studs per second.
	for (int tick = 0; tick < 60 * 2; ++tick)
		systems.Tick(store, 1.0f / 60.0f);
	for (const Shot &shot : shots) {
		const ecs::Entity ball = store.FindFirstChild(scene::WorkspaceOf(store), shot.Name);
		REQUIRE(ball != ecs::NULL_ENTITY);
		const core::Vector3 at = store.Get<scene::Transform>(ball)->Frame.Position;
		std::cout << "wormhole doors " << shot.Name << ": " << at.X << ", " << at.Y << ", " << at.Z << '\n';
		INFO(shot.Name);
		CHECK(at.X >= shot.Low.X);
		CHECK(at.X <= shot.High.X);
		CHECK(at.Z >= shot.Low.Z);
		CHECK(at.Z <= shot.High.Z);
	}
}
