#pragma once

// Smooth noise in space, for what grows in patches on a ball.
//
// `core::math::noise::FractalMap` is the same over the plane. On a ball the place is a foot, so
// the patches have no seam where a face ends and lie the same up a slope and on level ground.

#include <engine/core/math/Noise.hpp>

#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace engine::vegetation {

	// Keeps the cell of the lattice it was asked in last. Ask for places close together, and from one
	// thread at a time.
	class SolidMap {
	  public:
		SolidMap(uint64_t seed, int octaves) : Seed(seed), Octaves(static_cast<size_t>(octaves)) {}

		// About -1 to 1, as widely spread as the map over the plane.
		float At(double x, double y, double z) {
			// One axis more to even out over than the plane has.
			constexpr double GAIN = 1.16;
			double sum = 0.0, total = 0.0, height = 1.0;
			for (size_t octave = 0; octave < Octaves.size(); ++octave) {
				// Turned, or level ground at a pole would lie in one sheet of the lattice.
				const double nextX = y * 0.8 + z * 0.6, nextY = x * 0.8 + y * 0.36 - z * 0.48,
							 nextZ = x * 0.6 - y * 0.48 + z * 0.64;
				sum += height * Value(octave, nextX, nextY, nextZ);
				total += height;
				height *= 0.5;
				x = nextX * 2.0;
				y = nextY * 2.0;
				z = nextZ * 2.0;
			}
			return static_cast<float>(sum / total * GAIN);
		}

	  private:
		struct Cell {
			std::array<int64_t, 3> At{};
			bool Known = false;
			std::array<double, 8> Corners{};
		};

		double Value(size_t octave, double x, double y, double z) {
			const double lowX = std::floor(x), lowY = std::floor(y), lowZ = std::floor(z);
			const std::array<int64_t, 3> at{
				static_cast<int64_t>(lowX), static_cast<int64_t>(lowY), static_cast<int64_t>(lowZ)
			};
			Cell &cell = Octaves[octave];
			if (!cell.Known || cell.At != at) {
				using core::math::noise::Mix;
				cell.Known = true;
				cell.At = at;
				for (uint64_t corner = 0; corner < 8; ++corner) {
					uint64_t hash = Mix(Seed + octave);
					for (uint64_t axis = 0; axis < 3; ++axis)
						hash = Mix(hash ^ static_cast<uint64_t>(at[axis] + int64_t(corner >> axis & 1)));
					cell.Corners[corner] = double(hash >> 11) * (2.0 / 9007199254740992.0) - 1.0;
				}
			}
			const auto smooth = [](double t) { return t * t * (3.0 - 2.0 * t); };
			const double u = smooth(x - lowX), v = smooth(y - lowY), w = smooth(z - lowZ);
			const std::array<double, 8> &c = cell.Corners;
			const auto along = [u](double a, double b) { return a + (b - a) * u; };
			const double near = along(c[0], c[1]) + (along(c[2], c[3]) - along(c[0], c[1])) * v;
			const double far = along(c[4], c[5]) + (along(c[6], c[7]) - along(c[4], c[5])) * v;
			return near + (far - near) * w;
		}

		uint64_t Seed;
		std::vector<Cell> Octaves;
	};
}
