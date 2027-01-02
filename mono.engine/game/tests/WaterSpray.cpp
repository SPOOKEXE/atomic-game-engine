// The spray of falls and waves on a machine that draws, and nothing of it on any other.

#include <engine/assets/Builtin.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/ParticleSystem.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/game/Game.hpp>
#include <engine/game/WaterSpray.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/environment/Sunlight.hpp>
#include <engine/scene/environment/WaterBody.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/vegetation/Layer.hpp>
#include <engine/vegetation/Streaming.hpp>
#include <engine/water/WaterStep.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <initializer_list>
#include <string>
#include <thread>
#include <vector>

TEST_SUITE_ID("engine.game.water-spray")
TEST_DEPENDS("engine.water.spray")
TEST_DEPENDS("engine.effects.particles")

using namespace engine;
using core::Vector3;

namespace {
	constexpr double TICK = 1.0 / 60.0;

	// A world whose camera looks at the origin, as a client or a server has it.
	struct Falls {
		ecs::Store Store{"falls"};
		ecs::Scheduler Systems;
		ecs::Entity Workspace;

		explicit Falls(bool draws) {
			game::RegisterGameClasses();
			physics::RegisterPhysicsComponents();
			effects::RegisterEffectComponents();
			water::RegisterWaterTypes();
			Workspace = scene::InstallServices(Store);
			const ecs::Entity camera = scene::EnsureWorldCamera(Store);
			Store.Set(
				camera,
				scene::Transform{core::CFrame::LookAt(Vector3{20.0f, 6.0f, 30.0f}, Vector3{0.0f, 0.0f, 0.0f})}
			);
			scene::SetViewportSize(Store, 1920, 1080);
			physics::PreparePhysicsWorld(Store, 4.0f);
			physics::RegisterPhysicsSystems(Systems);
			water::RegisterWaterSystem(Systems);
			game::RegisterWaterSpraySystem(Systems);
			if (!draws) return;
			effects::InstallParticles(Store, 1u << 16);
			Store.ResourceMutable<effects::ParticleSystem>()->DeviceStepped = true;
			Systems.Add("refresh-emitters-after-scripts", ecs::Phase::Simulation, [](ecs::Store &store) {
				(void)effects::RefreshEmitters(store);
				(void)effects::StepParticles(store, static_cast<float>(TICK));
			});
		}

		ecs::Entity River(std::initializer_list<Vector3> places, scene::WaterPoint shape) {
			const ecs::Entity river = Store.CreateInstance(scene::WaterBodyClass(), "River");
			Store.SetParent(river, Workspace);
			Store.GetMutable<scene::WaterBody>(river)->Shape = scene::WaterShape::River;
			for (const Vector3 &place : places) {
				const ecs::Entity point = Store.CreateInstance(scene::WaterPointClass(), "Point");
				Store.SetParent(point, river);
				Store.Set(point, scene::Transform{core::CFrame{place}});
				Store.Set(point, shape);
			}
			return river;
		}

