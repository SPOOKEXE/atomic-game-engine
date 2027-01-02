#include <engine/scene/environment/Atmosphere.hpp>
#include <engine/scene/environment/GpuParticleField.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/weather/Consumers.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <limits>

TEST_SUITE_ID("engine.weather.consumers")

using namespace engine;
using Catch::Approx;

namespace {
	weather::ConsumerSample
	Query(scene::WeatherCompute controls, core::Vector3 position = {}, float ground = 0) {
		const auto compiled = weather::Compile(controls, 18);
		REQUIRE(compiled);
		const auto time = weather::ResolveTime(weather::InitialAnchor(compiled->Definition), 100);
		REQUIRE(time);
		const auto sample = weather::SampleConsumers(*compiled, *time, controls, position, ground);
		REQUIRE(sample);
		return *sample;
	}
}

TEST_CASE("precipitation preserves authored water-equivalent rate through a melting column", "[weather]") {
	scene::WeatherCompute controls;
	controls.PrecipitationRate = 12;
	controls.Coverage = 0;
	controls.IceFraction = 1;
	controls.TemperatureVariationCelsius = 0;
	controls.TemperatureLapseCelsiusPerKilometre = 0;
	controls.BaseTemperatureCelsius = -10;
	const auto cold = Query(controls);
	CHECK(cold.Air.CondensateKilogramsPerCubicMetre == 0);
	CHECK(cold.Precipitation.SnowMillimetresPerHour == Approx(12));
	CHECK(cold.Precipitation.LiquidMillimetresPerHour == 0);
	controls.BaseTemperatureCelsius = 20;
	const auto warm = Query(controls);
	CHECK(warm.Precipitation.MeltingFraction > 0.99f);
	CHECK(warm.Precipitation.LiquidMillimetresPerHour > 11.9f);
	CHECK(
		warm.Precipitation.LiquidMillimetresPerHour + warm.Precipitation.SnowMillimetresPerHour +
			warm.Precipitation.HailMillimetresPerHour ==
		Approx(12)
	);
	CHECK(Query(controls, {0, 3000, 0}).Precipitation.LiquidMillimetresPerHour == 0);
	CHECK(Query(controls, {0, -1, 0}).Precipitation.LiquidMillimetresPerHour == 0);
}

TEST_CASE("terrain-relative fog follows cooled saturation and clear layers stay dry", "[weather]") {
	scene::WeatherCompute controls;
	controls.FogStrength = 1;
	controls.VapourMixingRatio = 0.03f;
	controls.TemperatureVariationCelsius = 0;
	controls.BaseTemperatureCelsius = 4;
	const auto valley = Query(controls, {10, 100, 20}, 100);
	CHECK(valley.FogExtinctionPerMetre > 0);
	CHECK(Query(controls, {10, 164, 20}, 100).FogExtinctionPerMetre == 0);
	CHECK(Query(controls, {10, 100, 20}, 0).FogExtinctionPerMetre == 0);
	controls.BaseTemperatureCelsius = 60;
	CHECK(Query(controls).FogExtinctionPerMetre == 0);
	controls.Enabled = false;
	controls.PrecipitationRate = 20;
	const auto disabled = Query(controls);
	CHECK(disabled.FogExtinctionPerMetre == 0);
	CHECK(disabled.ChargeSeparation == 0);
	CHECK(disabled.Precipitation.LiquidMillimetresPerHour == 0);
}

TEST_CASE("hail requires cold ice and bounded updrafts while lightning retains storm charge", "[weather]") {
	scene::WeatherCompute controls;
	controls.BaseTemperatureCelsius = -20;
	controls.TemperatureVariationCelsius = 0;
	controls.PrecipitationRate = 20;
	controls.IceFraction = 1;
	controls.HailIntensity = 1;
	controls.StormIntensity = 1;
	controls.WindMetresPerSecond.Y = 8;
	controls.LiftMetresPerSecond = 0;
	controls.TurbulenceMetresPerSecond = 0;
	const auto strong = Query(controls);
	CHECK(strong.HailGrowth == Approx(1));
	CHECK(strong.ChargeSeparation == Approx(1));
	CHECK(strong.Precipitation.HailMillimetresPerHour == Approx(20));
	controls.WindMetresPerSecond.Y = 0;
	CHECK(Query(controls).HailGrowth == 0);
	CHECK(Query(controls).ChargeSeparation == 0);
}

