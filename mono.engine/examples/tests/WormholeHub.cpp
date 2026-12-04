// WormholeHub.luau loaded as each of its four worlds: three gates per world,
// each a real mouth naming one of the others with a stand-in on the partner
// mouth, a landmark and rover that move, and a ball carried through a gate
// from one world into the next.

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

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.examples.wormholehub")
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

	constexpr float TICK = 1.0f / 60.0f;

	// One hub world with physics and wormhole traversal, gravity off.
	struct HubWorld {
		ecs::Store Store;
		ecs::Scheduler Systems;
		std::shared_ptr<script::Runtime> Runtime;

		explicit HubWorld(const char *name) : Store(name) {
			physics::PreparePhysicsWorld(Store);
			physics::RegisterPhysicsSystems(Systems);
			physics::RegisterWormholeSystems(Systems);
			script::RuntimeLimits limits;
			limits.Role = script::HostRole::OfBoth();
			std::string error;
			const bool loaded = examples::LoadScene(
				Store, Systems, examples::ExamplePath("WormholeHub.luau"), error, &Runtime, &limits
			);
			INFO(error);
			REQUIRE(loaded);
			REQUIRE(Runtime);
			REQUIRE(Runtime->Run("workspace.Gravity = 0"));
		}

		void Tick(float seconds) {
			for (int tick = 0; tick < int(std::lround(seconds / TICK)); ++tick)
				Systems.Tick(Store, TICK);
		}

		std::vector<scene::WormholeRoute> Routes() {
			std::vector<scene::WormholeRoute> found;
			scene::GatherWormholeRoutes(Store, found);
			return found;
		}

		ecs::Entity Find(const char *folder, const char *name) {
			const ecs::Entity parent = Store.FindFirstChild(scene::WorkspaceOf(Store), folder);
			return parent == ecs::NULL_ENTITY ? ecs::NULL_ENTITY : Store.FindFirstChild(parent, name);
		}

		core::CFrame FrameOf(ecs::Entity entity) {
			const auto *transform = Store.Get<scene::Transform>(entity);
			REQUIRE(transform != nullptr);
			return transform->Frame;
		}
	};

	// The same orientation, either sign of the quaternion.
	bool SameRotation(const core::CFrame &left, const core::CFrame &right) {
		return std::abs(glm::dot(left.Rotation(), right.Rotation())) > 0.9999f;
	}

	const std::array<const char *, 4> CLIENT_NAMES{
		"client.world", "client.world.1", "client.world.2", "client.world.3"
	};
	const std::array<const char *, 4> SERVER_NAMES{"hub.meadow", "hub.dunes", "hub.lagoon", "hub.starfield"};
}

TEST_CASE(
	"every hub world has three gates whose stand-ins sit on their partners' mouths",
	"[examples][wormhole][wormholehub]"
) {
	const StagedAssets assets;
	for (const auto &names : {CLIENT_NAMES, SERVER_NAMES}) {
		CAPTURE(names[0]);
		std::array<std::unique_ptr<HubWorld>, 4> worlds;
		std::array<std::vector<scene::WormholeRoute>, 4> routes;
		for (size_t index = 0; index < worlds.size(); ++index) {
			worlds[index] = std::make_unique<HubWorld>(names[index]);
			routes[index] = worlds[index]->Routes();
			CAPTURE(index);
			REQUIRE(routes[index].size() == 3);
		}
		for (size_t from = 0; from < worlds.size(); ++from) {
			for (size_t to = 0; to < worlds.size(); ++to) {
				if (from == to) continue;
				CAPTURE(from, to);
				const auto leads = [&](size_t world, size_t destination) -> const scene::WormholeRoute * {
					for (const auto &route : routes[world])
						if (route.DestinationWorld == core::Name(names[destination])) return &route;
					return nullptr;
				};
				const scene::WormholeRoute *out = leads(from, to);
				const scene::WormholeRoute *back = leads(to, from);
				REQUIRE(out != nullptr);
				REQUIRE(back != nullptr);
				// Shared frame: each stand-in is its partner's real mouth, placed and turned.
				CHECK((out->StandInFrame.Position - back->MouthFrame.Position).Magnitude() < 1e-4f);
				CHECK(SameRotation(out->StandInFrame, back->MouthFrame));
				CHECK(out->Reach > 0.0f);
			}
		}
		// Twelve mouths, no two in one place, so no stand-in lands on a real mouth.
		std::vector<core::Vector3> mouths;
		for (const auto &world : routes)
			for (const auto &route : world)
				mouths.push_back(route.MouthFrame.Position);
		for (size_t left = 0; left < mouths.size(); ++left)
			for (size_t right = left + 1; right < mouths.size(); ++right)
				CHECK((mouths[left] - mouths[right]).Magnitude() > 10.0f);
	}
}

