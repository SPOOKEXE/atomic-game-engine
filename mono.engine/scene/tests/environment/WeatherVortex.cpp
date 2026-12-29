#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Volume.hpp>
#include <engine/scene/environment/GpuParticleField.hpp>
#include <engine/scene/environment/WeatherClock.hpp>
#include <engine/scene/environment/WeatherCompute.hpp>
#include <engine/scene/environment/WeatherVortex.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

TEST_SUITE_ID("engine.scene.weathervortex")

using namespace engine;
using Catch::Approx;

TEST_CASE("a vortex publishes the reference wind, damage, pressure and lifecycle", "[scene][weather]") {
	// Values of the reference tornado model twelve and a half seconds in, foot at the origin.
	scene::WeatherVortex vortex;
	vortex.OriginSeconds = 12.5f;
	const auto field = scene::PrepareVortex(vortex, 12.5);
	struct Fixture {
		core::Vector3 Position;
		core::Vector3 Wind;
		float Damage;
	};
	for (const Fixture &fixture : {
			 Fixture{{34, 5, 0}, {-12.424633f, 19.002569f, 64.446610f}, 0.533769f},
			 Fixture{{90, 20, -30}, {7.729156f, -9.602772f, 43.107094f}, 0.202896f},
			 Fixture{{0, 100, 0}, {4.602900f, -4.237411f, -0.321400f}, 0.060480f},
		 }) {
		const auto sample = scene::SampleVortex(field, fixture.Position);
		INFO(fixture.Position.X << ' ' << fixture.Position.Y << ' ' << fixture.Position.Z);
		CHECK((sample.WindMetresPerSecond - fixture.Wind).Magnitude() < 0.002f);
		CHECK(sample.DamagePotential == Approx(fixture.Damage).margin(1e-4));
	}
	for (const auto [seconds, energy] : {
			 std::pair{0.0, 0.12f},
			 {8.1, 0.435f},
			 {16.2, 0.75f},
			 {45.0, 0.912868857f},
			 {61.2, 0.75f},
			 {90.0, 0.12f},
		 })
		CHECK(scene::VortexLifecycle(seconds, 90) == Approx(energy).margin(1e-4));
	CHECK(scene::VortexLifecycle(45, 0) == 1);

	// The deficit is deepest at the centre, the funnel condenses inside the wall, dust hugs the
	// ground, and all of it ends with the influence.
	const auto centre = scene::SampleVortex(field, {0, 60, 0});
	const auto funnel = scene::SampleVortex(field, {40, 60, 0});
	const auto skirt = scene::SampleVortex(field, {34, 2, 0});
	const auto far = scene::SampleVortex(field, {20000, 60, 0});
	const auto over = scene::SampleVortex(field, {40, 500, 0});
	CHECK(centre.PressureDeficitHectopascals == Approx(0.72f * 72).epsilon(0.01));
	CHECK(funnel.PressureDeficitHectopascals < centre.PressureDeficitHectopascals);
	CHECK(funnel.Condensation > 0.2f);
	CHECK(skirt.Debris > 0.4f);
	CHECK(funnel.Debris < 0.1f * skirt.Debris);
	CHECK(far.Influence < 0.001f);
	CHECK(far.Condensation == 0);
	CHECK(over.Influence == 0);
	CHECK(over.PressureDeficitHectopascals == 0);

	// The other rotation mirrors the swirl, and the foot travels.
	vortex.CounterClockwise = false;
	vortex.TurbulenceMetresPerSecond = 0;
	const auto clockwise = scene::SampleVortex(scene::PrepareVortex(vortex, 12.5), {34, 30, 0});
	vortex.CounterClockwise = true;
	const auto counter = scene::SampleVortex(scene::PrepareVortex(vortex, 12.5), {34, 30, 0});
	const float drift = vortex.TranslationMetresPerSecond.Z;
	CHECK(
		counter.WindMetresPerSecond.Z - drift ==
		Approx(-(clockwise.WindMetresPerSecond.Z - drift)).margin(0.5)
	);
	CHECK(scene::PrepareVortex(vortex, 22.5).CentreMetres == core::Vector3{40, 0, 15});
}

