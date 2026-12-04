// The physics park: the slide, its welded machines, its scoreboard of value
// objects and the adornments marking it, run under the real physics step.

#include <engine/core/Paths.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/gui/Components.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

TEST_SUITE_ID("engine.examples.slide")
TEST_DEPENDS("engine.scripthost.scripting")
TEST_DEPENDS("engine.physics.pipeline")
TEST_DEPENDS("engine.physics.welds")

using Catch::Approx;
using engine::core::Name;
using engine::ecs::Entity;
using engine::ecs::Scheduler;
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

	Entity InScene(Store &store, std::string_view name) {
		return store.FindFirstChild(engine::scene::WorkspaceOf(store), name);
	}

	size_t CountOfClass(Store &store, const char *klass) {
		const engine::ecs::ClassId wanted = engine::ecs::Classes::Find(Name(klass));
		size_t found = 0;
		store.EachEntity([&](Entity entity) { found += store.ClassOf(entity) == wanted ? 1 : 0; });
		return found;
	}

	engine::core::CFrame FrameOf(Store &store, Entity entity) {
		const auto *transform = store.Get<engine::scene::Transform>(entity);
		REQUIRE(transform != nullptr);
		return transform->Frame;
	}

	// Loads the park with physics and gravity registered, as a client or
	// server would run it.
	struct Park {
		Store World{"slide.park"};
		Scheduler Systems;
		std::shared_ptr<engine::script::Runtime> Runtime;

		Park() {
			std::string error;
			const bool loaded = engine::examples::LoadScene(
				World, Systems, engine::examples::ExamplePath("Slide.luau"), error, &Runtime
			);
			INFO(error);
			REQUIRE(loaded);
			REQUIRE(Runtime != nullptr);
			engine::physics::PreparePhysicsWorld(World);
			engine::physics::RegisterPhysicsSystems(Systems);
			engine::scene::PrepareGravity(World);
			engine::scene::RegisterGravitySystem(Systems);
		}

		// Ticks at 60 Hz, committing each tick the way `world::World` does so
		// the scene's `Changed` handlers see what the previous tick wrote.
		void Run(float seconds) {
			const int ticks = static_cast<int>(seconds * 60.0f);
			for (int tick = 0; tick < ticks; ++tick) {
				Systems.Tick(World, 1.0f / 60.0f);
				World.FlushSignals();
			}
		}

		Entity Value(std::string_view name) {
			const Entity scoreboard = InScene(World, "Scoreboard");
			REQUIRE(scoreboard != engine::ecs::NULL_ENTITY);
			const Entity value = World.FindFirstChild(scoreboard, name);
			INFO(name);
			REQUIRE(value != engine::ecs::NULL_ENTITY);
			return value;
		}
	};
}

TEST_CASE("the slide gives the ramp and riders their intended friction", "[examples][scene][physics]") {
	const StagedAssets assets;
	Park park;
	park.Run(0.1f);

	const auto propertiesOf = [&park](const char *name) {
		const Entity part = InScene(park.World, name);
		INFO(name);
		REQUIRE(part != engine::ecs::NULL_ENTITY);
		const auto *properties = park.World.Get<engine::scene::PhysicsProperties>(part);
		REQUIRE(properties != nullptr);
		return *properties;
	};

	CHECK_FALSE(propertiesOf("Baseplate").Custom);
	CHECK(propertiesOf("Segment_1").Friction == Approx(0.05f));
	CHECK(propertiesOf("Rail_L_1").Friction == Approx(0.05f));
	CHECK(propertiesOf("LandingPad").Friction == Approx(0.4f));

	const engine::scene::PhysicsProperties rider = propertiesOf("Block_1");
	CHECK(rider.Custom);
	CHECK(rider.Friction == Approx(0.2f));
}

