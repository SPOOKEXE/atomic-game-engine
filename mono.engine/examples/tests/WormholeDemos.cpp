// The doorway demos built on wormholes, ticked as a host would: each one's
// claim is where a body comes out, so a ball is rolled through and found.

#include <engine/core/Paths.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/physics/Wormholes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/portals/Wormhole.hpp>
#include <engine/scene/portals/WormholeRider.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <array>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.examples.wormholedemos")
TEST_DEPENDS("engine.examples.scene")

namespace {
	using namespace engine;

	struct StagedAssets {
		std::filesystem::path Previous = core::Paths::Assets();
		StagedAssets() {
			core::Paths::SetAssetsOverride(core::Paths::Base().parent_path() / "assets");
		}
		~StagedAssets() {
			core::Paths::SetAssetsOverride(Previous);
		}
	};

	// One ball: where it starts, its velocity, how long it rolls, and the box
	// (low and high corners) it must end in.
	struct Roll {
		core::Vector3 Start;
		core::Vector3 Velocity;
		float Seconds;
		core::Vector3 Low;
		core::Vector3 High;
	};

	// A demo loaded with physics and wormhole traversal, gravity off, ticked at
	// 30, 60, 144 or 240 frames a second, one per Catch2 generator run.
	struct Demo {
		ecs::Store Store{"wormhole.demo"};
		ecs::Scheduler Systems;
		std::shared_ptr<script::Runtime> Runtime;
		int Rate = GENERATE(30, 60, 144, 240);

		explicit Demo(const char *scene) {
			physics::PreparePhysicsWorld(Store);
			physics::RegisterPhysicsSystems(Systems);
			physics::RegisterWormholeSystems(Systems);
			script::RuntimeLimits limits;
			limits.Role = script::HostRole::OfBoth();
			std::string error;
			const bool loaded =
				examples::LoadScene(Store, Systems, examples::ExamplePath(scene), error, &Runtime, &limits);
			INFO(error);
			REQUIRE(loaded);
			REQUIRE(Runtime);
			REQUIRE(Runtime->Run("workspace.Gravity = 0"));
		}

		size_t Pairs() {
			std::array<scene::WormholeState, scene::MAX_SCENE_WORMHOLES> pairs{};
			return scene::ResolveWormholes(Store, pairs);
		}

		// Rolls a ball and returns where it is after `roll.Seconds`.
		core::Vector3 Rolled(const Roll &roll) {
			const auto number = [](float value) { return std::to_string(value); };
			const std::string spawn =
				"local ball = Instance.new('MeshPart') ball.Name = 'DemoBall' ball.MeshId = 'engine.Sphere' "
				"ball.CollisionShape = Enum.ShapeKind.Sphere ball.Anchored = false ball.CanCollide = false "
				"ball.Size = Vector3.new(0.3, 0.3, 0.3) ball.Position = Vector3.new(" +
				number(roll.Start.X) + "," + number(roll.Start.Y) + "," + number(roll.Start.Z) +
				") ball.Parent = workspace ball:SetLinearVelocity(Vector3.new(" + number(roll.Velocity.X) +
				"," + number(roll.Velocity.Y) + "," + number(roll.Velocity.Z) + "))";
			INFO(Runtime->LastError());
			REQUIRE(Runtime->Run(spawn));
			for (int tick = 0; tick < int(roll.Seconds * float(Rate)); ++tick)
				Systems.Tick(Store, 1.0f / float(Rate));
			const ecs::Entity ball = Store.FindFirstChild(scene::WorkspaceOf(Store), "DemoBall");
			REQUIRE(ball != ecs::NULL_ENTITY);
			return Store.Get<scene::Transform>(ball)->Frame.Position;
		}

		void Check(const Roll &roll) {
			INFO("at " << Rate << " frames a second");
			const core::Vector3 at = Rolled(roll);
			std::cout << "wormhole demo ball: " << at.X << ", " << at.Y << ", " << at.Z << '\n';
			CHECK(at.X >= roll.Low.X);
			CHECK(at.X <= roll.High.X);
			CHECK(at.Z >= roll.Low.Z);
			CHECK(at.Z <= roll.High.Z);
		}
	};
}

