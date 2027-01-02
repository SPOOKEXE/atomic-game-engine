// The `Island` generator: land in the middle, sea all round, no step anywhere.

#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>

using namespace engine;

TEST_SUITE_ID("engine.scene.islandground");
TEST_TIER("fast");

TEST_CASE("the island rises out of a sea that goes on for ever", "[scene][terrain]") {
	const scene::TerrainHeightFunction island = scene::FindTerrainGenerator(core::Name("Island"));
	REQUIRE(island != nullptr);
	// Metres, for the extent the generator is made for.
	constexpr double TOP = 2'400.0;
	for (const uint64_t seed : {1ull, 7ull, 0xfeedull}) {
		INFO("seed " << seed);
		size_t land = 0, high = 0, all = 0;
		float least = 1.0f, most = -1.0f;
		for (double x = -100'000.0; x <= 100'000.0; x += 2'500.0)
			for (double z = -100'000.0; z <= 100'000.0; z += 2'500.0) {
				const float height = island(seed, x, z);
				REQUIRE(std::isfinite(height));
				least = std::min(least, height);
				most = std::max(most, height);
				land += height > 0.0f ? 1 : 0;
				high += height * TOP > 800.0 ? 1 : 0;
				++all;
			}
		CHECK(least >= -1.0f);
		CHECK(most <= 1.0f);
		CHECK(land > all / 10);
		CHECK(land < all * 6 / 10);
		// Mountains, and not only a plain.
		CHECK(high > 20);
		for (int step = 0; step < 32; ++step) {
			const double turn = step * 0.19635;
			CHECK(island(seed, 400'000.0 * std::cos(turn), 400'000.0 * std::sin(turn)) < 0.0f);
		}
		// Half a metre along the ground is never a wall, also over the shore.
		double steepest = 0.0;
		for (int line = 0; line < 8; ++line)
			for (int step = 0; step < 4'000; ++step) {
				const double x = -80'000.0 + step * 40.0, z = -35'000.0 + line * 10'000.0;
				steepest = std::max(
					steepest, std::abs(double(island(seed, x + 0.5, z)) - island(seed, x, z)) * TOP / 0.5
				);
			}
		CHECK(steepest < 6.0);
		CHECK(island(seed, 1234.5, -987.25) == island(seed, 1234.5, -987.25));
	}
	CHECK(island(1, 1000.0, 2000.0) != island(2, 1000.0, 2000.0));
	CHECK(std::isfinite(island(1, 1.0e300, 0.0)));
	CHECK(std::isfinite(island(1, std::nan(""), 0.0)));
}

TEST_CASE("no crest of the island is a wall", "[scene][terrain]") {
	const scene::TerrainHeightFunction island = scene::FindTerrainGenerator(core::Name("Island"));
	REQUIRE(island != nullptr);
	// Where a crest lies between furrows on both of its sides. Far ground is drawn with
	// points this far apart: what is thinner is not in the mesh, and trees stand on it.
	constexpr double SIDE = 50.0, TOP = 2'400.0;
	constexpr std::pair<double, double> WAYS[] = {{1.0, 0.0}, {0.0, 1.0}, {0.707, 0.707}, {0.707, -0.707}};
	struct Crest {
		uint64_t Seed;
		double X, Z;
	};
	for (const Crest crest :
		 {Crest{7, -7'835.0, 12'268.0},
		  Crest{7, -7'691.0, 12'338.0},
		  Crest{7, 1'280.0, 13'987.0},
		  Crest{7, 34'587.0, -16'661.0},
		  Crest{1, -167.0, -36'501.0},
		  Crest{1, -10'668.0, -11'925.0},
		  Crest{3, -21'724.0, -15'974.0}}) {
		INFO("seed " << crest.Seed << " at " << crest.X << ", " << crest.Z);
		double most = -TOP;
		for (double x = crest.X - 100.0; x <= crest.X + 100.0; x += 20.0)
			for (double z = crest.Z - 100.0; z <= crest.Z + 100.0; z += 20.0) {
				const double here = island(crest.Seed, x, z);
				for (const auto &[right, up] : WAYS)
					most = std::max(
						most,
						(here - std::max(
									island(crest.Seed, x + right * SIDE, z + up * SIDE),
									island(crest.Seed, x - right * SIDE, z - up * SIDE)
								)) *
							TOP
					);
			}
		CHECK(most < 45.0);
	}
}

TEST_CASE("the island has no straight lines along the axes", "[scene][terrain]") {
	const scene::TerrainHeightFunction island = scene::FindTerrainGenerator(core::Name("Island"));
	REQUIRE(island != nullptr);
	// How far the ground bends alike all along a line, for lines that run one way: one
	// is ground without any, and a crease along each of them is as many as a line has
	// places.
	const auto lined = [&](double turn) {
		constexpr double STEP = 30.0;
		constexpr int LINES = 120, PLACES = 100;
		const double c = std::cos(turn), s = std::sin(turn);
		double alike = 0.0, all = 0.0;
		for (int block = 0; block < 3; ++block)
			for (int line = 0; line < LINES; ++line) {
				double sum = 0.0, size = 0.0;
				for (int place = 0; place < PLACES; ++place) {
					const double along = (place - PLACES / 2) * STEP;
					const auto height = [&](double across) {
						return double(island(
							7,
							9'000.0 + block * 7'000.0 + across * c - along * s,
							-12'000.0 + across * s + along * c
						));
					};
					const double across = line * STEP * 0.5;
					const double bend = height(across - STEP) - 2.0 * height(across) + height(across + STEP);
					sum += bend;
					size += std::abs(bend);
				}
				alike += sum * sum;
				all += size * size / PLACES;
			}
		return alike / all;
	};
	const double axes = (lined(0.0) + lined(1.5707963)) * 0.5;
	const double turned = (lined(0.3) + lined(0.6) + lined(1.0) + lined(1.3)) * 0.25;
	INFO(axes << " along the axes, " << turned << " along other lines");
	CHECK(axes < turned * 1.7);
}
