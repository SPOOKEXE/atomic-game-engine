// The rivers painted on round ground: each pixel finds the water it lies in by the one square under
// it, and gets to that square by the sums of `terrain-cover.glsl`.

#include "terrain/TerrainRivers.hpp"

#include <engine/scene/terrain/RiverNetwork.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/water/RoundRivers.hpp>

#include <catch2/catch_test_macros.hpp>
#include <glm/geometric.hpp>
#include <glm/packing.hpp>
#include <glm/vec2.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <vector>

TEST_SUITE_ID("engine.render.roundriverpaint")
TEST_DEPENDS("engine.water.roundrivers")

using namespace engine;
using namespace engine::render;

namespace {
	// How far a place is out of the water of its square, as `TerrainRiverAt` finds it.
	float AwayIn(const TerrainRiverTable &table, glm::vec2 at) {
		const auto squareOf = [](float metres) {
			return uint32_t((metres + float(scene::RIVER_LAND)) / scene::RiverNetwork::SQUARE_METRES);
		};
		const uint32_t first = squareOf(at.y) * scene::RiverNetwork::SQUARES_ACROSS + squareOf(at.x);
		float away = 1.0e9f;
		for (uint32_t entry = table.Words[first]; entry < table.Words[first + 1]; ++entry) {
			const uint32_t row = table.FirstRow + 4 * table.Words[table.FirstEntry + entry];
			const auto read = [&](uint32_t word) { return std::bit_cast<float>(table.Words[word]); };
			const glm::vec2 from{read(row), read(row + 1)}, to{read(row + 4), read(row + 5)};
			const glm::vec2 way = to - from;
			const float share = glm::clamp(glm::dot(at - from, way) / glm::dot(way, way), 0.0f, 1.0f);
			away = std::min(
				away, glm::length(at - from - way * share) - glm::mix(read(row + 2), read(row + 6), share)
			);
		}
		return away;
	}
}

TEST_CASE("Every pixel in a river of round ground finds it by its square", "[render][terrain][planets]") {
	// One that winds to the edge of the squares, one that goes on past it, and none in between.
	std::vector<water::ChannelPoint> points;
	std::vector<scene::RiverStretch> stretches;
	for (const float side : {-1.0f, 1.0f}) {
		scene::RiverStretch stretch;
		stretch.First = uint32_t(points.size());
		for (int step = 0; step < 700; ++step) {
			water::ChannelPoint point;
			const float along = float(step) * 119.0f;
			point.Position = {
				side * along, 900.0f - float(step), side * (5'000.0f + 2'600.0f * std::sin(along / 900.0f))
			};
			point.Shape = {20.0f + float(step) * 0.2f, 3.0f, 1.0f};
			points.push_back(point);
		}
		stretch.Count = uint32_t(points.size()) - stretch.First;
		stretches.push_back(stretch);
	}
	const TerrainRiverTable table = PackTerrainRivers(points, stretches);
	REQUIRE(table.FirstRow % 4 == 0);
	CHECK(table.FirstEntry == scene::RiverNetwork::SQUARES_ACROSS * scene::RiverNetwork::SQUARES_ACROSS + 1);
	CHECK(table.Words[table.FirstEntry - 1] <= table.FirstRow - table.FirstEntry);
	CHECK(table.Narrowest == 20.0f);
	size_t dry = 0, asked = 0, blind = 0;
	for (const scene::RiverStretch &stretch : stretches)
		for (uint32_t at = stretch.First; at + 1 < stretch.First + stretch.Count; ++at) {
			const glm::vec2 from{points[at].Position.X, points[at].Position.Z};
			const glm::vec2 to{points[at + 1].Position.X, points[at + 1].Position.Z};
			const glm::vec2 across = glm::normalize(glm::vec2(from.y - to.y, to.x - from.x));
			for (float share = 0.0f; share < 1.0f; share += 0.07f)
				for (const float side : {-0.99f, 0.0f, 0.99f}) {
					const glm::vec2 place =
						glm::mix(from, to, share) + across * side * 0.5f * points[at].Shape.Width;
					if (std::max(std::abs(place.x), std::abs(place.y)) >= float(scene::RIVER_LAND)) continue;
					++asked;
					dry += AwayIn(table, place) > 0.0f ? 1 : 0;
					const glm::vec2 beside = place + across * side * (RIVERS_BESIDE - 5.0f);
					if (std::max(std::abs(beside.x), std::abs(beside.y)) < float(scene::RIVER_LAND))
						blind += AwayIn(table, beside) > RIVERS_BESIDE ? 1 : 0;
				}
		}
	CHECK(asked > 40'000);
	CHECK(dry == 0);
	// A pixel that is wider than the river knows of it from beside.
	CHECK(blind == 0);
	// One number holds its white and its silt, and a clear river has the same as on flat ground.
	const auto packed = [&](float silt, float speed) {
		std::vector<water::ChannelPoint> two(2);
		two[0].Shape = two[1].Shape = {20.0f, 0.5f, speed};
		two[1].Position = {60.0f, 0.0f, 0.0f};
		two[0].Silt = two[1].Silt = silt;
		const scene::RiverStretch whole{0, 2};
		const TerrainRiverTable one = PackTerrainRivers(two, {&whole, 1});
		return glm::unpackHalf2x16(one.Words[one.FirstRow + 3]).y;
	};
	for (const float speed : {0.5f, 2.6f, 9.0f}) {
		const float white = water::RapidsOf(0.0f, speed, 0.5f);
		CHECK(std::abs(packed(0.0f, speed) - white) < 1.0e-3f);
		for (const float silt : {0.0f, 0.34f, 0.7f, 1.0f}) {
			const float value = packed(silt, speed), steps = std::floor(value * 0.5f);
			CHECK(std::abs(steps / 15.0f - silt) < 0.034f);
			CHECK(std::abs(value - 2.0f * steps - white) < 0.02f);
		}
	}
	// The way between the two is one piece of neither.
	CHECK(AwayIn(table, {0.0f, 0.0f}) > 1.0e6f);
	CHECK(PackTerrainRivers(std::span<const water::ChannelPoint>{}, {}).Words.empty());

	// A pixel gets its place in the window without an arc of a tangent, in the numbers of a shader.
	water::RiverWindow window;
	window.Radius = 260'000.0;
	double off = 0.0;
	for (double far = 0.0; far < 0.25 * window.Radius; far += 97.0)
		for (const double turn : {0.3, 2.9, 4.4}) {
			const double x = far * std::cos(turn), z = far * std::sin(turn);
			const scene::PlanetPlace way = window.WayAt(x, z);
			const glm::vec3 from = glm::vec3(
				float(way[0] * window.Radius), float(way[1] * window.Radius), float(way[2] * window.Radius)
			);
			const glm::vec2 aside{from.x, from.z};
			const float lean = glm::dot(aside, aside) / (from.y * from.y);
			const float arc =
				1.0f - lean * (1.0f / 3.0f - lean * (0.2f - lean * (1.0f / 7.0f - lean / 9.0f)));
			const glm::vec2 at = aside * (float(window.Radius) / from.y * arc);
			off = std::max(off, std::hypot(double(at.x) - x, double(at.y) - z));
		}
	CHECK(off < 0.1);
}
