#pragma once

// Noise in three axes for the land of round bodies, with the same bits on every machine.
//
// As `GroundNoise.hpp`, whose hash and steps it uses: only for files that `CMakeLists.txt`
// compiles without fusing products.
//
// @tier L7 · shared

#include "../terrain/GroundNoise.hpp"

#include <array>

namespace engine::scene::detail {
	namespace {
		[[maybe_unused]] uint64_t Hash(uint64_t seed, int64_t x, int64_t y, int64_t z) {
			return Mix(
				seed + uint64_t(x) * 0x9e3779b97f4a7c15ull + uint64_t(y) * 0xa0761d6478bd642full +
				uint64_t(z) * 0xc2b2ae3d27d4eb4full
			);
		}

		// Gradient noise, about -1 to 1, a hill or a hollow to a unit.
		[[maybe_unused]] double Noise(uint64_t seed, double x, double y, double z) {
			const double lowX = std::floor(x), lowY = std::floor(y), lowZ = std::floor(z);
			const auto cellX = int64_t(lowX), cellY = int64_t(lowY), cellZ = int64_t(lowZ);
			const double u = x - lowX, v = y - lowY, w = z - lowZ;
			const auto corner = [&](int right, int up, int on) {
				const uint64_t hash = Hash(seed, cellX + right, cellY + up, cellZ + on);
				return Part(hash, 0) * (u - right) + Part(hash, 21) * (v - up) + Part(hash, 42) * (w - on);
			};
			const double across = Smooth(u), over = Smooth(v);
			const auto level = [&](int on) {
				return Mix(
					Mix(corner(0, 0, on), corner(1, 0, on), across),
					Mix(corner(0, 1, on), corner(1, 1, on), across),
					over
				);
			};
			return Mix(level(0), level(1), Smooth(w)) * 1.4;
		}

		// Octaves of it, each turned, so the lattice does not show. -1 to 1.
		//
		// @param at In units of the widest wave.
		[[maybe_unused]] double Rolling(uint64_t seed, std::array<double, 3> at, int octaves) {
			double sum = 0.0, total = 0.0, height = 1.0;
			for (int octave = 0; octave < octaves; ++octave) {
				sum += height * Noise(seed + uint64_t(octave) * 0xe7037ed1a0b428dbull, at[0], at[1], at[2]);
				total += height;
				height *= 0.5;
				// A turn about each axis in one, times 2.03.
				at = {
					(at[1] * 0.8 + at[2] * 0.6) * -2.03,
					(at[0] * 0.8 + at[1] * 0.36 - at[2] * 0.48) * 2.03,
					(at[0] * 0.6 - at[1] * 0.48 + at[2] * 0.64) * 2.03,
				};
			}
			return total > 0.0 ? sum / total : 0.0;
		}
	}
}
