// The shore map against what waves do over ground: bend, crowd, break, leave the
// back of an island calm, and come out the same however the work is cut up.

#include <engine/testing/Suite.hpp>
#include <engine/water/ShoreMap.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <numbers>
#include <utility>

TEST_SUITE_ID("engine.water.shore-map")

namespace {
	using namespace engine;
	using Catch::Matchers::WithinAbs;

	constexpr float DEGREE = std::numbers::pi_v<float> / 180.0f;

	// Ground whose height over the still water is `height(x, z)`, in metres from the low corner.
	template <typename Height>
	water::ShoreGround GroundOf(int32_t cellsX, int32_t cellsZ, float cell, const Height &height) {
		water::ShoreGround ground{cellsX, cellsZ, cell, 14.0f, {}};
		for (int32_t z = 0; z < cellsZ; z++)
			for (int32_t x = 0; x < cellsX; x++) {
				const float over =
					height((static_cast<float>(x) + 0.5f) * cell, (static_cast<float>(z) + 0.5f) * cell);
				ground.Steps.push_back(
					static_cast<uint16_t>(
						std::clamp(std::round((over + ground.Floor) / scene::WATER_TILE_STEP), 0.0f, 65535.0f)
					)
				);
			}
		return ground;
	}

	std::shared_ptr<const water::ShoreMap>
	MapOf(const water::ShoreGround &ground, const water::ShoreSea &sea, size_t rows = 1u << 30u) {
		water::ShoreBake bake(ground, sea);
		CHECK(bake.Map() == nullptr);
		float progress = 0.0f;
		while (!bake.Step(rows)) {
			REQUIRE(bake.Progress() > progress);
			progress = bake.Progress();
		}
		CHECK(bake.Progress() == 1.0f);
		return bake.Map();
	}

	// A round island in the middle of a box 300 m wide, with a gentle beach all round, and a
	// low rock off its west side.
	float Island(float x, float z) {
		const float away = std::hypot(x - 150.0f, z - 150.0f), inland = 50.0f - away;
		const float beach = std::max(inland > 0.0f ? inland / 11.0f : inland / 9.0f, -14.0f);
		const float rock =
			0.8f - 0.35f * std::hypot(x - 70.0f, z - 150.0f) * std::hypot(x - 70.0f, z - 150.0f);
		return std::max(beach, rock);
	}

	const water::ShoreSea SWELL{50.0f, 1.0f, 14.0f, 0.0f, 20.0f, 1};
}

TEST_CASE("open sea is left as it is", "[water][shore]") {
	const auto map = MapOf(GroundOf(64, 48, 2.0f, [](float, float) { return -14.0f; }), SWELL);
	float place = 0.0f, height = 0.0f;
	for (float x = 0.0f; x < 128.0f; x += 3.1f)
		for (float z = 0.0f; z < 96.0f; z += 2.7f) {
			const water::ShoreWay way = map->WayAt(0, x, z);
			place = std::max(place, std::hypot(way.PlaceX, way.PlaceZ));
			height = std::max(height, std::fabs(way.Height - 1.0f));
		}
	CHECK(place < 0.01f);
	CHECK(height < 0.001f);
	CHECK_THAT(map->CellAt(60.0f, 40.0f).Ground, WithinAbs(-14.0, 0.003));
}

