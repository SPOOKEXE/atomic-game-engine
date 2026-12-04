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
#include <catch2/generators/catch_generators.hpp>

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

TEST_CASE(
	"wormhole doors lead to their gardens, the hall and the hallway's far half", "[examples][wormhole]"
) {
	using namespace engine;
	const int rate = GENERATE(30, 60, 144, 240);
	CAPTURE(rate);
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
	REQUIRE(
		examples::LoadScene(
			store, systems, examples::ExamplePath("WormholeDoors.luau"), error, &runtime, &limits
		)
	);
	REQUIRE(runtime);
	std::array<scene::WormholeState, scene::MAX_SCENE_WORMHOLES> pairs{};
	CHECK(scene::ResolveWormholes(store, pairs) == 5);

	// Doors lead along -Z (hub, shed) or -X (hallway); each ball keeps going.
	const std::array shots{
		Shot{"SquareBall", {-20, 3.75f, 10}, {0, 0, -20}, {2475, 0, -150}, {2525, 10, -2.5f}},
		Shot{"CircleBall", {0, 3.75f, 10}, {0, 0, -20}, {2475, 0, 350}, {2525, 10, 497.5f}},
		Shot{"TriangleBall", {20, 3.0f, 10}, {0, 0, -20}, {2475, 0, 850}, {2525, 10, 997.5f}},
		Shot{"ShedBall", {-60, 3.75f, 55}, {0, 0, -20}, {4975, 0, -100}, {5025, 10, -2.5f}},
		Shot{"HallwayBall", {87.5f, 3.75f, 60}, {-20, 0, 0}, {7475, 0, -5}, {7497.5f, 10, 5}},
	};
	std::string spawn = "workspace.Gravity = 0\n";
	for (const Shot &shot : shots) {
		spawn += std::string("do local ball = Instance.new('MeshPart') ball.Name = '") + shot.Name +
				 "' ball.MeshId = 'engine.Sphere' ball.CollisionShape = Enum.ShapeKind.Sphere ball.Anchored "
				 "= false"
				 " ball.Size = Vector3.new(0.3, 0.3, 0.3) ball.Position = Vector3.new(" +
				 std::to_string(shot.Start.X) + "," + std::to_string(shot.Start.Y) + "," +
				 std::to_string(shot.Start.Z) +
				 ") ball.Parent = workspace ball:SetLinearVelocity(Vector3.new(" +
				 std::to_string(shot.Velocity.X) + "," + std::to_string(shot.Velocity.Y) + "," +
				 std::to_string(shot.Velocity.Z) + ")) end\n";
	}
	INFO(runtime->LastError());
	REQUIRE(runtime->Run(spawn));
	// Long enough to cross about fifteen studs at twenty studs per second.
	for (int tick = 0; tick < rate * 2; ++tick)
		systems.Tick(store, 1.0f / float(rate));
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
