#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/PhysicalParticles.hpp>
#include <engine/game/WeatherGround.hpp>
#include <engine/physics/Broadphase.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/environment/PhysicalParticleField.hpp>
#include <engine/scene/environment/WaterBody.hpp>
#include <engine/scene/environment/WeatherCompute.hpp>
#include <engine/scene/environment/WeatherVortex.hpp>
#include <engine/scene/planets/Planets.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/weather/Clock.hpp>
#include <engine/weather/Runtime.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>

TEST_SUITE_ID("engine.game.physicalparticles")
TEST_DEPENDS("engine.weather.runtime")

using namespace engine;
using Catch::Approx;

namespace {
	void Register() {
		scene::RegisterSceneClasses();
		weather::RegisterWeatherRuntimeComponents();
		physics::RegisterPhysicsComponents();
	}

	// An anchored slab whose top face is at y = 1.
	void Ground(ecs::Store &store) {
		const auto ground = store.Create();
		store.Set(ground, scene::Transform{core::CFrame({0, 0, 0})});
		scene::Collider collider;
		collider.Extent = {200, 1, 200};
		store.Set(ground, collider);
	}

	ecs::Entity Field(ecs::Store &store, scene::ParticleResponse response) {
		const auto field = store.Create("Hail");
		store.Set(field, scene::Transform{core::CFrame({0, 20, 0})});
		scene::PhysicalParticleField settings;
		settings.HalfExtent = {10, 10, 10};
		settings.Rate = 60;
		settings.Lifetime = 4;
		settings.Restitution = 0.2f;
		settings.MaxEventsPerStep = 256;
		settings.Response = response;
		store.Set(field, settings);
		return field;
	}

	const std::vector<scene::PhysicalParticle> &Particles(const ecs::Store &store) {
		static const std::vector<scene::PhysicalParticle> none;
		const auto *world = store.Resource<scene::PhysicalParticleWorld>();
		return world && !world->Records.empty() ? world->Records.front().Particles : none;
	}

	bool Same(const std::vector<scene::PhysicalParticle> &a, const std::vector<scene::PhysicalParticle> &b) {
		if (a.size() != b.size()) return false;
		for (size_t index = 0; index < a.size(); ++index) {
			if (a[index].Id != b[index].Id || a[index].Position != b[index].Position ||
				a[index].Velocity != b[index].Velocity || a[index].Resting != b[index].Resting)
				return false;
		}
		return true;
	}

	struct World {
		ecs::Store Store;
		ecs::Scheduler Scheduler;
		ecs::Entity Hail;

		World(const char *name, scene::ParticleResponse response) : Store(name) {
			physics::PreparePhysicsWorld(Store);
			Ground(Store);
			physics::SyncBroadphase(Store);
			Hail = Field(Store, response);
			game::RegisterPhysicalParticleSystem(Scheduler);
		}

		void Run(int ticks) {
			for (int tick = 0; tick < ticks; ++tick)
				Scheduler.Tick(Store, 1.0f / 60.0f);
		}
	};
}

TEST_CASE("physical particles land on anchored parts and report each hit", "[game][particles]") {
	Register();
	World world("particles.bounce", scene::ParticleResponse::Bounce);
	world.Run(220);

	const auto *log = world.Store.Resource<scene::ParticleCollisionLog>();
	REQUIRE(log);
	REQUIRE_FALSE(log->Records.empty());
	for (const auto &hit : log->Records) {
		CHECK(hit.Field == world.Hail);
		CHECK(hit.Position.Y == Approx(1.0f).margin(0.01f));
		CHECK(hit.Normal.Y == Approx(1.0f));
		CHECK(hit.Velocity.Y < 0.0f);
	}
	// Nothing falls through the slab, and something has bounced and rolled to rest on it.
	bool resting = false;
	for (const auto &particle : Particles(world.Store)) {
		CHECK(particle.Position[1] >= 65536);
		resting = resting || particle.Resting;
	}
	CHECK(resting);

	std::vector<scene::DrawInstance> rows;
	scene::AppendPhysicalParticleRows(world.Store, rows);
	CHECK(rows.size() == Particles(world.Store).size());
}