TEST_CASE("waves turn toward a beach as Snell says", "[water][shore]") {
	// A beach across X that falls away toward low Z, met at 40 degrees from square on.
	constexpr float TURN = 40.0f;
	water::ShoreSea sea = SWELL;
	sea.Direction = 90.0f - TURN;
	sea.Spread = 0.0f;
	const auto map = MapOf(
		GroundOf(400, 200, 1.0f, [](float, float z) { return std::max((z - 180.0f) / 12.0f, -14.0f); }), sea
	);
	const float number = 2.0f * std::numbers::pi_v<float> / sea.Length;
	const float omega = std::sqrt(9.81f * number * std::tanh(number * sea.Depth)), speed = omega / number;
	for (const float depth : {6.0f, 4.0f, 3.0f}) {
		const float z = 180.0f - depth * 12.0f, step = 4.0f;
		const auto along = [&](float x, float zz) {
			const water::ShoreWay way = map->WayAt(0, x, zz);
			return (x + way.PlaceX) * std::cos(sea.Direction * DEGREE) +
				   (zz + way.PlaceZ) * std::sin(sea.Direction * DEGREE);
		};
		const float acrossX = along(200.0f + step, z) - along(200.0f - step, z);
		const float acrossZ = along(200.0f, z + step) - along(200.0f, z - step);
		const float turned = std::atan2(acrossX, acrossZ) / DEGREE;
		// The exact speed over this depth, by going round the dispersion rule until it holds.
		float here = number;
		for (int time = 0; time < 60; time++)
			here = 0.5f * (here + omega * omega / (9.81f * std::tanh(here * depth)));
		const float expected = std::asin(omega / here / speed * std::sin(TURN * DEGREE)) / DEGREE;
		INFO("depth " << depth);
		CHECK_THAT(turned, WithinAbs(expected, 1.5));
		CHECK(turned < TURN - 5.0f);
		// Crests crowd as the water slows.
		CHECK_THAT(std::hypot(acrossX, acrossZ) / (2.0f * step), WithinAbs(speed / (omega / here), 0.06));
	}
}

TEST_CASE("an island breaks the waves in front and calms them behind", "[water][shore]") {
	const auto map = MapOf(GroundOf(300, 300, 1.0f, Island), SWELL);
	// The swell runs toward +X, so it meets the west side.
	const auto heightAt = [&](float x, float z) { return map->WayAt(0, x, z).Height; };
	CHECK(heightAt(80.0f, 110.0f) > 0.7f);
	CHECK(heightAt(207.0f, 150.0f) < 0.45f);
	CHECK(heightAt(98.5f, 160.0f) < 0.6f * heightAt(80.0f, 160.0f));
	// Both shores have run-up, and the one the sea meets has much more.
	const float front = map->WayAt(0, 101.0f, 160.0f).RunUp, back = map->WayAt(0, 199.0f, 150.0f).RunUp;
	CHECK(front > 0.3f);
	CHECK(back < 0.6f * front);
	// A wave feels the low rock before it is over it, and the open water beside it is deep.
	CHECK(map->CellAt(70.0f, 150.0f).Ground > 0.2f);
	CHECK(map->CellAt(66.5f, 150.0f).WaveDepth < 0.6f * -map->CellAt(66.5f, 150.0f).Ground);

	SECTION("how the work is cut up changes nothing") {
		CHECK(MapOf(GroundOf(300, 300, 1.0f, Island), SWELL, 1)->Signature() == map->Signature());
		CHECK(MapOf(GroundOf(300, 300, 1.0f, Island), SWELL, 77)->Signature() == map->Signature());
	}
}

TEST_CASE("a steep beach is climbed higher than a gentle one", "[water][shore]") {
	// Waves of 0.9 m and 42 m. The heights are those of the rule for natural beaches in
	// `ShoreMap.cpp`, worked out by hand.
	const water::ShoreSea sea{42.0f, 0.9f, 14.0f, 0.0f, 20.0f, 1};
	for (const auto &[slope, expected] :
		 {std::pair{1.0f / 25.0f, 0.33f}, {1.0f / 11.0f, 0.53f}, {0.2f, 1.02f}}) {
		const auto map = MapOf(
			GroundOf(
				300,
				40,
				1.0f,
				[rise = slope](float x, float) { return std::clamp((x - 200.0f) * rise, -14.0f, 6.0f); }
			),
			sea
		);
		INFO("slope " << slope);
		CHECK_THAT(map->WayAt(0, 200.0f, 20.0f).RunUp, WithinAbs(expected, 0.12f + 0.1f * expected));
	}
}