TEST_CASE("large hail lands from a warm column that melts out pea hail", "[weather]") {
	// Freezing aloft keeps every stone; more warmth always leaves less, and never grows stones.
	const auto pea = weather::MeltHail(0.02f, 0);
	const auto large = weather::MeltHail(1, 0);
	CHECK(pea.MassFraction == Approx(1));
	CHECK(pea.DiameterMetres == Approx(0.0059f).margin(0.0001f));
	CHECK(large.DiameterMetres == Approx(0.05f).margin(0.0001f));
	float previousPea = 1, previousLarge = 1;
	for (float warmth = 5000; warmth <= 80000; warmth += 5000) {
		const float peaMass = weather::MeltHail(0.02f, warmth).MassFraction;
		const float largeMass = weather::MeltHail(1, warmth).MassFraction;
		CHECK(peaMass <= previousPea);
		CHECK(largeMass < previousLarge);
		CHECK(largeMass > peaMass);
		previousPea = peaMass;
		previousLarge = largeMass;
	}
	CHECK(previousPea == 0);
	CHECK(weather::MeltHail(0.02f, 80000).DiameterMetres == 0);
	CHECK(previousLarge > 0.8f);
	CHECK(weather::MeltHail(0, 0).MassFraction == 0);
	CHECK(weather::HailFallSpeed(0.01f) == Approx(11.45f));
	CHECK(weather::HailFallSpeed(0.04f) == Approx(2 * weather::HailFallSpeed(0.01f)));

	// A summer storm: about 25 C at the ground and freezing near four kilometres.
	scene::WeatherCompute controls;
	controls.BaseHeightMetres = 1000;
	controls.ThicknessMetres = 9000;
	controls.BaseTemperatureCelsius = 25;
	controls.TemperatureVariationCelsius = 0;
	controls.TurbulenceMetresPerSecond = 0;
	controls.PrecipitationRate = 40;
	controls.IceFraction = 1;
	controls.WindMetresPerSecond.Y = 8;
	controls.LiftMetresPerSecond = 0;
	controls.HailIntensity = 0.02f;
	const auto small = Query(controls).Precipitation;
	controls.HailIntensity = 0.8f;
	const auto severe = Query(controls).Precipitation;
	CHECK(small.HailMillimetresPerHour < 0.02f * 40 * 0.1f);
	CHECK(severe.HailMillimetresPerHour > 0.8f * 40 * 0.8f);
	CHECK(severe.HailDiameterMetres > 0.035f);
	CHECK(severe.SnowMillimetresPerHour < 0.01f);
	CHECK(
		severe.LiquidMillimetresPerHour + severe.SnowMillimetresPerHour + severe.HailMillimetresPerHour ==
		Approx(40)
	);
}