TEST_CASE("physical particle responses stick or remove at the hit", "[game][particles]") {
	Register();
	World stick("particles.stick", scene::ParticleResponse::Stick);
	stick.Run(120);
	size_t resting = 0;
	for (const auto &particle : Particles(stick.Store))
		if (particle.Resting) {
			++resting;
			CHECK(particle.Velocity == std::array<int64_t, 3>{});
		}
	CHECK(resting > 0);

	World die("particles.die", scene::ParticleResponse::Die);
	die.Run(120);
	REQUIRE(die.Store.Resource<scene::ParticleCollisionLog>());
	for (const auto &particle : Particles(die.Store)) {
		CHECK_FALSE(particle.Resting);
		CHECK(particle.Position[1] > 65536);
	}
}

TEST_CASE("physical particles die on water or float along it", "[game][particles][water]") {
	Register();
	// Its surface is at y = 6 and its bed is the slab.
	const auto pour = [](World &world) {
		const auto lake = world.Store.Create("Lake");
		world.Store.Set(lake, scene::Transform{core::CFrame({0, 6, 0})});
		scene::WaterBody body;
		body.Size = {400, 5, 400};
		body.Flow = {2, 0, 0};
		world.Store.Set(lake, body);
		world.Store.Set(lake, scene::WaterWaves{});
		return lake;
	};
	World die("particles.water.die", scene::ParticleResponse::Die);
	const auto pond = pour(die);
	die.Run(120);
	const auto *log = die.Store.Resource<scene::ParticleCollisionLog>();
	REQUIRE(log);
	REQUIRE_FALSE(log->Records.empty());
	for (const auto &hit : log->Records) {
		CHECK(hit.Hit == pond);
		CHECK(hit.Position.Y == Approx(6.0f).margin(0.01f));
	}
	for (const auto &particle : Particles(die.Store))
		CHECK(particle.Position[1] > 6 * 65536);

	World floats("particles.water.float", scene::ParticleResponse::Bounce);
	World twin("particles.water.twin", scene::ParticleResponse::Bounce);
	(void)pour(floats);
	(void)pour(twin);
	floats.Run(210);
	twin.Run(210);
	CHECK(Same(Particles(floats.Store), Particles(twin.Store)));
	size_t carried = 0;
	for (const auto &particle : Particles(floats.Store)) {
		// They plunge in from 14 metres up, and none sinks to the bed.
		CHECK(particle.Position[1] > 3 * 65536);
		// Older ones have settled into the current at the surface.
		if (particle.Age < 200) continue;
		++carried;
		CHECK(particle.Position[1] == Approx(6 * 65536).margin(65536 / 4));
		CHECK(particle.Velocity[0] == Approx(2 * 65536).margin(65536 / 4));
	}
	CHECK(carried > 0);
}

TEST_CASE(
	"physical particles float up in the sea of a planet on every side of it",
	"[game][particles][water][planets]"
) {
	Register();
	constexpr float RADIUS = 60'000.0f;
	const float slant = std::sqrt(1.0f / 3.0f);
	for (const core::Vector3 up :
		 {core::Vector3{0, 1, 0}, {0, -1, 0}, {1, 0, 0}, {0, 0, -1}, {-slant, -slant, slant}}) {
		INFO("up " << up.X << " " << up.Y << " " << up.Z);
		ecs::Store store("particles.water.round");
		(void)scene::InstallServices(store);
		physics::PreparePhysicsWorld(store);
		// The zero of the world lies on the sea, so heights are small numbers.
		scene::TerrainPlanet row;
		row.Radius = RADIUS;
		row.Position = up * -RADIUS;
		const ecs::Entity planet = store.CreateInstance(ecs::Classes::Find(core::Name("TerrainPlanet")));
		store.Set(planet, row);
		store.SetParent(planet, scene::TerrainInstanceOf(store));
		const ecs::Entity field = Field(store, scene::ParticleResponse::Bounce);
		store.Set(field, scene::Transform{core::CFrame(up * 20.0f)});
		auto *falls = store.GetMutable<scene::PhysicalParticleField>(field);
		falls->Velocity = up * -14.0f;
		falls->Acceleration = up * -9.81f;
		ecs::Scheduler scheduler;
		game::RegisterPhysicalParticleSystem(scheduler);
		for (int tick = 0; tick < 230; ++tick)
			scheduler.Tick(store, 1.0f / 60.0f);

		size_t afloat = 0;
		for (const auto &particle : Particles(store)) {
			const core::Vector3 place{
				float(particle.Position[0]) / 65536.0f,
				float(particle.Position[1]) / 65536.0f,
				float(particle.Position[2]) / 65536.0f
			};
			const float over = (place + up * RADIUS).Magnitude() - RADIUS;
			CHECK(over > -4.0f);
			if (particle.Age < 200) continue;
			++afloat;
			CHECK(over == Approx(0.0f).margin(0.3f));
		}
		CHECK(afloat > 0);
	}
}