TEST_CASE(
	"a funnel comes down out of its cloud as the storm grows and snakes as it goes", "[scene][weather]"
) {
	scene::WeatherVortex vortex;
	vortex.CloudBaseMetres = 300;
	vortex.TopHeightMetres = 380;
	vortex.TranslationMetresPerSecond = {};
	vortex.UpperWindMetresPerSecond = {};
	const auto at = [&](float energy, core::Vector3 position) {
		vortex.Energy = energy;
		return scene::SampleVortex(scene::PrepareVortex(vortex, 5), position);
	};
	// The lowest cloud in the middle of the column, in metres.
	const auto tip = [&](float energy) {
		for (float height = 0; height < 300; height += 2)
			if (at(energy, {0, height, 0}).Condensation > 0.1f) return height;
		return 300.0f;
	};
	float before = 300;
	for (const float energy : {0.1f, 0.2f, 0.3f, 0.4f}) {
		CHECK(tip(energy) < before);
		CHECK(tip(energy) > 20);
		before = tip(energy);
	}
	CHECK(tip(0.8f) == 0);
	// The wind picks dust up before the tip gets there, and the funnel is a cone.
	CHECK(at(0.3f, {34, 2, 0}).Debris > 0.2f);
	CHECK(at(0.3f, {0, 60, 0}).Condensation < 0.001f);
	const auto width = [&](float height) {
		float radius = 0;
		while (radius < 200 && at(0.8f, {radius, height, 0}).Condensation > 0.1f)
			radius += 1;
		return radius;
	};
	CHECK(width(280) > width(200));
	CHECK(width(200) > width(60));

	// Without a flare it is a pipe, and dust may go up all round it.
	vortex.FunnelFlare = 0;
	CHECK(width(180) < 1.2f * width(60));
	vortex.FunnelFlare = 1;
	const float low = at(0.8f, {34, 90, 0}).Debris;
	vortex.DebrisHeightMetres = 120;
	CHECK(at(0.8f, {34, 90, 0}).Debris > 5 * low);
	vortex.DebrisHeightMetres = 0;

	// Small whirls reach the ground from a funnel that does not, somewhere round the foot.
	const auto lowest = [&] {
		float most = 0;
		for (int step = 0; step < 720; step++) {
			const float angle = float(step) * 0.00872665f;
			most =
				std::max(most, at(0.35f, {std::cos(angle) * 30.6f, 6, std::sin(angle) * 30.6f}).Condensation);
		}
		return most;
	};
	CHECK(lowest() == 0);
	vortex.SuctionVortices = 4;
	vortex.SuctionStrength = 1;
	CHECK(lowest() > 0.1f);

	// The column leans and snakes between a foot that stays and a top that stays over its place.
	vortex.LeanMetres = {80, 5, 0};
	vortex.SwayMetres = 25;
	const auto bent = scene::PrepareVortex(vortex, 5);
	CHECK(scene::VortexCentreline(bent, 0) == core::Vector3{});
	CHECK((scene::VortexCentreline(bent, 380) - core::Vector3{80, 0, 0}).Magnitude() < 0.001f);
	CHECK(
		(scene::VortexCentreline(bent, 190) - scene::VortexCentreline(scene::PrepareVortex(vortex, 6.5), 190))
			.Magnitude() > 5
	);
	const auto middle = scene::VortexCentreline(bent, 100);
	CHECK(
		scene::SampleVortex(bent, middle + core::Vector3{0, 100, 0}).PressureDeficitHectopascals ==
		Approx(bent.PressureDeficit).epsilon(0.02)
	);
}

TEST_CASE("authored vortex controls stay usable whatever they are set to", "[scene][weather]") {
	constexpr float NOT_A_NUMBER = std::numeric_limits<float>::quiet_NaN();
	scene::WeatherVortex broken;
	broken.Energy = NOT_A_NUMBER;
	broken.CoreRadiusMetres = -5;
	broken.InfluenceRadiusMetres = 0;
	broken.TopHeightMetres = 0;
	broken.Tightness = 1000;
	broken.TangentialMetresPerSecond = NOT_A_NUMBER;
	broken.UpperWindMetresPerSecond = {};
	broken.OriginMetres = {NOT_A_NUMBER, 0, 0};
	broken.CloudBaseMetres = NOT_A_NUMBER;
	broken.LeanMetres = {NOT_A_NUMBER, 0, 40};
	broken.SwayMetres = -3;
	broken.FunnelFlare = 7;
	broken.SuctionVortices = 99;
	const auto held = scene::ClampedWeatherVortex(broken);
	CHECK(held.Energy == scene::WeatherVortex{}.Energy);
	CHECK(held.SuctionVortices == scene::MAX_SUCTION_VORTICES);
	CHECK(held.InfluenceRadiusMetres > held.CoreRadiusMetres);
	CHECK(scene::ClampedWeatherVortex(held) == held);
	const auto field = scene::PrepareVortex(broken, 1.0e7);
	for (const core::Vector3 position : {core::Vector3{}, {1, 0, 0}, {0, -50, 0}, {3000, 9000, -3000}}) {
		const auto sample = scene::SampleVortex(field, position);
		CHECK(std::isfinite(sample.WindMetresPerSecond.Magnitude()));
		for (const float share :
			 {sample.Condensation, sample.Debris, sample.DamagePotential, sample.Influence}) {
			CHECK(share >= 0);
			CHECK(share <= 1);
		}
	}
}