TEST_CASE("each hub world's landmark turns and its rover rolls", "[examples][wormhole][wormholehub]") {
	const StagedAssets assets;
	for (const char *name : CLIENT_NAMES) {
		CAPTURE(name);
		HubWorld world(name);
		const ecs::Entity spinner = world.Find("Landmark", "Spinner");
		const ecs::Entity rover = world.Find("Landmark", "Rover");
		REQUIRE(spinner != ecs::NULL_ENTITY);
		REQUIRE(rover != ecs::NULL_ENTITY);
		const bool gated = world.Find("Gates", "GateMeadow") != ecs::NULL_ENTITY ||
						   world.Find("Gates", "GateDunes") != ecs::NULL_ENTITY;
		REQUIRE(gated);
		REQUIRE(world.Runtime->Run(
			"local Lighting = game:GetService('Lighting') "
			"assert(Lighting:FindFirstChildWhichIsA('SkyboxCompute'), 'no sky') "
			"assert(Lighting:FindFirstChildWhichIsA('BloomEffect'), 'no bloom')"
		));
		world.Tick(0.1f);
		const core::CFrame spinStart = world.FrameOf(spinner);
		const core::CFrame roverStart = world.FrameOf(rover);
		world.Tick(1.0f);
		CHECK(!SameRotation(spinStart, world.FrameOf(spinner)));
		CHECK((world.FrameOf(rover).Position - roverStart.Position).Magnitude() > 2.0f);
	}
}

TEST_CASE(
	"a ball through the meadow's dunes gate comes out walking into the dunes",
	"[examples][wormhole][wormholehub]"
) {
	const StagedAssets assets;
	HubWorld meadow(CLIENT_NAMES[0]);
	HubWorld dunes(CLIENT_NAMES[1]);

	// The meadow's gate to the dunes is at z = 16, looking out along +Z.
	REQUIRE(meadow.Runtime->Run(
		"local ball = Instance.new('MeshPart') ball.Name = 'Traveller' ball.MeshId = 'engine.Sphere' "
		"ball.CollisionShape = Enum.ShapeKind.Sphere ball.Anchored = false ball.CanCollide = false "
		"ball.Size = Vector3.new(0.4, 0.4, 0.4) ball.Position = Vector3.new(0.3, 3, 10) "
		"ball.Parent = workspace ball:SetLinearVelocity(Vector3.new(0, 0, 8))"
	));
	const ecs::Entity ball = meadow.Store.FindFirstChild(scene::WorkspaceOf(meadow.Store), "Traveller");
	REQUIRE(ball != ecs::NULL_ENTITY);
	// Reaches the mouth in three quarters of a second and is held at the far
	// edge of the throat: the dunes' to finish.
	meadow.Tick(1.5f);
	REQUIRE(meadow.Store.Has<scene::WormholeRider>(ball));
	scene::WormholeCarry carry;
	REQUIRE(scene::CaptureWormholeCarry(meadow.Store, ball, carry));

	REQUIRE(dunes.Runtime->Run(
		"local ball = Instance.new('MeshPart') ball.Name = 'Arrival' ball.MeshId = 'engine.Sphere' "
		"ball.CollisionShape = Enum.ShapeKind.Sphere ball.Anchored = false ball.CanCollide = false "
		"ball.Size = Vector3.new(0.4, 0.4, 0.4) ball.Position = Vector3.new(0, 50, 0) ball.Parent = workspace"
	));
	const ecs::Entity arrival = dunes.Store.FindFirstChild(scene::WorkspaceOf(dunes.Store), "Arrival");
	REQUIRE(arrival != ecs::NULL_ENTITY);
	REQUIRE(scene::AdmitWormholeCarry(dunes.Store, arrival, carry, core::Name(CLIENT_NAMES[0])));

	// The dunes' gate to the meadow is at x = 16 on the island 100 below,
	// looking in along -X: the ball rolls on into the plaza at its old speed.
	dunes.Tick(0.5f);
	CHECK_FALSE(dunes.Store.Has<scene::WormholeRider>(arrival));
	const core::Vector3 first = dunes.FrameOf(arrival).Position;
	dunes.Tick(0.5f);
	const core::Vector3 second = dunes.FrameOf(arrival).Position;
	INFO("arrived at " << first.X << ", " << first.Y << ", " << first.Z);
	CHECK(first.X < 16.0f);
	CHECK(first.X > 8.0f);
	CHECK(std::abs(first.Y - (-97.0f)) < 0.5f);
	CHECK(std::abs(first.Z) < 1.0f);
	// Heading and momentum carried: 8 a second along -X.
	CHECK(std::abs((first.X - second.X) - 4.0f) < 0.5f);
	CHECK(std::abs(second.Z - first.Z) < 0.1f);
}