TEST_CASE("two worlds stepping one field hold the same particles", "[game][particles]") {
	Register();
	World first("particles.first", scene::ParticleResponse::Bounce);
	World second("particles.second", scene::ParticleResponse::Bounce);
	first.Run(150);
	second.Run(150);
	REQUIRE_FALSE(Particles(first.Store).empty());
	CHECK(Same(Particles(first.Store), Particles(second.Store)));
}

TEST_CASE("a destroyed field keeps its particles until the last one is gone", "[game][particles]") {
	Register();
	World world("particles.dying", scene::ParticleResponse::Stick);
	world.Run(120);
	REQUIRE_FALSE(Particles(world.Store).empty());
	world.Store.Destroy(world.Hail);
	world.Run(1);
	const auto *records = world.Store.Resource<scene::PhysicalParticleWorld>();
	REQUIRE(records->Records.size() == 1);
	CHECK(records->Records.front().Dying);
	REQUIRE(world.Store.Resource<scene::ParticleCollisionLog>());
	const uint64_t before = world.Store.Resource<scene::ParticleCollisionLog>()->NextSequence;
	world.Run(60 * 5);
	CHECK(world.Store.Resource<scene::PhysicalParticleWorld>()->Records.empty());
	// No instance is left to listen, so a dying field reports nothing.
	CHECK(world.Store.Resource<scene::ParticleCollisionLog>()->NextSequence == before);
}

TEST_CASE("a late joiner on a weather clock replays to the same particles", "[game][particles][weather]") {
	Register();
	const auto build = [](ecs::Store &store, ecs::Scheduler &scheduler) {
		physics::PreparePhysicsWorld(store);
		Ground(store);
		physics::SyncBroadphase(store);
		const auto storm = store.Create("Storm");
		scene::WeatherCompute controls;
		controls.BaseTemperatureCelsius = -20;
		controls.TemperatureVariationCelsius = 0;
		controls.IceFraction = 1;
		controls.StormIntensity = 1;
		controls.HailIntensity = 1;
		controls.PrecipitationRate = 4;
		controls.LiftMetresPerSecond = 0;
		controls.TurbulenceMetresPerSecond = 0;
		store.Set(storm, controls);
		const auto field = Field(store, scene::ParticleResponse::Bounce);
		store.Set(field, scene::PhysicalParticleSource{storm, 10.0f, scene::ParticleChannel::All});
		weather::RegisterWeatherClockSystem(scheduler);
		game::RegisterWeatherGroundSystem(scheduler);
	};

	ecs::Store early("particles.early");
	ecs::Scheduler earlySystems;
	build(early, earlySystems);
	game::RegisterPhysicalParticleSystem(earlySystems);

	ecs::Store late("particles.late");
	ecs::Scheduler lateSystems;
	build(late, lateSystems);

	for (int tick = 0; tick < 400; ++tick) {
		earlySystems.Tick(early, 0.05f);
		lateSystems.Tick(late, 0.05f);
	}
	game::StepPhysicalParticles(late);

	REQUIRE_FALSE(Particles(early).empty());
	CHECK(Same(Particles(early), Particles(late)));
	// The replay reaches the present only on its last step, so it reports
	// at most that step's hits.
	const auto *lateLog = late.Resource<scene::ParticleCollisionLog>();
	const auto *earlyLog = early.Resource<scene::ParticleCollisionLog>();
	REQUIRE(earlyLog);
	CHECK((lateLog ? lateLog->Records.size() : 0) < earlyLog->Records.size());
}

