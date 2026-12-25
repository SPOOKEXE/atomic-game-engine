// The wave function against itself: slopes, speeds and heights that must agree.

#include <engine/testing/Suite.hpp>
#include <engine/water/Waves.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <array>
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

TEST_CASE(
	"a sea uses all its waves whichever way the wind blows, and never jumps as it turns", "[water][waves]"
) {
	scene::WaterWaves settings;
	settings.Model = scene::WaterWaveModel::WindSea;
	settings.Length = 40.0f;
	settings.Fetch = 20.0f;
	water::WaveConditions conditions;
	conditions.HasWind = true;
	conditions.Seconds = 1234.5;
	constexpr int STEPS = 1440;
	std::array<water::WavePoint, 25> before{};
	float jump = 0.0f, tilt = 0.0f, strongest = 0.0f, against = 0.0f, lowest = 1.0e9f, highest = 0.0f;
	int idle = 0;
	for (int step = 0; step <= STEPS; step++) {
		const float turn = 2.0f * std::numbers::pi_v<float> * float(step) / float(STEPS);
		conditions.Wind = {14.0f * std::cos(turn), 0.0f, 14.0f * std::sin(turn)};
		const water::WaveSet set = water::MakeWaves(settings, conditions);
		REQUIRE(set.Count == 12);
		float most = 0.0f, all = 0.0f, squares = 0.0f;
		for (int at = 0; at < set.Count; at++) {
			const water::Wave &wave = set.Waves[at];
			const float slope = wave.Amplitude * wave.WaveNumber;
			most = std::max(most, slope * slope);
			all += slope * slope;
			squares += 0.5f * wave.Amplitude * wave.Amplitude;
			against =
				std::min(against, wave.DirectionX * conditions.Wind.X + wave.DirectionZ * conditions.Wind.Z);
			idle += wave.Amplitude > 0.0f ? 0 : 1;
		}
		strongest = std::max(strongest, most / all);
		lowest = std::min(lowest, 4.0f * std::sqrt(squares));
		highest = std::max(highest, 4.0f * std::sqrt(squares));
		for (size_t place = 0; place < before.size(); place++) {
			const float x = float(place % 5) * 7.3f, z = float(place / 5) * 9.1f;
			const water::WavePoint point = water::EvaluateWaves(set, x, z);
			if (step > 0) {
				jump = std::max(jump, (point.Offset - before[place].Offset).Magnitude());
				tilt = std::max(tilt, (point.Normal - before[place].Normal).Magnitude());
			}
			before[place] = point;
		}
	}
	INFO(
		"jump " << jump << " m, tilt " << tilt << ", strongest " << strongest << ", idle " << idle
				<< ", height " << lowest << " to " << highest
	);
	// A quarter of a degree at a time, in a sea over a metre high.
	CHECK(jump < 0.01f);
	CHECK(tilt < 0.005f);
	CHECK(against > -1.0e-3f);
	CHECK(idle == 0);
	// One wave with more of the slope than this shows as a ribbed cloth.
	CHECK(strongest < 0.4f);
	CHECK(highest < lowest * 2.2f);
}

TEST_CASE(
	"a swell runs one way, and its rows break the same for every seed and count of waves", "[water][waves]"
) {
	const auto across = [](const water::WaveSet &set, int first) {
		// How long the crests of the first waves are against the gap between them, from
		// the spread of the slope along and across the way it is steepest.
		double xx = 0.0, xz = 0.0, zz = 0.0;
		for (int at = 0; at < std::min(first, set.Count); at++) {
			const water::Wave &wave = set.Waves[at];
			const double slope = double(wave.Amplitude) * wave.WaveNumber;
			xx += slope * slope * wave.DirectionX * wave.DirectionX;
			xz += slope * slope * wave.DirectionX * wave.DirectionZ;
			zz += slope * slope * wave.DirectionZ * wave.DirectionZ;
		}
		const double middle = 0.5 * (xx + zz), reach = std::hypot(0.5 * (xx - zz), xz);
		return std::sqrt((middle + reach) / (middle - reach));
	};
	for (const int count : {8, 12, 16})
		for (const uint32_t seed : {1u, 2u, 77u, 4000000000u}) {
			scene::WaterWaves settings;
			settings.Count = count;
			settings.Seed = seed;
			settings.Direction = 250.0f;
			const water::WaveSet set = water::MakeWaves(settings, {});
			REQUIRE(set.Count == count);
			INFO(count << " waves, seed " << seed);
			// All of them, and the long ones, which are all that shows from a height.
			for (const int first : {count, 6}) {
				const double crests = across(set, first);
				INFO("the first " << first << ": crests " << crests << " times as long as their gap");
				CHECK(crests > 1.7);
				CHECK(crests < 2.5);
			}
			const float heading = settings.Direction * std::numbers::pi_v<float> / 180.0f;
			const float within = std::cos(settings.Spread * std::numbers::pi_v<float> / 180.0f);
			double alongX = 0.0, alongZ = 0.0, squares = 0.0;
			for (int at = 0; at < count; at++) {
				const water::Wave &wave = set.Waves[at];
				const float along = wave.DirectionX * std::cos(heading) + wave.DirectionZ * std::sin(heading);
				CHECK(along > within - 1.0e-4f);
				if (at == 0) CHECK(along > 0.99999f);
				const double energy = 0.5 * wave.Amplitude * wave.Amplitude;
				alongX += energy * wave.DirectionX;
				alongZ += energy * wave.DirectionZ;
				squares += energy;
			}
			// What lifts a boat runs where the author pointed, to a few degrees.
			CHECK(
				(alongX * std::cos(heading) + alongZ * std::sin(heading)) / std::hypot(alongX, alongZ) > 0.99
			);
			CHECK_THAT(4.0 * std::sqrt(squares), WithinRel(double(settings.Height), 1.0e-4));
		}

	// Turning it or fanning it out a little moves the surface a little.
	for (float scene::WaterWaves::*dial : {&scene::WaterWaves::Direction, &scene::WaterWaves::Spread}) {
		scene::WaterWaves settings;
		settings.Height = 1.0f;
		settings.Length = 30.0f;
		water::WaveConditions conditions;
		conditions.Seconds = 1234.5;
		float jump = 0.0f;
		std::array<core::Vector3, 25> before{};
		for (int step = 0; step <= 720; step++) {
			settings.*dial = 0.25f * float(step);
			const water::WaveSet set = water::MakeWaves(settings, conditions);
			for (size_t place = 0; place < before.size(); place++) {
				const float x = float(place % 5) * 7.3f, z = float(place / 5) * 9.1f;
				const core::Vector3 moved = water::EvaluateWaves(set, x, z).Offset;
				if (step > 0) jump = std::max(jump, (moved - before[place]).Magnitude());
				before[place] = moved;
			}
		}
		INFO("moves " << jump << " m for a quarter of a degree");
		CHECK(jump < 0.1f);
	}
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
