// The picture of a reflection probe as it is made of what the rays found: where the copies lie, and
// that a blurred one holds the light of the sharp one, on the same side.

#include <engine/render/raytrace/ProbeBake.hpp>
#include <engine/render/raytrace/ReflectionPicture.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

TEST_SUITE_ID("engine.render.raytrace.reflectionpicture")

namespace {
	using namespace engine;
	using render::ReflectionPicture;

	glm::vec4 Texel(const assets::TextureData &picture, uint32_t x, uint32_t y) {
		uint64_t packed;
		std::memcpy(&packed, picture.Pixels.data() + (size_t(y) * picture.Width + x) * 8, 8);
		return glm::unpackHalf4x16(packed);
	}

	// Where a place on the unit square looks, as `reflection-probes.glsl` has it the other way round.
	glm::vec3 Way(glm::vec2 square) {
		const glm::vec2 at = square * 2.0f - 1.0f;
		glm::vec3 way(at.x, 1.0f - std::fabs(at.x) - std::fabs(at.y), at.y);
		if (way.y < 0.0f)
			way = {
				std::copysign(1.0f - std::fabs(at.y), at.x),
				way.y,
				std::copysign(1.0f - std::fabs(at.x), at.y)
			};
		return glm::normalize(way);
	}
}

TEST_CASE("the copies of a reflection picture fit beside one another", "[render][reflection-probes]") {
	for (const uint32_t side : {64u, 128u, 256u, 512u}) {
		const ReflectionPicture layout = render::ReflectionPictureOf(side);
		CAPTURE(side, layout.Levels);
		CHECK(layout.SideOf(0) == side);
		CHECK(layout.SideOf(layout.Levels - 1) == ReflectionPicture::LEAST_SIDE);
		CHECK(layout.RoughnessOf(0) == 0.0f);
		CHECK(layout.RoughnessOf(layout.Levels - 1) == 1.0f);
		uint32_t below = 0;
		for (uint32_t level = 1; level < layout.Levels; ++level) {
			const uint32_t whole = layout.SideOf(level) + 2 * ReflectionPicture::BORDER;
			CHECK(layout.TopOf(level) == below);
			CHECK(layout.LeftOf(level) == side + 2 * ReflectionPicture::BORDER);
			CHECK(layout.LeftOf(level) + whole <= layout.Width);
			below += whole;
			CHECK(below <= layout.Height);
			// The shader works the same corner out from the level alone.
			CHECK(layout.TopOf(level) == side - 2 * layout.SideOf(level) + 2 * (level - 1));
		}
	}
}

TEST_CASE("blurred copies keep the light and its side", "[render][reflection-probes]") {
	constexpr uint32_t SIDE = 64;
	const ReflectionPicture layout = render::ReflectionPictureOf(SIDE);
	// Every texel of a copy with its border.
	const auto each = [&](const assets::TextureData &picture, uint32_t level, const auto &visit) {
		const uint32_t side = layout.SideOf(level);
		for (uint32_t y = 0; y < side + 2; ++y)
			for (uint32_t x = 0; x < side + 2; ++x)
				visit(
					Texel(picture, layout.LeftOf(level) + x, layout.TopOf(level) + y),
					(glm::vec2(float(x), float(y)) - 0.5f) / float(side),
					x > 0 && y > 0 && x <= side && y <= side
				);
	};
	std::vector<float> light(SIDE * SIDE * 4, 0.5f), met(SIDE * SIDE, 0.25f);
	const assets::TextureData even = render::ReflectionPictureFrom(SIDE, light, met);
	REQUIRE(even.IsValid());
	REQUIRE(even.Width == layout.Width);
	REQUIRE(even.Height == layout.Height);
	for (uint32_t level = 0; level < layout.Levels; ++level) {
		float apart = 0.0f;
		each(even, level, [&](const glm::vec4 &texel, glm::vec2, bool) {
			apart = std::max({apart, std::fabs(texel.r - 0.5f), std::fabs(texel.a - 0.25f)});
		});
		CAPTURE(level);
		CHECK(apart < 0.002f);
	}

	// Light from one side alone, all that is there.
	const glm::vec3 lit = glm::normalize(glm::vec3(0.4f, -0.5f, 0.75f));
	for (uint32_t way = 0; way < SIDE * SIDE; ++way) {
		const bool towards =
			glm::dot(Way((glm::vec2(float(way % SIDE), float(way / SIDE)) + 0.5f) / float(SIDE)), lit) > 0.0f;
		light[way * 4] = light[way * 4 + 1] = light[way * 4 + 2] = towards ? 2.0f : 0.0f;
		met[way] = towards ? 1.0f : 0.0f;
	}
	const assets::TextureData half = render::ReflectionPictureFrom(SIDE, light, met);
	float sharper = 2.0f;
	for (uint32_t level = 0; level < layout.Levels; ++level) {
		CAPTURE(level);
		float most = 0.0f, least = 2.0f, edge = 0.0f, uneven = 0.0f;
		uint32_t edges = 0;
		each(half, level, [&](const glm::vec4 &texel, glm::vec2 at, bool inside) {
			uneven = std::max(uneven, std::fabs(texel.r - 2.0f * texel.a));
			if (!inside) return;
			const float side = glm::dot(Way(at), lit);
			if (side > 0.95f) least = std::min(least, texel.r);
			if (side < -0.95f) most = std::max(most, texel.r);
			if (std::fabs(side) < 0.1f) edge += texel.r, ++edges;
		});
		CAPTURE(least, most, edge / float(edges));
		// The colour has the share of the alpha in it.
		CHECK(uneven < 0.004f);
		CHECK(least > 1.75f);
		CHECK(most < 0.25f);
		CHECK(std::fabs(edge / float(edges) - 1.0f) < 0.15f);
		// The rougher, the less sure of the side it is.
		CHECK(least - most <= sharper);
		sharper = least - most;
	}
	CHECK(sharper < 1.99f);
}