TEST_CASE("a reef with deep water behind it takes the run-up", "[water][shore]") {
	// The same beach twice, once with a reef 14 m wide and 0.4 m under the water 60 m out. The box is
	// wide enough that no wave comes round it.
	const auto beach = [](bool reef) {
		return GroundOf(240, 160, 1.0f, [reef](float x, float) {
			const float slope = std::clamp((x - 200.0f) / 15.0f, -14.0f, 3.0f);
			const float past = std::max(std::fabs(x - 140.0f) - 7.0f, 0.0f);
			return reef ? std::max(slope, -0.4f - 0.02f * past * past) : slope;
		});
	};
	const auto open = MapOf(beach(false), SWELL), behind = MapOf(beach(true), SWELL);
	const float free = open->WayAt(0, 201.0f, 80.0f).RunUp, calm = behind->WayAt(0, 201.0f, 80.0f).RunUp;
	CHECK(free > 0.3f);
	CHECK(calm < 0.6f * free);
}

TEST_CASE("a hollow behind high ground stays dry", "[water][shore]") {
	// A beach that climbs to 4 m, and 40 m inland a hollow with its floor under the level of
	// the sea. The same hollow with a gap to the sea has waves.
	const auto coast = [](bool gap) {
		return GroundOf(240, 120, 1.0f, [gap](float x, float z) {
			const float beach = std::clamp((x - 120.0f) / 10.0f, -14.0f, 4.0f);
			const float hollow = 0.02f * ((x - 200.0f) * (x - 200.0f) + (z - 60.0f) * (z - 60.0f)) - 1.0f;
			const float cut = gap && x < 200.0f ? 0.05f * (z - 60.0f) * (z - 60.0f) - 1.0f : 4.0f;
			return std::min({beach, hollow, std::max(cut, -14.0f)});
		});
	};
	const auto closed = MapOf(coast(false), SWELL), open = MapOf(coast(true), SWELL);
	CHECK(closed->WayAt(0, 121.0f, 60.0f).RunUp > 0.3f);
	CHECK(closed->WayAt(0, 200.0f, 60.0f).RunUp < 0.01f);
	CHECK(closed->WayAt(0, 200.0f, 60.0f).Height < 0.01f);
	CHECK(open->WayAt(0, 200.0f, 60.0f).RunUp > 0.1f);
}

TEST_CASE("a map has the same bits on every machine", "[water][shore]") {
	// Written down once. A change here means a server and a client of two builds disagree.
	water::ShoreSea sea = SWELL;
	sea.Direction = 37.0f;
	const auto swell = MapOf(GroundOf(150, 150, 2.0f, Island), sea);
	CHECK(swell->Signature() == 0xf15e78a0ec5283aeull);

	SECTION("four headings are four maps") {
		sea.Headings = water::SHORE_HEADINGS;
		const auto turning = MapOf(GroundOf(150, 150, 2.0f, Island), sea);
		REQUIRE(turning->Ways.size() == static_cast<size_t>(water::SHORE_HEADINGS));
		// Each has its own calm side.
		for (int32_t heading = 0; heading < water::SHORE_HEADINGS; heading++) {
			const float angle = (sea.Direction + 90.0f * static_cast<float>(heading)) * DEGREE;
			const float x = std::cos(angle) * 58.0f, z = std::sin(angle) * 58.0f;
			INFO("heading " << heading);
			CHECK(turning->WayAt(heading, 150.0f + x, 150.0f + z).Height < 0.5f);
			CHECK(
				turning->WayAt((heading + 2) % 4, 150.0f + x, 150.0f + z).Height >
				turning->WayAt(heading, 150.0f + x, 150.0f + z).Height
			);
		}
	}
}

TEST_CASE("bad numbers make a map without any", "[water][shore]") {
	constexpr float NONE = std::numeric_limits<float>::quiet_NaN();
	water::ShoreGround ground{5, 4, NONE, NONE, {1, 2, 3}};
	const auto map = MapOf(ground, {NONE, -3.0f, 0.0f, NONE, 1.0e9f, 1});
	REQUIRE(map->Cells.size() == 20);
	for (float x = -10.0f; x < 20.0f; x += 1.7f) {
		const water::ShoreWay way = map->WayAt(0, x, x * 0.7f);
		CHECK(std::isfinite(way.PlaceX + way.PlaceZ + way.Height + way.RunUp + map->CellAt(x, x).Sideways));
	}
}