TEST_CASE("rain evaporates into dry air and cools it toward the wet bulb", "[weather]") {
	scene::WeatherCompute controls;
	controls.BaseTemperatureCelsius = 30;
	controls.TemperatureVariationCelsius = 0;
	controls.VapourMixingRatio = 0.006f;
	controls.FrontContrast = 0;
	controls.PrecipitationRate = 5;
	const auto unchanged = Query(controls);
	CHECK(unchanged.Precipitation.EvaporatedFraction == 0);
	CHECK(unchanged.Precipitation.LiquidMillimetresPerHour == Approx(5));
	controls.RainEvaporation = 1;
	const auto dry = Query(controls);
	CHECK(dry.Precipitation.EvaporatedFraction > 0.3f);
	CHECK(
		dry.Precipitation.LiquidMillimetresPerHour == Approx(5 * (1 - dry.Precipitation.EvaporatedFraction))
	);
	// The rain thins on the way down: less has gone higher up.
	CHECK(
		Query(controls, {0, 1200, 0}).Precipitation.EvaporatedFraction < dry.Precipitation.EvaporatedFraction
	);
	const float cooling = unchanged.Air.TemperatureCelsius - dry.Air.TemperatureCelsius;
	CHECK(cooling > 3);
	const auto wetBulb = weather::WetBulbTemperature(
		unchanged.Air.TemperatureCelsius,
		unchanged.Air.PressureHectopascals,
		unchanged.Air.VapourKilogramsPerKilogram
	);
	REQUIRE(wetBulb);
	CHECK(dry.Air.TemperatureCelsius > *wetBulb);
	// The vapour gained carries exactly the latent heat the air gave up.
	CHECK(
		(dry.Air.VapourKilogramsPerKilogram - unchanged.Air.VapourKilogramsPerKilogram) * 2.5e6f ==
		Approx(1005 * cooling).epsilon(0.001)
	);
	controls.PrecipitationRate = 80;
	CHECK(Query(controls).Precipitation.EvaporatedFraction < dry.Precipitation.EvaporatedFraction);
	// Saturated air takes no more water.
	const auto saturated = weather::SaturationMixingRatio(20, 1000);
	CHECK(*weather::WetBulbTemperature(20, 1000, *saturated) == Approx(20).margin(0.001));
	// 30 C air at 27 percent humidity has a wet bulb near 17 C.
	CHECK(*weather::WetBulbTemperature(30, 1000, 0.0072f) == Approx(17.2f).margin(0.4));
	CHECK_FALSE(weather::WetBulbTemperature(20, 1000, -1));
}

TEST_CASE(
	"atmosphere precedence and cosmetic occlusion preserve authored and authoritative inputs", "[weather]"
) {
	scene::Atmosphere authored;
	authored.Density = 0.2f;
	authored.Haze = 1;
	authored.Glare = 4;
	authored.Offset = 0.8f;
	weather::ConsumerSample sample;
	sample.Air.VapourKilogramsPerKilogram = 0.03f;
	sample.ChargeSeparation = 0.5f;
	weather::AtmosphereResponse response;
	response.DensityStrength = 1;
	CHECK(weather::ApplyAtmosphereResponse(authored, sample, response).Density == authored.Density);
	response.DensityPrecedence = weather::ResponsePrecedence::Weather;
	response.HazePrecedence = weather::ResponsePrecedence::Weather;
	response.GlarePrecedence = weather::ResponsePrecedence::Weather;
	response.HazeStrength = 0.5f;
	response.GlareSuppression = 1;
	const auto changed = weather::ApplyAtmosphereResponse(authored, sample, response);
	CHECK(changed.Density == 1);
	CHECK(changed.Haze == Approx(3.5f));
	CHECK(changed.Glare == Approx(2));
	CHECK(changed.Colour == authored.Colour);
	CHECK(changed.Decay == authored.Decay);
	CHECK(changed.Offset == authored.Offset);
	weather::PrecipitationSample rain;
	rain.LiquidMillimetresPerHour = 8;
	rain.SpawnSeed = 71;
	CHECK(weather::VisiblePrecipitation(rain, true, 0, 100).LiquidMillimetresPerHour == 0);
	CHECK(weather::VisiblePrecipitation(rain, false, 50, 100).LiquidMillimetresPerHour == 4);
	CHECK(weather::VisiblePrecipitation(rain, false, 100, 100).LiquidMillimetresPerHour == 0);
	CHECK(rain.LiquidMillimetresPerHour == 8);
}

TEST_CASE("consumer boundary refuses malformed coordinates and incompatible revisions", "[weather]") {
	const auto saturation = weather::SaturationMixingRatio(20, 1013.25f);
	REQUIRE(saturation);
	CHECK(*saturation == Approx(0.0147f).margin(0.0002f));
	CHECK_FALSE(weather::SaturationMixingRatio(20, 1));
	CHECK_FALSE(weather::SaturationMixingRatio(100, 1013));
	scene::WeatherCompute controls;
	const auto compiled = weather::Compile(controls);
	REQUIRE(compiled);
	auto time = weather::ResolveTime(weather::InitialAnchor(compiled->Definition), UINT64_MAX);
	REQUIRE(time);
	CHECK_FALSE(
		weather::SampleConsumers(*compiled, *time, controls, {std::numeric_limits<float>::infinity(), 0, 0})
	);
	CHECK_FALSE(
		weather::SampleConsumers(*compiled, *time, controls, {std::numeric_limits<float>::max(), 0, 0})
	);
	++time->Revision;
	CHECK_FALSE(weather::SampleConsumers(*compiled, *time, controls, {}));
}

