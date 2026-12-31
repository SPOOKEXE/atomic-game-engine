// What a tick of a thousand walking characters costs with the installed controller, on dry ground:
// in a world without water, beside a sea, and on a planet with one. None of them is in the water,
// so the three should cost the same.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/physics/Characters.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Intent.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/environment/WaterBody.hpp>
#include <engine/scene/planets/Planets.hpp>
#include <engine/script/DefaultPlayerScripts.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/testing/Bench.hpp>
#include <engine/water/WaterStep.hpp>

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.game.bench.charactercrowd")

namespace charactercrowd_bench {
	using namespace engine;
	using core::Vector3;
	using ecs::Entity;

	constexpr int WALKERS = 1'000, TICKS = 10;
	constexpr float TICK = 1.0f / 60.0f;

	enum class Land { Dry, BesideSea, Planet };

	struct Crowd {
		struct Walker {
			Entity Root, Humanoid;
			uint32_t Lease = 0;
		};
		ecs::Store Store{"crowd"};
		ecs::Scheduler Systems;
		std::shared_ptr<script::Runtime> Runtime;
		std::vector<Walker> Walkers;
		int Ticks = 0;

		explicit Crowd(Land land) {
			game::RegisterGameClasses();
			water::RegisterWaterTypes();
			scene::InstallServices(Store);
			Store.SetResource(script::SourceCache{});
			(void)script::InstallDefaultPlayerScripts(Store);
			physics::PreparePhysicsWorld(Store);
			scene::PrepareGravity(Store);
			physics::RegisterPhysicsSystems(Systems);
			physics::RegisterCharacterSystems(Systems);
			scene::RegisterGravitySystem(Systems);
			water::RegisterWaterSystem(Systems);
			script::RuntimeLimits limits;
			limits.Role = script::HostRole::OfServer();
			std::string error;
			Runtime = game::StartWorldScripts(Store, Systems, limits, error);
			if (Runtime == nullptr) {
				std::cerr << "character crowd bench: " << error << '\n';
				std::abort();
			}
			if (land == Land::BesideSea) {
				const Entity sea = Store.CreateInstance(scene::WaterBodyClass(), "Sea");
				Store.GetMutable<scene::WaterBody>(sea)->Shape = scene::WaterShape::Ocean;
				Store.GetMutable<scene::Transform>(sea)->Frame.Position.Y = -20.0f;
				Store.SetParent(sea, scene::WorkspaceOf(Store));
			} else if (land == Land::Planet) {
				const Entity planet = Store.CreateInstance(ecs::Classes::Find(core::Name("TerrainPlanet")));
				scene::TerrainPlanet row;
				row.Radius = 1.0e6f;
				row.Position = {0.0f, -1.0e6f - 20.0f, 0.0f};
				Store.Set(planet, row);
				Store.SetParent(planet, scene::TerrainInstanceOf(Store));
			}
			const Entity floor =
				scene::MakePart(Store, {.Frame = core::CFrame(Vector3{0, -1, 0}), .Size = {400, 2, 400}});
			Store.SetParent(floor, scene::WorkspaceOf(Store));
			for (int at = 0; at < WALKERS; ++at) {
				scene::CharacterDesc desc;
				desc.Frame = core::CFrame(
					Vector3{float(at % 40) * 6.0f - 120.0f, 0.1f, float(at / 40) * 6.0f - 75.0f}
				);
				const Entity model = scene::MakeCharacter(Store, desc);
				const scene::Character rig = *Store.Get<scene::Character>(model);
				Walkers.push_back(
					{rig.Root,
					 rig.Humanoid,
					 scene::AcquireDriver(Store, rig.Humanoid, scene::DriverKind::Script, ecs::NULL_ENTITY)}
				);
			}
			for (int tick = 0; tick < 240; ++tick)
				Step(tick % 90 == 60);
			// Two builds that walk alike print the same.
			uint64_t poses = 0xcbf29ce484222325ull;
			for (const Walker &walker : Walkers) {
				const core::CFrame &frame = Store.Get<scene::Transform>(walker.Root)->Frame;
				uint32_t words[sizeof(frame) / 4];
				std::memcpy(words, &frame, sizeof(words));
				for (const uint32_t word : words)
					poses = (poses ^ word) * 0x100000001b3ull;
			}
			std::cerr << "character crowd bench: poses " << std::hex << poses << std::dec << '\n';
		}

		// Everybody walks round a circle.
		void Step(bool jump = false) {
			const float turn = float(Ticks++) * 0.18f;
			const Vector3 way{std::cos(turn), 0.0f, std::sin(turn)};
			for (const Walker &walker : Walkers)
				(void)scene::WriteIntent(Store, walker.Humanoid, walker.Lease, way, jump, {});
			Systems.Tick(Store, TICK);
		}
	};

	void Walk(Land land) {
		static std::unique_ptr<Crowd> crowds[3];
		std::unique_ptr<Crowd> &crowd = crowds[size_t(land)];
		if (!crowd) crowd = std::make_unique<Crowd>(land);
		for (int tick = 0; tick < TICKS; ++tick)
			crowd->Step();
	}
}

BENCH("characters - 1,000 walk, no water in the world", charactercrowd_bench::TICKS) {
	charactercrowd_bench::Walk(charactercrowd_bench::Land::Dry);
}
BENCH("characters - 1,000 walk 20 m over a sea", charactercrowd_bench::TICKS) {
	charactercrowd_bench::Walk(charactercrowd_bench::Land::BesideSea);
}
BENCH("characters - 1,000 walk 20 m over the sea of a planet", charactercrowd_bench::TICKS) {
	charactercrowd_bench::Walk(charactercrowd_bench::Land::Planet);
}
