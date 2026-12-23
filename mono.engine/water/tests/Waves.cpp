// The wave function against itself: slopes, speeds and heights that must agree.

#include <engine/testing/Suite.hpp>
#include <engine/water/Waves.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <cmath>
#include <limits>
#include <numbers>

TEST_SUITE_ID("engine.water.waves")

using namespace engine;
using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;

TEST_CASE("the normal and velocity are the derivatives of the surface", "[water][waves]") {
	scene::WaterWaves settings;
	settings.Height = 0.6f;
	settings.Length = 14.0f;
	settings.Steepness = 0.9f;
	water::WaveConditions now;
	now.Seconds = 86400.0;
	water::WaveConditions soon = now;
	soon.Seconds += 0.002;
	const water::WaveSet set = water::MakeWaves(settings, now), after = water::MakeWaves(settings, soon);
	REQUIRE(set.Count == settings.Count);

	const float step = 0.01f;
	const auto at = [&](float x, float z) {
		return core::Vector3{x, 0.0f, z} + water::EvaluateWaves(set, x, z).Offset;
	};
	float normalError = 0.0f, speedError = 0.0f, highest = 0.0f;
	double squares = 0.0;
	int places = 0;
	for (float x = -60.0f; x < 60.0f; x += 1.7f)
		for (float z = -60.0f; z < 60.0f; z += 1.9f) {
			const water::WavePoint point = water::EvaluateWaves(set, x, z);
			const core::Vector3 normal =
				(at(x, z + step) - at(x, z - step)).Cross(at(x + step, z) - at(x - step, z));
			normalError = std::max(normalError, (normal.Unit() - point.Normal).Magnitude());
			const core::Vector3 moved = (water::EvaluateWaves(after, x, z).Offset - point.Offset) / 0.002f;
			speedError = std::max(speedError, (moved - point.Velocity).Magnitude());
			highest = std::max(highest, std::fabs(point.Offset.Y));
			squares += point.Offset.Y * point.Offset.Y;
			places++;
			CHECK(point.Normal.Y > 0.0f);
		}
	CHECK(normalError < 0.003f);
	CHECK(speedError < 0.02f);
	CHECK(highest <= set.Reach);
	// Significant height is four roots of the mean square; a patch sees most of it.
	CHECK_THAT(4.0 * std::sqrt(squares / places), WithinRel(0.6, 0.15));
}

TEST_CASE("wind moves the height of a sea and nothing else", "[water][waves]") {
	scene::WaterWaves settings;
	settings.Model = scene::WaterWaveModel::WindSea;
	settings.Length = 60.0f;
	settings.Count = 16;
	settings.Fetch = 20.0f;
	water::WaveConditions light;
	light.HasWind = true;
	light.Wind = {4.0f, 0.0f, 0.0f};
	light.Seconds = 1234.5;
	water::WaveConditions gale = light;
	gale.Wind = {14.0f, 0.0f, 0.0f};
	const water::WaveSet small = water::MakeWaves(settings, light), large = water::MakeWaves(settings, gale);
	REQUIRE(small.Count == 16);
	REQUIRE(large.Count == 16);
	for (int at = 0; at < 16; at++) {
		CHECK(small.Waves[at].Phase == large.Waves[at].Phase);
		CHECK(small.Waves[at].WaveNumber == large.Waves[at].WaveNumber);
		CHECK(small.Waves[at].DirectionX == large.Waves[at].DirectionX);
	}
	CHECK(large.Reach > small.Reach * 2.0f);
	// A fetch-limited peak of 14 m/s over 20 km: 22 (g^2 / (U F))^(1/3).
	CHECK_THAT(
		water::JonswapPeak(14.0f, 20000.0f), WithinAbs(22.0f * std::cbrt(96.2361f / 280000.0f), 1.0e-4f)
	);

	light.Wind = {};
	CHECK(water::MakeWaves(settings, light).Count == 0);
}

TEST_CASE("nothing authored folds the surface or yields a value that is not finite", "[water][waves]") {
	const float bad[] = {
		0.0f,
		-5.0f,
		1.0e30f,
		std::numeric_limits<float>::infinity(),
		std::numeric_limits<float>::quiet_NaN(),
		1.0e-30f
	};
	for (const float value : bad)
		for (int field = 0; field < 7; field++)
			for (const auto model : {scene::WaterWaveModel::Swell, scene::WaterWaveModel::WindSea}) {
				scene::WaterWaves settings;
				settings.Model = model;
				settings.Steepness = 1.0f;
				float *const fields[] = {
					&settings.Height,
					&settings.Length,
					&settings.Direction,
					&settings.Spread,
					&settings.Steepness,
					&settings.WindSpeed,
					&settings.Fetch
				};
				*fields[field] = value;
				settings.Count = field == 3 ? 1000 : -4;
				const water::WaveSet set = water::MakeWaves(settings, {});
				CHECK(set.Count <= scene::MAX_WATER_WAVES);
				const water::WavePoint point = water::EvaluateWaves(set, 12.0f, -7.0f);
				INFO("field " << field << " value " << value);
				CHECK(std::isfinite(point.Offset.MagnitudeSquared()));
				CHECK(std::isfinite(point.Normal.Y));
				CHECK(std::isfinite(point.Velocity.Magnitude()));
			}

	// The deep limit of the dispersion relation, and the shallow one.
	const float number = 2.0f * std::numbers::pi_v<float> / 10.0f;
	CHECK_THAT(water::WaveAngularFrequency(number, 1000.0f), WithinRel(std::sqrt(9.81f * number), 1.0e-5f));
	CHECK_THAT(
		water::WaveAngularFrequency(number, 0.05f), WithinRel(number * std::sqrt(9.81f * 0.05f), 1.0e-3f)
	);
}