TEST_CASE("batched consumer columns preserve scalar physical responses over sloped terrain", "[weather]") {
	scene::WeatherCompute controls;
	controls.CellSizeMetres = 32;
	controls.BaseHeightMetres = 700;
	controls.ThicknessMetres = 1600;
	controls.BaseTemperatureCelsius = 7;
	controls.TemperatureVariationCelsius = 8;
	controls.TemperatureLapseCelsiusPerKilometre = 9;
	controls.WindMetresPerSecond = {3, 12, -4};
	controls.TurbulenceMetresPerSecond = 10;
	controls.LiftMetresPerSecond = 4;
	controls.IceFraction = 0.8f;
	controls.StormIntensity = 0.6f;
	controls.HailIntensity = 0.7f;
	controls.PrecipitationRate = 13;
	controls.FogStrength = 1;
	const auto compiled = weather::Compile(controls, 99);
	REQUIRE(compiled);
	for (const uint64_t tick : {uint64_t{0}, uint64_t{71}, UINT64_MAX - 5}) {
		const auto time = weather::ResolveTime(weather::InitialAnchor(compiled->Definition), tick);
		REQUIRE(time);
		for (const core::Vector3 horizontal :
			 {core::Vector3{-1300.5f, 0, 641.75f}, core::Vector3{31.99f, 0, -32.01f}}) {
			const float ground = horizontal.X * -0.01f + horizontal.Z * 0.02f;
			const core::Vector3 position{horizontal.X, ground + 8, horizontal.Z};
			const auto scalar = [&](float altitude) {
				const weather::CellCoordinate coordinate{
					static_cast<int32_t>(
						std::floor(static_cast<double>(position.X) / controls.CellSizeMetres)
					),
					static_cast<int32_t>(std::floor(static_cast<double>(altitude) / controls.CellSizeMetres)),
					static_cast<int32_t>(
						std::floor(static_cast<double>(position.Z) / controls.CellSizeMetres)
					)
				};
				const auto physical = weather::ToPhysical(
					weather::Evaluate(compiled->Definition, *time, coordinate), compiled->Profile, altitude
				);
				REQUIRE(physical);
				return *physical;
			};
			const float sourceHeight = controls.BaseHeightMetres + controls.ThicknessMetres * 0.75f;
			const auto source = scalar(sourceHeight);
			const float length = sourceHeight - position.Y;
			float warmDegreeMetres = 0;
			float maximumIce = source.IceFraction;
			float maximumUpdraft = std::max(0.0f, source.WindMetresPerSecond.Y);
			for (uint32_t index = 0; index < 16; ++index) {
				const float altitude = position.Y + length * ((static_cast<float>(index) + 0.5f) / 16);
				const auto cell = scalar(altitude);
				warmDegreeMetres += std::max(0.0f, cell.TemperatureCelsius) * length / 16;
				maximumIce = std::max(maximumIce, cell.IceFraction);
				maximumUpdraft = std::max(maximumUpdraft, cell.WindMetresPerSecond.Y);
			}
			const float melting = 1 - std::exp(-warmDegreeMetres / 1000);
			const float updraft = std::clamp(maximumUpdraft / 8, 0.0f, 1.0f);
			const auto sample = weather::SampleConsumers(*compiled, *time, controls, position, ground);
			REQUIRE(sample);
			CHECK(
				std::bit_cast<uint32_t>(sample->Precipitation.MeltingFraction) ==
				std::bit_cast<uint32_t>(melting)
			);
			CHECK(
				std::bit_cast<uint32_t>(sample->ChargeSeparation) ==
				std::bit_cast<uint32_t>(controls.StormIntensity * maximumIce * updraft)
			);
			CHECK(
				std::bit_cast<uint32_t>(sample->HailGrowth) ==
				std::bit_cast<uint32_t>(
					controls.HailIntensity * maximumIce * updraft *
					weather::MeltHail(controls.HailIntensity * maximumIce * updraft, warmDegreeMetres)
						.MassFraction
				)
			);
			const auto air = scalar(position.Y);
			const float suspension = 1 - (position.Y - ground) / 64;
			const auto saturation = weather::SaturationMixingRatio(
				air.TemperatureCelsius - 3 * suspension, air.PressureHectopascals
			);
			REQUIRE(saturation);
			const float fog = weather::ExtinctionPerMetre(
								  std::max(0.0f, air.VapourKilogramsPerKilogram - *saturation) * 1.225f
							  ) *
							  controls.FogStrength * suspension;
			CHECK(std::bit_cast<uint32_t>(sample->FogExtinctionPerMetre) == std::bit_cast<uint32_t>(fog));
		}
	}
}