TEST_CASE(
	"debris round a tornado follows its foot and its wind alike on every machine",
	"[game][particles][weather]"
) {
	Register();
	const auto build = [](ecs::Store &store, ecs::Scheduler &scheduler, float response, float density) {
		physics::PreparePhysicsWorld(store);
		Ground(store);
		physics::SyncBroadphase(store);
		const auto layer = store.CreateInstance(ecs::Classes::Find(core::Name("WeatherCompute")), "Storm");
		const auto tornado = store.CreateInstance(ecs::Classes::Find(core::Name("WeatherVortex")), "Tornado");
		store.SetParent(tornado, layer);
		scene::WeatherVortex vortex;
		vortex.OriginMetres = {-60, 1, 0};
		vortex.TranslationMetresPerSecond = {10, 0, 0};
		vortex.DebrisDensity = density;
		store.Set(tornado, vortex);
		const auto field = Field(store, scene::ParticleResponse::Bounce);
		store.Set(field, scene::Transform{core::CFrame({34, 10, 0})});
		auto settings = *store.Get<scene::PhysicalParticleField>(field);
		settings.Velocity = {};
		settings.HalfExtent = {4, 2, 4};
		store.Set(field, settings);
		store.Set(
			field,
			scene::PhysicalParticleSource{
				.Source = tornado,
				.Scale = 4.0f,
				.Channel = scene::ParticleChannel::Debris,
				.WindResponse = response
			}
		);
		weather::RegisterWeatherClockSystem(scheduler);
		game::RegisterWeatherGroundSystem(scheduler);
	};
	const auto mean = [](const ecs::Store &store, auto member) {
		core::Vector3 sum;
		for (const auto &particle : Particles(store))
			for (size_t axis = 0; axis < 3; ++axis)
				(&sum.X)[axis] += float(double((particle.*member)[axis]) / 65536.0);
		return sum / std::max(float(Particles(store).size()), 1.0f);
	};

	ecs::Store early("particles.tornado.early"), late("particles.tornado.late");
	ecs::Store calm("particles.tornado.calm"), clean("particles.tornado.clean");
	ecs::Scheduler earlySystems, lateSystems, calmSystems, cleanSystems;
	build(early, earlySystems, 2.0f, 0.65f);
	build(late, lateSystems, 2.0f, 0.65f);
	build(calm, calmSystems, 0.0f, 0.65f);
	build(clean, cleanSystems, 2.0f, 0.0f);
	for (auto *scheduler : {&earlySystems, &calmSystems, &cleanSystems})
		game::RegisterPhysicalParticleSystem(*scheduler);
	// Six seconds: the foot crosses from -60 to the middle of the ground.
	for (int tick = 0; tick < 120; ++tick) {
		earlySystems.Tick(early, 0.05f);
		lateSystems.Tick(late, 0.05f);
		calmSystems.Tick(calm, 0.05f);
		cleanSystems.Tick(clean, 0.05f);
	}
	game::StepPhysicalParticles(late);

	REQUIRE_FALSE(Particles(early).empty());
	CHECK(Same(Particles(early), Particles(late)));
	// Debris that ignores the wind falls where the box was when it spawned, at the foot's side.
	REQUIRE_FALSE(Particles(calm).empty());
	const float x = mean(calm, &scene::PhysicalParticle::Position).X;
	CHECK(x > 10);
	CHECK(x < 38);
	// Carried debris swirls: it leaves the line the box travels along.
	const auto drifted =
		mean(early, &scene::PhysicalParticle::Position) - mean(calm, &scene::PhysicalParticle::Position);
	CHECK(core::Vector3{drifted.X, 0, drifted.Z}.Magnitude() > 10);
	// No loose material, no debris.
	CHECK(Particles(clean).empty());
}

namespace {
	// One particle dropped at `at` with `velocity` and no jitter over a slab
	// `ground` placed at `placed`, stepped at 60 Hz. The field spawns it and
	// is then disabled.
	struct Drop {
		ecs::Store Store;
		ecs::Scheduler Scheduler;
		ecs::Entity Hail;

		Drop(
			const char *name,
			core::Vector3 at,
			core::Vector3 velocity,
			const scene::Collider &ground,
			const core::CFrame &placed
		)
			: Store(name) {
			physics::PreparePhysicsWorld(Store);
			const auto slab = Store.Create();
			Store.Set(slab, scene::Transform{placed});
			Store.Set(slab, ground);
			physics::SyncBroadphase(Store);
			Hail = Store.Create("Drop");
			Store.Set(Hail, scene::Transform{core::CFrame(at)});
			scene::PhysicalParticleField settings;
			settings.HalfExtent = {0, 0, 0};
			settings.Velocity = velocity;
			settings.Jitter = 0;
			settings.Rate = 60;
			settings.Lifetime = 30;
			settings.Radius = 0.09f;
			settings.Restitution = 0.3f;
			Store.Set(Hail, settings);
			game::RegisterPhysicalParticleSystem(Scheduler);
			// The first tick only starts the record; the second spawns.
			Scheduler.Tick(Store, 1.0f / 60.0f);
			Scheduler.Tick(Store, 1.0f / 60.0f);
			settings.Enabled = false;
			Store.Set(Hail, settings);
		}

