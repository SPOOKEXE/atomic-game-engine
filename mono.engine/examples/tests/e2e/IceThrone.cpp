// The ice throne: the palace stands with its lamps inside the budget of one
// frame, and a visitor walks from the south door of the hall to the throne in
// about twenty seconds, while rails and walls hold.

#include <engine/core/Paths.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/physics/Characters.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Intent.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.examples.e2e.icethrone")
TEST_TIER("e2e")
TEST_DEPENDS("engine.scripthost.scripting")
TEST_DEPENDS("engine.game.charactercontroller")

using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::Store;

namespace {
	// How much larger the palace stands than it was drawn: `Layout.SCALE`.
	constexpr float SCALE = 2.75f;
	constexpr float TICK = 1.0f / 60.0f;
	// The scene only keeps its visitors from jumping over the rails.
	constexpr float JUMP_SPEED = 5.0f;

	struct ThroneAssets {
		std::filesystem::path Previous = engine::core::Paths::Assets();

		ThroneAssets() {
			engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");
		}

		~ThroneAssets() {
			engine::core::Paths::SetAssetsOverride(Previous);
		}
	};

	struct Palace {
		Store World{"ice.throne"};
		engine::ecs::Scheduler Systems;
		std::shared_ptr<engine::script::Runtime> Runtime;
		Entity Humanoid = engine::ecs::NULL_ENTITY;
		Entity Root = engine::ecs::NULL_ENTITY;
		uint32_t Lease = 0;

		Palace() {
			std::string error;
			const bool loaded = engine::examples::LoadScene(
				World, Systems, engine::examples::ExamplePath("IceThrone.luau"), error, &Runtime
			);
			INFO(error);
			REQUIRE(loaded);
			REQUIRE(Runtime != nullptr);
			engine::physics::PreparePhysicsWorld(World);
			engine::physics::RegisterPhysicsSystems(Systems);
			engine::physics::RegisterCharacterSystems(Systems);
			engine::scene::PrepareGravity(World);
			engine::scene::RegisterGravitySystem(Systems);
		}

		void Tick() {
			Systems.Tick(World, TICK);
			World.FlushSignals();
			INFO(Runtime->LastError());
			REQUIRE(Runtime->LastError().empty());
		}

		// Stands a new visitor at a place in drawn metres.
		void Visit(const char *name, const Vector3 &drawn) {
			const Entity player = engine::scene::AddPlayer(World, name);
			Tick();
			const Entity model = engine::scene::LoadCharacter(
				World, player, engine::core::CFrame(drawn * SCALE + Vector3{0, 0.3f, 0})
			);
			REQUIRE(World.Alive(model));
			Humanoid = World.Get<engine::scene::Character>(model)->Humanoid;
			Root = World.Get<engine::scene::Character>(model)->Root;
			Lease = engine::scene::PlayerDriverOf(World, Humanoid, player);
			for (int tick = 0; tick < 30; ++tick)
				Tick();
			const auto *humanoid = World.Get<engine::scene::Humanoid>(Humanoid);
			CHECK(humanoid->WalkSpeed == engine::scene::Humanoid{}.WalkSpeed);
			CHECK(humanoid->JumpSpeed == JUMP_SPEED);
		}

		Vector3 Drawn() {
			return World.Get<engine::scene::Transform>(Root)->Frame.Position * (1.0f / SCALE);
		}

		// Walks straight at a place and answers the seconds it took, or a
		// negative number when the visitor is not there in time.
		float Walk(const Vector3 &drawn, float patience) {
			for (float seconds = 0.0f; seconds < patience; seconds += TICK) {
				const Vector3 now = Drawn();
				const Vector3 off{drawn.X - now.X, 0.0f, drawn.Z - now.Z};
				if (off.Magnitude() < 0.4f) return seconds;
				(void)engine::scene::WriteIntent(
					World, Humanoid, Lease, off * (1.0f / off.Magnitude()), false, {}
				);
				Tick();
			}
			return -1.0f;
		}
	};
}

TEST_CASE("a visitor walks through the ice palace to the throne", "[examples][scene][characters]") {
	const ThroneAssets assets;
	Palace palace;

	// More lamps than one frame draws would go out and come on along the way.
	size_t lamps = 0;
	palace.World.Each<const engine::scene::Light>([&](Entity, const engine::scene::Light &) { lamps++; });
	CHECK(lamps > 0);
	CHECK(lamps <= 14);

	palace.Visit("Ada", {0.0f, -3.2f, 87.0f});
	const float ground = palace.Drawn().Y + 3.2f;
	// Up the hall, over the medallion, through the doors, round the east stair
	// of the dais, and in front of the throne.
	const std::vector<Vector3> way{
		{0.0f, -3.2f, 57.0f},
		{0.0f, -1.6f, 42.0f},
		{0.0f, 0.0f, 27.0f},
		{0.0f, 0.0f, 8.0f},
		{1.5f, 0.0f, -6.0f},
		{7.0f, 0.0f, -9.6f},
		{7.0f, 0.0f, -11.0f},
		{6.45f, 0.6f, -12.3f},
		{5.7f, 1.4f, -14.2f},
		{4.6f, 2.4f, -15.9f},
		{0.0f, 2.4f, -14.4f},
	};
	float whole = 0.0f;
	for (const Vector3 &place : way) {
		const float seconds = palace.Walk(place, 15.0f);
		const Vector3 now = palace.Drawn();
		INFO("to " << place.X << " " << place.Z << ", stands at " << now.X << " " << now.Y << " " << now.Z);
		REQUIRE(seconds >= 0.0f);
		CHECK(std::abs(now.Y - ground - place.Y) < 0.35f);
		whole += seconds;
	}
	INFO("walked " << whole << " s");
	CHECK(whole > 14.0f);
	CHECK(whole < 22.0f);

	// The rail before the throne, the rail of the landing and the wall hold.
	struct Barrier {
		const char *Name;
		Vector3 From, To;
	};
	for (const Barrier &barrier : {
			 Barrier{"dais", {2.0f, 2.4f, -14.4f}, {2.0f, 0.0f, -8.0f}},
			 Barrier{"landing", {3.0f, 0.0f, 23.0f}, {9.0f, -3.2f, 30.0f}},
			 Barrier{"platform", {3.0f, -1.6f, 47.0f}, {5.5f, -3.2f, 56.0f}},
			 Barrier{"wall", {4.0f, 0.0f, 3.0f}, {19.0f, 0.0f, 3.0f}},
		 }) {
		palace.Visit(barrier.Name, barrier.From);
		INFO(barrier.Name);
		CHECK(palace.Walk(barrier.To, 6.0f) < 0.0f);
		CHECK(palace.Drawn().Y - ground > barrier.From.Y - 0.3f);
	}
}