TEST_CASE("a weather's particle population is bounded by its authored rates alone", "[weather]") {
	scene::WeatherCompute controls;
	controls.PrecipitationRate = 12;
	controls.WindMetresPerSecond = {4, 3, -2};
	auto emission = weather::PrecipitationEmissionOf(controls, 1, 10);
	CHECK(emission.BoundMillimetresPerHour == 12);
	CHECK_FALSE(emission.Hail);
	CHECK(emission.WindMetresPerSecond == core::Vector3{4, 0, -2});
	CHECK(weather::PrecipitationEmissionOf(controls, 0.5f, 10).BoundMillimetresPerHour == 6);
	CHECK(weather::PrecipitationEmissionOf(controls, -1, 10).BoundMillimetresPerHour == 0);
	// Simulated storms outdo their authored rate, up to the legal maximum.
	controls.Mode = scene::WeatherMode::Stateful;
	CHECK(weather::PrecipitationEmissionOf(controls, 1, 10).BoundMillimetresPerHour > 12);
	controls.PrecipitationRate = 1000;
	CHECK(weather::PrecipitationEmissionOf(controls, 1, 10).BoundMillimetresPerHour == 1000);
	// A sounding carries the rain with its wind at the height asked for.
	controls.SoundingLevels = 4;
	CHECK(weather::PrecipitationEmissionOf(controls, 1, 1500).WindMetresPerSecond == core::Vector3{6, 0, 4});

	// A capped population stands for only the rate its particles can show.
	CHECK(weather::PopulationMillimetresPerHour(emission, 1048576) == 12);
	emission.BoundMillimetresPerHour = 1000;
	CHECK(weather::PopulationMillimetresPerHour(emission, 1048576) == 256);
	CHECK(weather::PopulationMillimetresPerHour(emission, 0) == 0);
	CHECK(weather::PopulationParticles(emission, 1048576) == 1048576);
	CHECK(weather::PopulationParticles(emission, 0) == 0);

	emission = {.BoundMillimetresPerHour = 12, .SpawnSeed = 912};
	const auto field = weather::BuildPrecipitationParticles(emission, {32, 64, 32});
	REQUIRE(field);
	CHECK(scene::ValidGpuParticleField(*field));
	// Light rain is few drops at the look's own opacity, not a million that cannot be seen.
	CHECK(weather::PopulationParticles(emission, 1048576) == 12 * 4096);
	CHECK(field->Styles[0].Alpha > 0.3f);
	CHECK(field->Enabled);
	CHECK(field->Layers == 3);
	emission.Hail = true;
	const auto stormy = weather::BuildPrecipitationParticles(emission, {32, 64, 32});
	REQUIRE(stormy);
	CHECK(stormy->Layers == 7);
	CHECK(std::ranges::is_sorted(stormy->SpawnSamples, {}, &scene::GpuParticleSpawnSample::Layer));
	std::array<uint32_t, 3> counts{};
	for (const auto &spawn : stormy->SpawnSamples) {
		++counts[spawn.Layer];
		// The wind is added where the particle is, so paths fall straight through still air.
		CHECK(spawn.Velocity == core::Vector3{0, -weather::TERMINAL_METRES_PER_SECOND[spawn.Layer], 0});
	}
	CHECK(counts == std::array<uint32_t, 3>{96, 96, 96});
	const auto repeated = weather::BuildPrecipitationParticles(emission, {32, 64, 32});
	REQUIRE(repeated);
	CHECK(stormy->SpawnSamples == repeated->SpawnSamples);

	emission.BoundMillimetresPerHour = 0;
	const auto dry = weather::BuildPrecipitationParticles(emission, {32, 64, 32});
	REQUIRE(dry);
	CHECK_FALSE(dry->Enabled);
	CHECK(dry->SpawnSamples.empty());
	emission.BoundMillimetresPerHour = 12;
	CHECK_FALSE(weather::BuildPrecipitationParticles(emission, {-1, 64, 32}));
	CHECK_FALSE(weather::BuildPrecipitationParticles(emission, {32, 64, 32}, 100));
}