		const scene::PhysicalParticle &One() {
			const auto &all = Particles(Store);
			REQUIRE(all.size() == 1);
			return all.front();
		}

		core::Vector3 Step() {
			Scheduler.Tick(Store, 1.0f / 60.0f);
			const auto &particle = One();
			return {
				static_cast<float>(particle.Position[0]) / 65536.0f,
				static_cast<float>(particle.Position[1]) / 65536.0f,
				static_cast<float>(particle.Position[2]) / 65536.0f,
			};
		}
	};
}

TEST_CASE("a bouncing particle settles on flat ground and stops moving", "[game][particles]") {
	Register();
	scene::Collider slab;
	slab.Extent = {200, 1, 200};
	// Sideways speed, as wind-driven hail lands with.
	Drop drop("particles.settle", {0, 6, 0}, {2.5f, -10, 1}, slab, core::CFrame({0, 0, 0}));
	for (int tick = 0; tick < 4 * 60; ++tick)
		drop.Step();
	float low = 1e9f, high = -1e9f;
	for (int tick = 0; tick < 60; ++tick) {
		const float y = drop.Step().Y;
		low = std::min(low, y);
		high = std::max(high, y);
	}
	CHECK(high - low < 1e-4f);
	CHECK(low == Approx(1.0f + 0.09f).margin(1e-3f));
	CHECK(drop.One().Resting);
}

TEST_CASE("a particle on a slope rolls downhill along the surface", "[game][particles]") {
	Register();
	scene::Collider slab;
	slab.Extent = {200, 1, 40};
	// Tilted 30 degrees about Z: the top face falls toward +X.
	const core::CFrame placed = core::CFrame::FromAxisAngle(core::Vector3::ZAxis, -0.5235988f);
	const core::Vector3 normal = placed.UpVector();
	REQUIRE(normal.X > 0.0f);
	const auto height = [&](core::Vector3 at) { return (at - placed.Position).Dot(normal) - 1.0f; };

	Drop drop("particles.slope", {-20, 30, 0}, {0, -2, 0}, slab, placed);
	core::Vector3 at = drop.Step();
	int ticks = 0;
	while (height(at) > 0.2f && ticks++ < 600)
		at = drop.Step();
	REQUIRE(ticks < 600);
	// Let the landing bounces die out, then it must hug the surface.
	for (int tick = 0; tick < 90; ++tick)
		at = drop.Step();
	float x = at.X;
	for (int tick = 0; tick < 120; ++tick) {
		at = drop.Step();
		CHECK(height(at) == Approx(0.09f).margin(1e-3f));
		CHECK(at.X > x);
		x = at.X;
	}
	CHECK_FALSE(drop.One().Resting);
}

TEST_CASE("live particles move with the world's origin to the bit", "[game][particles][world-origin]") {
	Register();
	World still("particles.still", scene::ParticleResponse::Bounce);
	World moved("particles.moved", scene::ParticleResponse::Bounce);
	for (World *world : {&still, &moved}) {
		world::WorldOrigin origin;
		origin.Step = 16.0f;
		world->Store.SetResource(origin);
		world->Run(100);
	}
	REQUIRE(Same(Particles(still.Store), Particles(moved.Store)));
	REQUIRE(Particles(still.Store).size() > 20);
	REQUIRE(world::ShiftWorldOrigin(moved.Store, {2, 0, -1}));

	// In the air and resting, now and a second on, 32 m over and 16 m back.
	const auto agree = [&] {
		std::vector<scene::PhysicalParticle> back = Particles(moved.Store);
		for (scene::PhysicalParticle &particle : back) {
			particle.Position[0] += int64_t{32} << 16;
			particle.Position[2] -= int64_t{16} << 16;
		}
		return back;
	};
	CHECK(Same(Particles(still.Store), agree()));
	still.Run(60);
	moved.Run(60);
	const auto after = agree();
	const auto &before = Particles(still.Store);
	REQUIRE(after.size() == before.size());
	int64_t apart = 0;
	for (size_t index = 0; index < before.size(); index++) {
		REQUIRE(after[index].Id == before[index].Id);
		for (size_t axis = 0; axis < 3; axis++)
			apart = std::max(apart, std::abs(after[index].Position[axis] - before[index].Position[axis]));
	}
	// Rays against the slab are float, so a landing may round differently.
	CHECK(apart < 65536 / 100);
}
