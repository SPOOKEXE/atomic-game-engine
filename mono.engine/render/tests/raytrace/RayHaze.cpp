// Which plants share a box of haze, and that sharing one keeps the light.

#include "raytrace/RayHaze.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <glm/vec2.hpp>

#include <algorithm>
#include <vector>

TEST_SUITE_ID("engine.render.rayhaze")

using namespace engine::render;
using Catch::Approx;

namespace {
	// A batch of plants `tall` metres high between two corners, on ground that rises by two.
	PlantHaze Strewn(uint64_t batch, glm::vec2 from, glm::vec2 to, float tall, float shade) {
		PlantHaze plants;
		plants.Low = {from.x, 0.0f, from.y};
		plants.High = {to.x, 2.0f, to.y};
		plants.Top = tall;
		plants.Shade = shade;
		plants.Colour = {0.1f, 0.3f, 0.05f};
		plants.Casts = true;
		plants.Short = tall <= LOW_PLANTS;
		plants.Key = {7, batch, 0, 0};
		return plants;
	}

	float ShadeOf(const std::vector<PlantHaze> &all) {
		float shade = 0.0f;
		for (const PlantHaze &plants : all)
			shade += plants.Shade;
		return shade;
	}
}

TEST_CASE("low plants of a square share one box of haze", "[render][raytrace][foliage]") {
	std::vector<PlantHaze> verge;
	for (uint64_t kind = 0; kind < 22; ++kind)
		verge.push_back(Strewn(kind, {2 + kind % 3, 1}, {62 - kind % 5, 63}, 0.4f, 50.0f));
	{
		const auto made = MergeLowPlants(verge);
		REQUIRE(made.size() == 1);
		CHECK(made[0].Shade == Approx(22 * 50.0f));
		CHECK(made[0].Low.x == 2.0f);
		CHECK(made[0].High.x == 62.0f);
		CHECK(made[0].Top == Approx(0.4f));
		CHECK(made[0].Colour.g == Approx(0.3f));
		CHECK(made[0].Casts);
		// What a ray straight down goes through is what it went through before.
		const auto through = [](const PlantHaze &box) {
			return box.Density() * (box.High.y + box.Top - box.Low.y - box.Bottom);
		};
		float before = 0.0f;
		for (const PlantHaze &plants : verge)
			before += through(plants);
		CHECK(through(made[0]) == Approx(before).epsilon(0.08));
		// The same plants in the same order are the same box.
		CHECK(MergeLowPlants(verge)[0].Key == made[0].Key);
	}

	INFO("what must not share it");
	std::vector<PlantHaze> all = verge;
	// Trees and their stems.
	all.push_back(Strewn(30, {1, 1}, {63, 63}, 14.0f, 900.0f));
	PlantHaze stems = Strewn(30, {1, 1}, {63, 63}, 1.5f, 20.0f);
	stems.Short = false;
	stems.Key[2] = 1;
	all.push_back(stems);
	// A hedge along one side, and flowers that cast no shadow.
	all.push_back(Strewn(31, {60, 1}, {62, 63}, 1.5f, 80.0f));
	all.push_back(Strewn(32, {1, 1}, {63, 63}, 0.2f, 5.0f));
	all.back().Casts = false;
	// The next square, another field, and a far batch of many squares.
	all.push_back(Strewn(33, {65, 1}, {127, 63}, 0.4f, 50.0f));
	all.push_back(Strewn(34, {1, 1}, {63, 63}, 0.4f, 50.0f));
	all.back().Key[0] = 8;
	all.push_back(Strewn(35, {0, 0}, {512, 512}, 0.4f, 700.0f));
	const auto made = MergeLowPlants(all);
	CHECK(made.size() == 8);
	CHECK(ShadeOf(made) == Approx(ShadeOf(all)));
	const auto held = [&](const PlantHaze &plants) {
		return std::ranges::count_if(made, [&](const PlantHaze &box) {
			return box.Shade == Approx(plants.Shade) && box.Low == plants.Low && box.High == plants.High;
		});
	};
	for (size_t index = verge.size(); index < all.size(); ++index) {
		INFO("batch " << all[index].Key[1]);
		CHECK(held(all[index]) == 1);
	}
	for (size_t a = 0; a < made.size(); ++a)
		for (size_t b = 0; b < a; ++b)
			CHECK(made[a].Key != made[b].Key);

	INFO("a mixture");
	PlantHaze grass = Strewn(1, {0, 0}, {60, 60}, 0.2f, 300.0f),
			  bush = Strewn(2, {0, 0}, {60, 60}, 1.8f, 100.0f);
	grass.Passes = 0.4f;
	bush.Colour = {0.4f, 0.1f, 0.1f};
	bush.Hides = 0.8f;
	const auto mixed = MergeLowPlants({grass, bush});
	REQUIRE(mixed.size() == 1);
	// As high as keeps the leaf's middle, and all its light: that off a leaf's near side and
	// that out of its far side.
	CHECK(mixed[0].Top == Approx(0.6f));
	CHECK(mixed[0].Passes == Approx(0.3f));
	CHECK(mixed[0].Hides == Approx(0.2f));
	CHECK(
		mixed[0].Colour.r * (1.0f + mixed[0].Passes) ==
		Approx(0.75f * grass.Colour.r * 1.4f + 0.25f * bush.Colour.r)
	);
}
