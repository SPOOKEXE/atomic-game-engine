// The numbers paths draw their choices from, read here as C++: `path-random.glsl` works all
// bits of a point out at once, and must give what its definition does.

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdint>
#include <vector>

namespace {
	namespace shader {
		using uint = uint32_t;
		struct uvec2 {
			uint x, y;
		};
		uint bitfieldReverse(uint bits) {
			uint reversed = 0;
			for (int bit = 0; bit < 32; ++bit)
				reversed |= (bits >> bit & 1u) << (31 - bit);
			return reversed;
		}
#include "../../../resources/shaders/path-random.glsl"
	}

	uint32_t Scrambled(uint32_t bits, uint32_t seed) {
		return shader::bitfieldReverse(shader::Permute(shader::bitfieldReverse(bits), seed));
	}

	// A column of the second matrix for each bit of the number, one after another.
	shader::uvec2 PointByColumns(uint32_t number, uint32_t order, uint32_t across, uint32_t along) {
		const uint32_t index = Scrambled(number, order);
		uint32_t second = 0, column = 1u << 31;
		for (uint32_t rest = index; rest != 0; rest >>= 1, column ^= column >> 1)
			if ((rest & 1u) != 0) second ^= column;
		return {Scrambled(shader::bitfieldReverse(index), across), Scrambled(second, along)};
	}
}

TEST_SUITE_ID("engine.render.raytrace.random")

TEST_CASE("a path's numbers are scrambled Sobol points, all bits at once", "[render][raytrace]") {
	uint32_t state = 7, apart = 0;
	const auto next = [&state] {
		state = state * 1664525u + 1013904223u;
		return state ^ state >> 16;
	};
	for (uint32_t round = 0; round < 50'000; ++round) {
		const uint32_t number = round % 2 == 0 ? round / 2 : next();
		const uint32_t order = next(), across = next(), along = next();
		const shader::uvec2 found = shader::SobolPoint(number, order, across, along);
		const shader::uvec2 expected = PointByColumns(number, order, across, along);
		apart += found.x != expected.x || found.y != expected.y ? 1 : 0;
	}
	CHECK(apart == 0);

	// What makes few of them do for many: of the first 256 points one lies in every box of
	// 1/256 of the square, whatever the box's shape.
	for (uint32_t wide = 0; wide <= 8; ++wide) {
		std::vector<uint32_t> held(256, 0);
		for (uint32_t number = 0; number < 256; ++number) {
			const shader::uvec2 at = shader::SobolPoint(number, 11, 22, 33);
			const uint32_t column = uint32_t(uint64_t(at.x) >> (32 - wide));
			const uint32_t row = uint32_t(uint64_t(at.y) >> (24 + wide));
			++held[row << wide | column];
		}
		INFO("boxes " << (1u << wide) << " across");
		CHECK(std::ranges::count(held, 1u) == 256);
	}
}