TEST_CASE(
	"an authored precipitation field applies its layers, seed, bounds, following and samples", "[weather]"
) {
	const weather::PrecipitationEmission emission{
		.BoundMillimetresPerHour = 12, .Hail = true, .SpawnSeed = 912
	};
	const auto weatherOnly = weather::BuildPrecipitationParticles(emission, {32, 64, 32});
	REQUIRE(weatherOnly);

	// Defaults count as unset: the weather keeps its own seed, bounds and samples.
	scene::GpuParticleField authored;
	const auto defaults = weather::BuildPrecipitationParticles(emission, {32, 64, 32}, 1048576, &authored);
	REQUIRE(defaults);
	CHECK(defaults->SpawnSamples == weatherOnly->SpawnSamples);
	CHECK(defaults->HalfExtent == core::Vector3{32, 64, 32});
	CHECK(defaults->VelocityResponse == 0);

	authored.Layers = static_cast<uint8_t>(scene::GpuParticleLayer::First);
	authored.Seed = 77;
	authored.HalfExtent = {8, 16, 8};
	authored.VelocityResponse = 1;
	const auto shaped = weather::BuildPrecipitationParticles(emission, {32, 64, 32}, 1048576, &authored);
	REQUIRE(shaped);
	CHECK(shaped->Layers == 1);
	CHECK(shaped->Seed != weatherOnly->Seed);
	CHECK(shaped->HalfExtent == core::Vector3{8, 16, 8});
	CHECK(shaped->VelocityResponse == 1);
	REQUIRE_FALSE(shaped->SpawnSamples.empty());
	for (const auto &spawn : shaped->SpawnSamples) {
		CHECK(spawn.Layer == 0);
		CHECK(std::abs(spawn.Position.X) <= 8);
		CHECK(std::abs(spawn.Position.Y) <= 16);
	}

	// Authored samples come out in layer order and keep their own velocity.
	authored.Layers = scene::GPU_PARTICLE_ALL_LAYERS;
	authored.SpawnSamples = {{{0, 0, 0}, 2, {0, -1, 0}, 2}, {{1, 2, 3}, 4, {0, -5, 0}, 1}};
	const auto sampled = weather::BuildPrecipitationParticles(emission, {32, 64, 32}, 1048576, &authored);
	REQUIRE(sampled);
	REQUIRE(sampled->SpawnSamples.size() == 2);
	CHECK(sampled->Layers == 6);
	CHECK(sampled->SpawnSamples[0].Position == core::Vector3{1, 2, 3});
	CHECK(sampled->SpawnSamples[0].Velocity == core::Vector3{0, -5, 0});
	CHECK(sampled->SpawnSamples[1].Lifetime == 2);
}

TEST_CASE("rain falls along its terminal speed carried by the horizontal wind", "[weather]") {
	weather::ConsumerSample still;
	CHECK(weather::RainDirection(still).Y == Approx(-1.0f));
	weather::ConsumerSample windy;
	windy.Air.WindMetresPerSecond = {9.0f, 50.0f, 0.0f};
	const auto direction = weather::RainDirection(windy);
	// Equal wind and fall speeds tilt it 45 degrees; the updraft does not lift rain.
	CHECK(direction.X == Approx(std::sqrt(0.5f)));
	CHECK(direction.Y == Approx(-std::sqrt(0.5f)));
	CHECK(direction.Z == Approx(0.0f));
	windy.Air.WindMetresPerSecond = {std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f};
	CHECK(weather::RainDirection(windy).Y == Approx(-1.0f));
}
