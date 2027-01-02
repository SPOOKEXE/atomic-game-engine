// Value noise is one function of its coordinates on every machine: terrain,
// climates and plant patches are worked out apart and must agree to the bit.

#include <engine/core/math/Noise.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>

TEST_SUITE_ID("engine.core.math.noise")
TEST_TIER("fast")

namespace noise = engine::core::math::noise;

TEST_CASE("noise has the bits it always had", "[math][noise]") {
	CHECK(noise::Mix(1) == 0x910a2dec89025cc1ull);

	struct Pinned {
		double X;
		double Y;
		uint32_t Rolling;
		uint32_t Ridged;
	};
	for (const Pinned &pinned :
		 {Pinned{0.25, 0.75, 0xbe245b50u, 0x3e657b43u},
		  Pinned{-3.5, 12.125, 0xbd64047fu, 0x3ea588dcu},
		  Pinned{100000.5, -7.0, 0x3ea36800u, 0xbe065afdu}}) {
		CHECK(std::bit_cast<uint32_t>(noise::Fractal(7, pinned.X, pinned.Y, 5)) == pinned.Rolling);
		CHECK(std::bit_cast<uint32_t>(noise::Fractal(7, pinned.X, pinned.Y, 5, true)) == pinned.Ridged);
	}
}

TEST_CASE("noise is smooth, bounded and separate by seed and octave", "[math][noise]") {
	double steepest = 0.0;
	int same = 0;
	for (int index = -2000; index < 2000; ++index) {
		const double x = index * 0.01;
		const double y = index * -0.013;
		const double here = noise::Value(3, x, y);
		CHECK(std::abs(here) <= 1.0);
		steepest = std::max(steepest, std::abs(noise::Value(3, x + 0.001, y) - here));
		same += here == noise::Value(4, x, y) ? 1 : 0;
		same += here == noise::Value(3, x, y, 1) ? 1 : 0;
		CHECK(std::abs(noise::Fractal(3, x, y, 6, index % 2 == 0)) <= 1.0f);
	}
	// The blend's steepest slope is 15/8 between corners at most 2 apart.
	CHECK(steepest <= 0.001 * 3.76);
	CHECK(same == 0);
	// Asked for none, it still answers with one.
	CHECK(noise::Fractal(3, 0.3, 0.4, 0) == static_cast<float>(noise::Value(3, 0.3, 0.4)));

	// A map says the same to the bit wherever it was asked before: along rows and down
	// columns, across zero and after a leap.
	noise::FractalMap map(9, 4);
	noise::FractalMap down(9, 4);
	noise::FractalMap one(9, 0);
	int apart = 0;
	for (int index = 0; index < 4000; ++index) {
		const double x = (index % 80 - 40) * 0.11 + (index % 7 == 0 ? 1e6 : 0.0);
		const double y = (index / 80 - 25) * 0.11;
		apart += std::bit_cast<uint32_t>(map.At(x, y)) == std::bit_cast<uint32_t>(noise::Fractal(9, x, y, 4))
					 ? 0
					 : 1;
		apart += down.At(y, x) == noise::Fractal(9, y, x, 4) ? 0 : 1;
		apart += one.At(x, y) == noise::Fractal(9, x, y, 0) ? 0 : 1;
	}
	CHECK(apart == 0);
}