TEST_CASE(
	"a vortex belongs to its layer's clock and shapes the volumes sourced from it", "[scene][weather]"
) {
	scene::RegisterSceneClasses();
	ecs::Store store("scene.vortex");
	const auto layer =
		store.CreateInstance(ecs::Classes::Find(core::Name("WeatherCompute")), "WeatherCompute");
	const auto tornado =
		store.CreateInstance(ecs::Classes::Find(core::Name("WeatherVortex")), "WeatherVortex");
	store.SetParent(tornado, layer);
	auto vortex = *store.Get<scene::WeatherVortex>(tornado);
	vortex.OriginMetres = {100, 0, 50};
	vortex.TranslationMetresPerSecond = {10, 0, 0};
	store.Set(tornado, vortex);
	scene::WeatherClock clock;
	clock.ElapsedSeconds = 3;
	clock.Fraction = 0.5;
	clock.TickRate = 2;
	store.Set(layer, clock);

	CHECK(scene::WeatherLayerOf(store, tornado) == layer);
	CHECK(scene::WeatherLayerOf(store, layer) == layer);
	const auto field = scene::VortexFieldOf(store, tornado);
	REQUIRE(field);
	CHECK(field->CentreMetres.X == Approx(132.5f));
	std::array<scene::VortexField, scene::MAX_WEATHER_VORTICES> fields;
	CHECK(scene::CollectVortices(store, layer, 0, fields) == 1);
	CHECK(fields[0].CentreMetres.X == Approx(100));

	const auto funnel = store.CreateInstance(ecs::Classes::Find(core::Name("FogVolume")), "Volume");
	store.Set(funnel, scene::Transform{core::CFrame{core::Vector3{0, 180, 0}}});
	store.Set(funnel, scene::VolumeSource{tornado, 2.0f, scene::VolumeChannel::Condensate});
	const float density = store.Get<scene::Volume>(funnel)->Density;
	std::array<scene::VolumeState, 2> resolved;
	REQUIRE(scene::ResolveVolumes(store, resolved) == 1);
	CHECK(resolved[0].Frame.Position.X == Approx(132.5f));
	CHECK(resolved[0].Frame.Position.Y == Approx(180));
	CHECK(resolved[0].Density == Approx(density * 2));
	REQUIRE(resolved[0].Vortex);
	CHECK_FALSE(resolved[0].VortexDebris);

	// Its particles start round the column in three groups, thinner debris making fewer of the last.
	const auto samples = scene::VortexParticleSamples(*field, 7);
	const auto count = [](const auto &all, uint32_t group) {
		return std::ranges::count(all, group, &scene::GpuParticleSpawnSample::Layer);
	};
	CHECK(samples == scene::VortexParticleSamples(*field, 7));
	CHECK(samples.size() == scene::MAX_GPU_PARTICLE_SPAWN_SAMPLES);
	CHECK(count(samples, 1) == ptrdiff_t(samples.size() / 4));
	CHECK(count(samples, 2) > 0);
	auto clean = *field;
	clean.DebrisDensity = 0;
	CHECK(count(scene::VortexParticleSamples(clean, 7), 2) == 0);
	scene::GpuParticleField population;
	population.SpawnSamples = samples;
	CHECK(scene::ValidGpuParticleField(population));

	// Without its vortex the volume is not drawn at all, rather than as a solid box.
	vortex.Enabled = false;
	store.Set(tornado, vortex);
	CHECK_FALSE(scene::VortexFieldOf(store, tornado));
	CHECK(scene::CollectVortices(store, layer, 0, fields) == 0);
	CHECK(scene::ResolveVolumes(store, resolved) == 0);
}