TEST_CASE("the hallway's long corridor leads into its short one", "[examples][wormhole]") {
	const StagedAssets assets;
	Demo demo("Hallway.luau");
	CHECK(demo.Pairs() == 2);
	// Into the long corridor's north mouth at z = 16, out of the short
	// corridor's north mouth at x = 20 and z = 2, still heading south.
	demo.Check({{-20, 3, 20}, {0, 0, -8}, 0.75f, {19, 0, -1.5f}, {21, 0, 1.5f}});
}

TEST_CASE("the tunnels are shorter and longer inside than out", "[examples][wormhole]") {
	const StagedAssets assets;
	SECTION("the long tunnel skips its middle") {
		Demo demo("Tunnels.luau");
		CHECK(demo.Pairs() == 3);
		// The skip doorway at z = 14 comes out at z = -14.
		demo.Check({{-20, 3, 22}, {0, 0, -8}, 1.25f, {-21, 0, -17}, {-19, 0, -14}});
	}
	SECTION("the short tunnel opens into its long interior") {
		Demo demo("Tunnels.luau");
		// The east box's doorway at z = 1 comes out of the interior's at z = 13.
		demo.Check({{20, 3, 6}, {0, 0, -8}, 1.5f, {53, 0, 4}, {55, 0, 8}});
	}
}

TEST_CASE("walking west out of the garden comes out walking north into the hall", "[examples][wormhole]") {
	const StagedAssets assets;
	Demo demo("Portals-1-world.luau");
	CHECK(demo.Pairs() == 1);
	// The garden's west wall at x = 0 is the hall's south wall at z = 0: a
	// quarter turn, and the wall's middle lands on the wall's middle.
	demo.Check({{10, 3, 20}, {-8, 0, 0}, 2.0f, {-21, 0, -8}, {-19, 0, -4}});
}

TEST_CASE(
	"the non-euclidean exhibits are thirteen doorways and the first is short inside", "[examples][wormhole]"
) {
	const StagedAssets assets;
	Demo demo("NonEuclidean.luau");
	CHECK(demo.Pairs() == 13);
	// Exhibit 1's mouth at the origin opens onto its short passage 500 away.
	demo.Check({{0, 3, 4}, {0, 0, -8}, 1.0f, {-1, 0, -506}, {1, 0, -502}});
}

TEST_CASE(
	"the cross-world doorway scenes pair each real mouth with a stand-in on the other", "[examples][wormhole]"
) {
	const StagedAssets assets;
	struct Case {
		const char *Scene;
		std::array<core::Name, 2> Worlds;
	};
	for (const Case &row : {
			 Case{"CrossWorldSeam.luau", {core::Name("client.world"), core::Name("client.world.1")}},
			 Case{
				 "ImmersivePortals.luau",
				 {core::Name("immersive-portals-demo-1"), core::Name("immersive-portals-demo-2")}
			 },
		 }) {
		CAPTURE(row.Scene);
		world::Universe worlds;
		std::array<scene::WormholeRoute, 2> routes;
		for (size_t index = 0; index < row.Worlds.size(); ++index) {
			const auto id = worlds.Create({.Name = row.Worlds[index]});
			REQUIRE(id.IsValid());
			worlds.Enter(id, [&](ecs::Store &store, ecs::Scheduler &systems) {
				std::string failure;
				const bool loaded =
					examples::LoadScene(store, systems, examples::ExamplePath(row.Scene), failure);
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
			CHECK(routes[index].DestinationWorld == row.Worlds[1 - index]);
			CHECK(
				(routes[index].StandInFrame.Position - routes[1 - index].MouthFrame.Position).Magnitude() <
				1e-4f
			);
			CHECK(routes[index].Reach > 0.0f);
		}
	}
}