		// A river that falls eight metres at the origin.
		ecs::Entity Fall() {
			return River(
				{{-40.0f, 8.1f, 0.0f}, {0.0f, 8.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {60.0f, -0.1f, 0.0f}},
				{6.0f, 0.6f, 2.0f}
			);
		}

		void Run(int ticks) {
			for (int tick = 0; tick < ticks; tick++)
				Systems.Tick(Store, TICK);
		}

		std::vector<ecs::Entity> Emitters() {
			std::vector<ecs::Entity> found;
			Store.Each<const game::WaterSprayEmitter>(
				[&](ecs::Entity entity, const game::WaterSprayEmitter &) { found.push_back(entity); }
			);
			return found;
		}

		// Everything a game file is written from.
		std::vector<ecs::Entity> Roots() {
			std::vector<ecs::Entity> roots;
			Store.EachRoot([&](ecs::Entity root) { roots.push_back(root); });
			return roots;
		}

		size_t Bursts() const {
			return Store.Resource<effects::ParticleSystem>()->Births.size();
		}
	};
}

TEST_CASE("a fall in sight throws drops and mist, and only where they are drawn", "[game][water][spray]") {
	Falls drawn(true);
	const ecs::Entity river = drawn.Fall();
	const std::vector<ecs::Entity> before = drawn.Roots();
	drawn.Run(90);
	const std::vector<ecs::Entity> emitters = drawn.Emitters();
	REQUIRE(emitters.size() == 3);
	CHECK(game::WaterSpraySources(drawn.Store) == 1);
	CHECK(drawn.Bursts() > 0);
	const auto &particles = *drawn.Store.Resource<effects::ParticleSystem>();
	// Drops and mist. The white water is for waves that strike.
	CHECK(particles.Blocks.size() == 2);
	for (const effects::ParticleBirths &burst : particles.Births) {
		// At the foot of the fall and over the width of the river.
		CHECK(std::fabs(burst.Start.Position.X - 1.0f) < 2.0f);
		CHECK(std::fabs(burst.Start.Position.Z) <= 3.1f);
		CHECK(std::fabs(burst.Start.Position.Y) < 1.0f);
	}
	for (const ecs::Entity emitter : emitters) {
		CHECK(ecs::Store::IsPredicted(emitter));
		CHECK(drawn.Store.ParentOf(emitter) == ecs::NULL_ENTITY);
		CHECK_FALSE(drawn.Store.Has<ecs::Hierarchy>(emitter));
		const auto *look = drawn.Store.Get<effects::ParticleEmitter>(emitter);
		CHECK(look->Rate == 0.0f);
		// Torn water, where a soft disc would read as a ball.
		CHECK(look->Texture == core::Name(assets::BuiltinName(assets::BuiltinTexture::Spray)));
	}
	// A game file does not hold them.
	CHECK(drawn.Roots() == before);

	// Nor does the document that Studio saves, also of a copy of the world with all of its rows.
	{
		world::Universe worlds;
		world::WorldSettings settings;
		settings.Name = core::Name("Falls");
		const world::WorldId copy = worlds.Create(settings);
		REQUIRE(copy.IsValid());
		size_t copied = 0;
		(void)worlds.Enter(copy, [&](ecs::Store &store) {
			REQUIRE(drawn.Store.CloneTo(store));
			copied = store.CountMatching<game::WaterSprayEmitter>();
		});
		CHECK(copied == 3);
		std::string error;
		const std::string document = game::WriteWorldDocument(worlds, copy, error);
		INFO(error);
		CHECK(document.find("WaterBody") != std::string::npos);
		CHECK(document.find("ParticleEmitter") == std::string::npos);
		CHECK(document.find("WaterSpray") == std::string::npos);
	}

	// They take the colour of the foam, and are made once.
	drawn.Store.GetMutable<scene::WaterAppearance>(river)->FoamColour = {0.5f, 0.6f, 0.7f};
	drawn.Run(30);
	CHECK(drawn.Emitters() == emitters);
	CHECK(
		drawn.Store.Get<effects::ParticleEmitter>(emitters[0])->Colour.Keypoints[0].Value ==
		core::Color3{0.5f, 0.6f, 0.7f}
	);

	// Zero switches it off: what is in the air stays until it is over.
	drawn.Store.GetMutable<scene::WaterAppearance>(river)->Spray = 0.0f;
	drawn.Run(90);
	CHECK(drawn.Bursts() == 0);

	// A saved world brings its emitters, which a machine that loads it does not keep.
	drawn.Store.GetMutable<scene::WaterAppearance>(river)->Spray = 1.0f;
	core::ByteWriter saved;
	drawn.Store.Save(saved);
	Falls loaded(true);
	core::ByteReader reader(saved.Bytes());
	REQUIRE(loaded.Store.Load(reader));
	effects::InstallParticles(loaded.Store, 1u << 16);
	loaded.Run(90);
	CHECK(loaded.Emitters().size() == 3);

	// The water takes them along when it goes.
	drawn.Run(30);
	CHECK(drawn.Emitters() == emitters);
	drawn.Store.DestroyInstance(river);
	drawn.Run(2);
	CHECK(drawn.Emitters().empty());

	// A server has the same river and looks at none of it.
	Falls server(false);
	(void)server.Fall();
	const size_t entities = server.Store.EntityCount();
	server.Run(90);
	CHECK(server.Emitters().empty());
	CHECK(server.Store.EntityCount() == entities);
	CHECK(server.Store.Resource<effects::ParticleSystem>() == nullptr);
	CHECK(game::WaterSpraySources(server.Store) == 0);
}

TEST_CASE("a fall under trees has darker spray than one in the open", "[game][water][spray]") {
	Falls world(true);
	const ecs::Entity river = world.Fall();
	world.Store.GetMutable<scene::WaterAppearance>(river)->FoamColour = {0.8f, 0.8f, 0.8f};
	const auto brightest = [&] {
		float light = 0.0f;
		for (const effects::ParticleBirths &burst : world.Store.Resource<effects::ParticleSystem>()->Births)
			light = std::max(
				light, world.Store.Get<effects::ParticleEmitter>(burst.Emitter)->Colour.Keypoints[0].Value.G
			);
		return light;
	};
	// The brightest of what is thrown over some bursts.
	const auto thrown = [&] {
		float light = 0.0f;
		for (int tick = 0; tick < 30; tick++) {
			world.Run(1);
			light = std::max(light, brightest());
		}
		return light;
	};
	world.Run(60);
	CHECK(thrown() == 0.8f);

	// A birch wood on flat ground.
	scene::Terrain &ground = scene::TerrainOf(world.Store);
	ground.Generator = core::Name("Flat");
	ground.ViewDistance = 100.0f;
	ground.Enabled = true;
	vegetation::VegetationLayer wood;
	wood.Species = "Birch";
	wood.Density = 4.0f;
	wood.ViewDistance = 64.0f;
	wood.FarDistance = 0.0f;
	wood.TemperatureVariation = wood.MoistureVariation = 0.0f;
	const ecs::Entity layer = world.Store.CreateInstance(vegetation::VegetationLayerClass(), "Wood");
	world.Store.Set(layer, wood);
	world.Store.SetParent(layer, world.Workspace);
	const auto trees = [&] {
		return vegetation::StandingPlantsNear(world.Store, {1.0f, 0.0f, 0.0f}, 12.0f, ecs::NULL_ENTITY, false)
			.size();
	};
	for (int tick = 0; tick < 4000 && trees() < 6; tick++) {
		world.Run(1);
		vegetation::StreamVegetation(
			world.Store,
			vegetation::VegetationRole::Presented,
			{.Chunks = 400, .Individuals = 64, .Plants = 1u << 24}
		);
		std::this_thread::sleep_for(std::chrono::microseconds(200));
	}
	REQUIRE(trees() >= 6);
	// It is looked at again after some seconds.
	world.Run(150);
	const float shaded = thrown();
	CHECK(shaded > 0.0f);
	CHECK(shaded < 0.4f);
	CHECK(world.Emitters().size() == 6);
}

TEST_CASE("the spray of a fall loses the sun behind a wall and at night", "[game][water][spray]") {
	Falls world(true);
	const ecs::Entity river = world.Fall();
	world.Store.GetMutable<scene::WaterAppearance>(river)->FoamColour = {0.8f, 0.8f, 0.8f};
	// The brightest of what is thrown in the next half second.
	const auto thrown = [&] {
		float light = 0.0f;
		for (int tick = 0; tick < 30; tick++) {
			world.Run(1);
			for (const effects::ParticleBirths &burst :
				 world.Store.Resource<effects::ParticleSystem>()->Births)
				light = std::max(
					light,
					world.Store.Get<effects::ParticleEmitter>(burst.Emitter)->Colour.Keypoints[0].Value.G
				);
		}
		return light;
	};
	world.Run(60);
	const Vector3 toSun = scene::LightingOf(world.Store).Direction * -1.0f;
	REQUIRE(toSun.Y > 0.2f);
	CHECK(thrown() == 0.8f);

	// A wall across the way to the sun, clear of the water.
	scene::PartDesc desc;
	const Vector3 middle = Vector3{2.0f, 1.0f, 0.0f} + toSun * 40.0f;
	desc.Frame = core::CFrame::LookAt(middle, middle + toSun);
	desc.Size = {40.0f, 40.0f, 2.0f};
	const ecs::Entity wall = scene::MakePart(world.Store, desc);
	world.Store.SetParent(wall, world.Workspace);
	world.Run(180);
	const float hidden = thrown();
	CHECK(hidden > 0.02f);
	CHECK(hidden < 0.6f);

	world.Store.DestroyInstance(wall);
	world.Run(180);
	CHECK(thrown() == 0.8f);
}

TEST_CASE("each wave that runs into a rock throws spray up its face", "[game][water][spray]") {
	Falls world(true);
	const ecs::Entity rock = scene::MakePart(
		world.Store, {.Frame = core::CFrame{Vector3{0.0f, -2.0f, 0.0f}}, .Size = {20.0f, 12.0f, 20.0f}}
	);
	world.Store.SetParent(rock, world.Workspace);
	const ecs::Entity sea = world.Store.CreateInstance(scene::WaterBodyClass(), "Sea");
	world.Store.SetParent(sea, world.Workspace);
	auto *body = world.Store.GetMutable<scene::WaterBody>(sea);
	body->Shape = scene::WaterShape::Ocean;
	body->Size = {96.0f, 8.0f, 80.0f};
	body->ShoreWaves = true;
	world.Store.GetMutable<scene::WaterCells>(sea)->CellSize = 1.0f;
	auto *waves = world.Store.GetMutable<scene::WaterWaves>(sea);
	waves->Height = 1.5f;
	waves->Length = 24.0f;

	// Until the shore is found and looked through, then ten seconds of waves.
	world.Run(300);
	size_t ticks = 0;
	int bursts = 0;
	float slowest = 100.0f, fastest = 0.0f;
	for (int tick = 0; tick < 600; tick++) {
		world.Run(1);
		int fresh = 0;
		for (const effects::ParticleBirths &burst : world.Store.Resource<effects::ParticleSystem>()->Births) {
			// Those of this tick are a tick old.
			if (burst.Age > 1.5f * static_cast<float>(TICK)) continue;
			fresh++;
			const Vector3 &at = burst.Start.Position;
			// On the line of the water round the rock, and up.
			CHECK(std::fabs(std::max(std::fabs(at.X), std::fabs(at.Z)) - 10.0f) < 2.0f);
			CHECK(std::fabs(at.Y) < 0.01f);
			CHECK(burst.Start.Velocity.Y > 0.0f);
			slowest = std::min(slowest, burst.Start.Velocity.Y);
			fastest = std::max(fastest, burst.Start.Velocity.Y);
		}
		bursts += fresh;
		ticks += fresh > 0 ? 1 : 0;
	}
	INFO(bursts << " bursts in " << ticks << " ticks");
	CHECK(world.Emitters().size() == 3);
	CHECK(bursts > 20);
	// Some drops climb the face and some hardly leave the water.
	CHECK(fastest > 4.0f);
	CHECK(slowest < 1.0f);
	// Now and then, and not all the time as a fall does.
	CHECK(ticks < 300);
	CHECK(world.Bursts() < 300);
}

TEST_CASE("many falls at once share one limit, and the nearest go first", "[game][water][spray]") {
	Falls world(true);
	// Room for the reserve of every river, as the pool of a client has.
	effects::InstallParticles(world.Store, 1u << 18);
	world.Store.ResourceMutable<effects::ParticleSystem>()->DeviceStepped = true;
	// As many strong falls as a view has sources, in rows that go away from the camera.
	std::vector<ecs::Entity> rivers;
	for (int fall = 0; fall < 32; fall++) {
		const float x = 12.0f - 13.0f * static_cast<float>(fall / 4);
		const float z = 14.0f - 12.0f * static_cast<float>(fall % 4);
		rivers.push_back(world.River(
			{{x - 6.0f, 8.1f, z}, {x, 8.0f, z}, {x + 1.0f, 0.0f, z}, {x + 6.0f, -0.1f, z}}, {6.0f, 2.0f, 4.0f}
		));
	}
	struct Thrown {
		double Until = 0.0;
		uint32_t Count = 0;
	};
	std::vector<Thrown> alive;
	uint32_t most = 0;
	// Of the four next to the camera, and of the four in the sixth row.
	uint32_t near = 0, far = 0;
	for (int tick = 0; tick < 300; tick++) {
		world.Run(1);
		const double now = tick * TICK;
		std::erase_if(alive, [&](const Thrown &thrown) { return thrown.Until <= now; });
		for (const effects::ParticleBirths &burst : world.Store.Resource<effects::ParticleSystem>()->Births) {
			if (burst.Age > 1.5f * static_cast<float>(TICK)) continue;
			const auto *look = world.Store.Get<effects::ParticleEmitter>(burst.Emitter);
			alive.push_back({now + look->Lifetime.Maximum, burst.Count});
			const float x = burst.Start.Position.X;
			if (x > 6.5f)
				near += burst.Count;
			else if (x < -46.0f && x > -58.0f)
				far += burst.Count;
		}
		uint32_t count = 0;
		for (const Thrown &thrown : alive)
			count += thrown.Count;
		most = std::max(most, count);
	}
	INFO(
		game::WaterSpraySources(world.Store) << " sources, " << most << " particles, " << near
											 << " of the first row and " << far << " of the sixth"
	);
	CHECK(game::WaterSpraySources(world.Store) > 20);
	// Full, so that the limit is what held it, and never over.
	CHECK(most > 7000);
	CHECK(most <= 8192);
	CHECK(near * 4 > far * 5);
}

TEST_CASE("a calm pond and a slow river have no emitters", "[game][water][spray]") {
	Falls world(true);
	const ecs::Entity pond = world.Store.CreateInstance(scene::WaterBodyClass(), "Pond");
	world.Store.SetParent(pond, world.Workspace);
	world.Store.GetMutable<scene::WaterBody>(pond)->Size = {20.0f, 4.0f, 20.0f};
	(void)world.River({{-40.0f, 0.2f, 30.0f}, {0.0f, 0.1f, 30.0f}, {60.0f, 0.0f, 30.0f}}, {8.0f, 1.5f, 0.3f});
	world.Run(120);
	CHECK(world.Emitters().empty());
	CHECK(world.Store.Resource<effects::ParticleSystem>()->Blocks.empty());
	CHECK(world.Bursts() == 0);
}

TEST_CASE("an edited world shows its falls while its clock stands", "[game][water][spray]") {
	Falls world(true);
	const ecs::Entity river = world.Fall();
	const scene::Camera lens;
	game::SprayView view{
		core::CFrame::LookAt(Vector3{20.0f, 6.0f, 30.0f}, Vector3{0.0f, 0.0f, 0.0f}), lens, 1.7f, true
	};
	// A second panel that looks the other way takes nothing from the first.
	game::SprayView other = view;
	other.Place = core::CFrame::LookAt(Vector3{20.0f, 6.0f, 30.0f}, Vector3{40.0f, 6.0f, 60.0f});
	size_t bursts = 0;
	for (int frame = 0; frame < 30; frame++) {
		game::StepWaterSpray(world.Store, view, static_cast<float>(TICK));
		game::StepWaterSpray(world.Store, other, static_cast<float>(TICK));
		(void)effects::RefreshEmitters(world.Store);
		bursts = std::max(bursts, world.Bursts());
	}
	CHECK(world.Emitters().size() == 3);
	CHECK(bursts > 2);

	// An edit is seen at once: the fall is levelled.
	world.Store.EachChild(river, [&](ecs::Entity point) {
		auto *place = world.Store.GetMutable<scene::Transform>(point);
		place->Frame.Position.Y = 0.0f;
	});
	world.Store.ResourceMutable<effects::ParticleSystem>()->Births.clear();
	for (int frame = 0; frame < 30; frame++)
		game::StepWaterSpray(world.Store, view, static_cast<float>(TICK));
	CHECK(world.Bursts() == 0);
}
