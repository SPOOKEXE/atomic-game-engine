// The grid of light that lamps over the frame's cap scatter in fog.

#include <engine/render/presentation/Media.hpp>
#include <engine/scene/Components.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <glm/gtc/packing.hpp>
#include <glm/vec3.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

TEST_SUITE_ID("engine.render.lamp-glow");
TEST_DEPENDS("engine.scene.volume");

namespace {
	using namespace engine;
	using render::LampGlow;

	scene::VolumeState Fog(const core::Vector3 &at, const core::Vector3 &half) {
		scene::VolumeState volume;
		volume.Frame.Position = at;
		volume.HalfExtent = half;
		volume.Enabled = true;
		return volume;
	}

	render::SceneLight Lamp(const core::Vector3 &at, const core::Color3 &colour, float range = 26.0f) {
		render::SceneLight lamp;
		lamp.Position = at;
		lamp.Colour = colour;
		lamp.Range = range;
		return lamp;
	}

	// The light of the cell that holds a place, or none outside the grid.
	glm::vec3 At(const LampGlow &glow, const core::Vector3 &place) {
		const core::Vector3 cell = (place - glow.Minimum) * (1.0f / LampGlow::CELL_METRES);
		const int x = int(std::floor(cell.X)), y = int(std::floor(cell.Y)), z = int(std::floor(cell.Z));
		if (x < 0 || y < 0 || z < 0 || x >= LampGlow::CELLS[0] || y >= LampGlow::CELLS[1] ||
			z >= LampGlow::CELLS[2])
			return {};
		return glm::unpackF3x9_E1x5(
			glow.Light[size_t(x + LampGlow::CELLS[0] * (y + LampGlow::CELLS[1] * z))]
		);
	}
}

TEST_CASE("lamps colour the fog around them and only that", "[render][lamp-glow]") {
	const std::vector fog{Fog({0.0f, 8.0f, -60.0f}, {80.0f, 10.0f, 60.0f})};
	const std::vector lamps{
		Lamp({-40.0f, 8.0f, -60.0f}, {40.0f, 4.0f, 0.0f}),
		Lamp({40.0f, 8.0f, -60.0f}, {0.0f, 4.0f, 40.0f}),
	};
	render::LampGlowField field;
	const auto glow = field.Update(lamps, fog, {});
	REQUIRE(glow != nullptr);
	REQUIRE(glow->Light.size() == LampGlow::COUNT);
	const glm::vec3 warm = At(*glow, {-41.0f, 9.0f, -61.0f});
	const glm::vec3 cold = At(*glow, {41.0f, 9.0f, -61.0f});
	CHECK(warm.r > 0.5f);
	CHECK(warm.r > 5.0f * warm.g);
	CHECK(warm.b == 0.0f);
	CHECK(cold.b == Catch::Approx(warm.r).epsilon(0.3));
	CHECK(cold.r == 0.0f);
	// Further off it is weaker, and past the range it is nothing.
	CHECK(At(*glow, {-41.0f, 9.0f, -77.0f}).r < warm.r);
	CHECK(At(*glow, {0.0f, 9.0f, -61.0f}) == glm::vec3(0.0f));

	// Without fog or without lamps there is nothing to pay for.
	CHECK(field.Update(lamps, {}, {}) == nullptr);
	CHECK(field.Update({}, fog, {}) == nullptr);
	// Nor with lamps that are no use or too far off.
	const std::vector broken{
		Lamp({NAN, 0.0f, 0.0f}, {1.0f, 1.0f, 1.0f}),
		Lamp({0.0f, 8.0f, -60.0f}, {NAN, 0.0f, 0.0f}),
		Lamp({0.0f, 8.0f, -60.0f}, {1.0f, 1.0f, 1.0f}, 0.0f),
	};
	CHECK(field.Update(broken, fog, {}) == nullptr);
	CHECK(field.Update(std::vector{Lamp({900.0f, 8.0f, -60.0f}, {1.0f, 1.0f, 1.0f})}, fog, {}) == nullptr);
}

TEST_CASE("a spot lamp lights the fog inside its cone", "[render][lamp-glow]") {
	const std::vector fog{Fog({0.0f, 0.0f, 0.0f}, {60.0f, 30.0f, 60.0f})};
	render::SceneLight spot = Lamp({0.0f, 20.0f, 0.0f}, {40.0f, 40.0f, 40.0f}, 40.0f);
	spot.Direction = {0.0f, -2.0f, 0.0f};
	spot.ConeCosine = 0.7f;
	render::LampGlowField field;
	const auto glow = field.Update(std::vector{spot}, fog, {});
	REQUIRE(glow != nullptr);
	CHECK(At(*glow, {1.0f, 1.0f, 1.0f}).r > 0.0f);
	CHECK(At(*glow, {1.0f, 30.0f, 1.0f}).r == 0.0f);
	CHECK(At(*glow, {29.0f, 19.0f, 1.0f}).r == 0.0f);
}

// The grid is kept from frame to frame and only the lamps that changed are taken out or put in. It
// must be the one that would be made from nothing, wherever the eye went and whatever came first.
TEST_CASE("a kept grid of lamps equals a new one", "[render][lamp-glow]") {
	const std::vector fog{Fog({0.0f, 8.0f, 0.0f}, {300.0f, 12.0f, 300.0f})};
	std::vector<render::SceneLight> all;
	for (int index = 0; index < 160; index++) {
		all.push_back(Lamp(
			{float(index % 16) * 13.0f - 100.0f, 7.0f + float(index % 3), float(index / 16) * 17.0f - 80.0f},
			{38.0f, float(index % 5) * 6.1f, float(index % 7) * 5.3f},
			index % 9 == 0 ? 3.0f : 26.0f
		));
		if (index % 2 == 1) {
			all.back().ConeCosine = 0.75f;
			all.back().Direction = {0.0f, -1.0f, 0.0f};
		}
	}
	render::LampGlowField kept;
	std::shared_ptr<const LampGlow> before;
	for (int frame = 0; frame < 60; frame++) {
		// The frame's own sixteen are left out, and which those are changes as the eye turns.
		std::vector<render::SceneLight> lamps;
		for (size_t index = 0; index < all.size(); index++)
			if ((index + size_t(frame / 2) * 3) % 10 != 0) lamps.push_back(all[index]);
		if (frame % 2 == 1) std::reverse(lamps.begin(), lamps.end());
		const core::Vector3 eye{float(frame / 10) * 21.0f, 10.0f, 0.0f};
		const auto now = kept.Update(lamps, fog, eye);
		const auto fresh = render::LampGlowField{}.Update(lamps, fog, eye);
		REQUIRE(now != nullptr);
		REQUIRE(fresh != nullptr);
		INFO("frame " << frame);
		REQUIRE(now->Minimum == fresh->Minimum);
		REQUIRE(now->Light == fresh->Light);
		REQUIRE(now->Signature == fresh->Signature);
		// The same lamps in another order are no change, so nothing is sent again.
		if (frame % 2 == 1) CHECK(now == before);
		before = now;
	}
}
