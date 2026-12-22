// One capsule across a quad that fills the tile: texels on its axis are written,
// texels out of reach are not, and short streams are refused.

#include <engine/core/math/Raster.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cstring>
#include <vector>

TEST_SUITE_ID("engine.core.math.raster")
TEST_TIER("fast")

namespace math = engine::core::math;
namespace raster = engine::core::math::raster;

TEST_CASE("capsules paint what they reach", "[math][raster]") {
	constexpr uint32_t SIZE = 16;
	const uint32_t triangles[6] = {0, 1, 2, 0, 2, 3}, corners[4] = {0, 1, 2, 3};
	const float uvs[8] = {0, 0, 1, 0, 1, 1, 0, 1};
	const float positions[12] = {0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0};
	std::vector<std::byte> mesh(24 + 16 + 32 + 48);
	std::memcpy(mesh.data(), triangles, 24);
	std::memcpy(mesh.data() + 24, corners, 16);
	std::memcpy(mesh.data() + 40, uvs, 32);
	std::memcpy(mesh.data() + 72, positions, 48);
	const raster::SurfaceStreams streams{0, 2, 24, 40, 72};
	const std::vector<float> values(4, 0.0f);
	// Along the bottom edge, radius a quarter, at full strength in channel 0.
	const std::vector<float> capsules{0, 0, 0, 1, 0, 0, 0.25f, 1, 0};
	const std::vector<double> kinds{1, 0, 0};
	std::vector<std::byte> pixels(SIZE * SIZE * 4);
	const auto paint = [&](math::ConstBytes surface) {
		return raster::Capsules(
			pixels,
			SIZE,
			SIZE,
			0,
			surface,
			streams,
			std::as_bytes(std::span(values)),
			std::as_bytes(std::span(capsules)),
			1,
			std::as_bytes(std::span(kinds)),
			0.25,
			true
		);
	};
	REQUIRE(paint(mesh) == true);
	size_t painted = 0, strongest = 0;
	for (size_t texel = 0; texel < SIZE * SIZE; ++texel) {
		painted += pixels[texel * 4] != std::byte{0} ? 1 : 0;
		strongest = std::max(strongest, size_t(pixels[texel * 4]));
	}
	// A quarter of the rows, give or take the row at the rim.
	CHECK(painted >= SIZE * 3);
	CHECK(painted <= SIZE * 5);
	CHECK(strongest > 200);
	// Nothing is raised the second time, and a cut stream is refused.
	CHECK(paint(mesh) == false);
	CHECK_FALSE(paint(math::ConstBytes(mesh).first(100)).has_value());
}
