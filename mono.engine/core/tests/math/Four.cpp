#include <engine/core/math/Four.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <glm/common.hpp>

#include <bit>
#include <cstdint>
#include <limits>
#include <vector>

TEST_SUITE_ID("engine.core.math.four")

using engine::core::Four;

// Code that grows boxes in lanes relies on these to give the bytes glm gives, on every target.
TEST_CASE("Lower and Higher keep what is held as glm does, to the sign of a zero", "[math]") {
	const float nan = std::numeric_limits<float>::quiet_NaN(),
				infinity = std::numeric_limits<float>::infinity();
	const std::vector<float> values{-infinity, -2.5f, -0.0f, 0.0f, 1e-40f, 2.5f, infinity, nan};
	for (const float held : values)
		for (const float v : values) {
			INFO("held " << held << ", new " << v);
			float lower[4], higher[4];
			// The other lanes must not matter.
			Four::Lower(Four::From(v, 1, v, 9), Four::From(held, 2, held, 3)).Store(lower);
			Four::Higher(Four::From(v, 1, v, 9), Four::From(held, 2, held, 3)).Store(higher);
			for (const int lane : {0, 2}) {
				CHECK(std::bit_cast<uint32_t>(lower[lane]) == std::bit_cast<uint32_t>(glm::min(held, v)));
				CHECK(std::bit_cast<uint32_t>(higher[lane]) == std::bit_cast<uint32_t>(glm::max(held, v)));
			}
			CHECK(lower[1] == 1);
			CHECK(lower[3] == 3);
			CHECK(higher[1] == 2);
			CHECK(higher[3] == 9);
		}
}