TEST_CASE(
	"the slide park runs blocks down the ramp and scores their landings", "[examples][scene][physics]"
) {
	const StagedAssets assets;
	Park park;
	park.Run(8.0f);
	INFO(park.Runtime->LastError());
	CHECK(park.Runtime->LastError().empty());

	Store &world = park.World;
	const Entity seed = park.Value("Seed");
	const Entity landed = park.Value("Landed");
	const Entity lastRun = park.Value("LastRunSeconds");
	const Entity lastName = park.Value("LastLanderName");
	const Entity hopperOpen = park.Value("HopperOpen");
	const Entity lastColour = park.Value("LastColour");
	const Entity lastLanding = park.Value("LastLanding");
	const Entity cranePose = park.Value("CranePose");
	const Entity lastLander = park.Value("LastLander");

	// Every ValueBase leaf is on the board, each a real ValueBase.
	const engine::ecs::ClassId valueBase = engine::ecs::Classes::Find(Name("ValueBase"));
	for (const Entity value :
		 {seed, landed, lastRun, lastName, hopperOpen, lastColour, lastLanding, cranePose, lastLander})
		CHECK(world.IsA(value, valueBase));
	REQUIRE(world.Get<engine::scene::BoolValue>(hopperOpen) != nullptr);

	// The seed is above 32 bits, so a narrowed store would show here.
	CHECK(world.Get<engine::scene::IntValue>(seed)->Value == 9000000000ll);

	// Blocks reached the pad: integrated down the curve, launched and landed.
	const int64_t landings = world.Get<engine::scene::IntValue>(landed)->Value;
	CHECK(landings > 0);
	CHECK(world.Get<engine::scene::NumberValue>(lastRun)->Value > 1.0);

	// The last lander is a live block, and the other values describe it.
	const Entity lander = world.Get<engine::scene::ObjectValue>(lastLander)->Value;
	REQUIRE(lander != engine::ecs::NULL_ENTITY);
	REQUIRE(world.Alive(lander));
	CHECK(world.Get<engine::scene::TextContent>(lastName)->Value == world.InstanceNameOf(lander).Text());
	CHECK(FrameOf(world, lander).Position.X > 0.0f);

	// `Changed` handlers drove the scene from the values.
	const auto *lamp = world.Get<engine::scene::Visual>(InScene(world, "ScoreLamp"));
	REQUIRE(lamp != nullptr);
	const engine::core::Color3 colour = world.Get<engine::scene::Color3Value>(lastColour)->Value;
	CHECK(lamp->Tint.R == Approx(colour.R).margin(0.01f));
	CHECK(lamp->Tint.G == Approx(colour.G).margin(0.01f));
	CHECK(lamp->Tint.B == Approx(colour.B).margin(0.01f));

	const engine::core::Vector3 landing = world.Get<engine::scene::Vector3Value>(lastLanding)->Value;
	const engine::core::Vector3 marker = FrameOf(world, InScene(world, "LandingMarker")).Position;
	CHECK(marker.X == Approx(landing.X).margin(0.01f));
	CHECK(marker.Z == Approx(landing.Z).margin(0.01f));

	// The selection box follows the last lander.
	const Entity selection = world.FindFirstChild(InScene(world, "Scoreboard"), "LanderSelection");
	REQUIRE(selection != engine::ecs::NULL_ENTITY);
	const auto *selected = world.Get<engine::gui::Adornment>(selection);
	REQUIRE(selected != nullptr);
	CHECK(selected->Adornee == lander);

	// The reaper keeps the world bounded: the first block is gone after ten
	// seconds, and the live count stays under a lifetime's worth of spawns.
	park.Run(4.0f);
	CHECK(InScene(world, "Block_1") == engine::ecs::NULL_ENTITY);
	size_t blocks = 0;
	world.EachChild(engine::scene::WorkspaceOf(world), [&](Entity child) {
		if (world.InstanceNameOf(child).Text().starts_with("Block_")) blocks++;
	});
	CHECK(blocks > 0);
	CHECK(blocks <= 24);
	CHECK(world.Get<engine::scene::IntValue>(landed)->Value > landings);
}

TEST_CASE("the slide park's welded machines follow their moving anchored roots", "[examples][scene][welds]") {
	const StagedAssets assets;
	Park park;
	Store &world = park.World;

	const Entity craneRoot = InScene(world, "CraneRoot");
	const Entity craneBoom = InScene(world, "CraneBoom");
	const Entity hub = InScene(world, "SweeperHub");
	const Entity paddle = InScene(world, "SweeperPaddle");
	REQUIRE(craneRoot != engine::ecs::NULL_ENTITY);
	REQUIRE(craneBoom != engine::ecs::NULL_ENTITY);
	REQUIRE(hub != engine::ecs::NULL_ENTITY);
	REQUIRE(paddle != engine::ecs::NULL_ENTITY);

	// Both rigid joint families, wired as authored.
	const Entity craneWeld = world.FindFirstChild(craneRoot, "CraneWeld");
	const Entity firstLink = world.FindFirstChild(hub, "FirstLink");
	REQUIRE(craneWeld != engine::ecs::NULL_ENTITY);
	REQUIRE(firstLink != engine::ecs::NULL_ENTITY);
	const auto *joint = world.Get<engine::scene::JointInstance>(craneWeld);
	const auto *constraint = world.Get<engine::scene::WeldConstraint>(firstLink);
	REQUIRE(joint != nullptr);
	REQUIRE(constraint != nullptr);
	CHECK(joint->Part0 == craneRoot);
	CHECK(joint->Part1 == craneBoom);
	CHECK(constraint->Part0 == hub);
	CHECK(CountOfClass(world, "Weld") == 1);
	CHECK(CountOfClass(world, "WeldConstraint") == 2);

	const engine::core::Vector3 paddleStart = FrameOf(world, paddle).Position;
	const float paddleReach = std::hypot(
		paddleStart.X - FrameOf(world, hub).Position.X, paddleStart.Z - FrameOf(world, hub).Position.Z
	);
	park.Run(3.0f);

	// The crane head moved through its CFrameValue, and the boom held the
	// weld's C0 offset from it.
	const engine::core::CFrame root = FrameOf(world, craneRoot);
	const auto *pose = world.Get<engine::scene::CFrameValue>(park.Value("CranePose"));
	REQUIRE(pose != nullptr);
	CHECK(root.Position.Y == Approx(pose->Value.Position.Y).margin(0.05f));
	const engine::core::Vector3 expected = root.PointToWorldSpace(joint->C0.Position);
	const engine::core::Vector3 boom = FrameOf(world, craneBoom).Position;
	CHECK(boom.X == Approx(expected.X).margin(0.1f));
	CHECK(boom.Y == Approx(expected.Y).margin(0.1f));
	CHECK(boom.Z == Approx(expected.Z).margin(0.1f));

	// The sweeper turned, and the paddle two links out kept its reach.
	const engine::core::Vector3 paddleNow = FrameOf(world, paddle).Position;
	const engine::core::Vector3 hubNow = FrameOf(world, hub).Position;
	CHECK(std::hypot(paddleNow.X - hubNow.X, paddleNow.Z - hubNow.Z) == Approx(paddleReach).margin(0.1f));
	CHECK(std::hypot(paddleNow.X - paddleStart.X, paddleNow.Z - paddleStart.Z) > 2.0f);
}

TEST_CASE("the slide park marks itself with every concrete 3D adornment", "[examples][scene][adornments]") {
	const StagedAssets assets;
	Park park;
	park.Run(6.0f);
	Store &world = park.World;

	for (const char *klass : {
			 "SelectionBox",
			 "SelectionSphere",
			 "BoxHandleAdornment",
			 "SphereHandleAdornment",
			 "CylinderHandleAdornment",
			 "LineHandleAdornment",
			 "ConeHandleAdornment",
			 "Handles",
			 "ArcHandles",
		 }) {
		INFO(klass);
		CHECK(CountOfClass(world, klass) == 1);
	}

	size_t linked = 0;
	world.Each<const engine::gui::Adornment>([&](Entity, const engine::gui::Adornment &adornment) {
		if (adornment.Adornee != engine::ecs::NULL_ENTITY && world.Alive(adornment.Adornee)) linked++;
	});
	CHECK(linked == 9);
}
