#include <engine/core/math/Noise.hpp>

#include <algorithm>
#include <cmath>

namespace engine::core::math::noise {

	namespace {
		// A lattice value in `[-1, 1]`, from integer arithmetic only.
		double Lattice(uint64_t seed, int64_t x, int64_t y, int octave) {
			const uint64_t hashed =
				Mix(seed ^ Mix(static_cast<uint64_t>(x) ^
							   Mix(static_cast<uint64_t>(y) ^ Mix(static_cast<uint64_t>(octave + 1)))));
			return static_cast<double>(hashed >> 11) * (2.0 / 9007199254740992.0) - 1.0;
		}

		double Smooth(double t) {
			return t * t * t * (t * (t * 6.0 - 15.0) + 10.0);
		}

		// The four corners of a lattice square, x first.
		std::array<double, 4> CornersOf(uint64_t seed, int64_t x, int64_t y, int octave) {
			return {
				Lattice(seed, x, y, octave),
				Lattice(seed, x + 1, y, octave),
				Lattice(seed, x, y + 1, octave),
				Lattice(seed, x + 1, y + 1, octave)
			};
		}

		// Between the corners, at a share of the square in `[0, 1)` along each side.
		double Between(const std::array<double, 4> &corners, double x, double y) {
			const double blendX = Smooth(x);
			const double top = corners[0] + (corners[1] - corners[0]) * blendX;
			const double bottom = corners[2] + (corners[3] - corners[2]) * blendX;
			return top + (bottom - top) * Smooth(y);
		}
	}

	uint64_t Mix(uint64_t value) {
		value += 0x9e3779b97f4a7c15ull;
		value = (value ^ (value >> 30)) * 0xbf58476d1ce4e5b9ull;
		value = (value ^ (value >> 27)) * 0x94d049bb133111ebull;
		return value ^ (value >> 31);
	}

	double Value(uint64_t seed, double x, double y, int octave) {
		const double floorX = std::floor(x);
		const double floorY = std::floor(y);
		return Between(
			CornersOf(seed, static_cast<int64_t>(floorX), static_cast<int64_t>(floorY), octave),
			x - floorX,
			y - floorY
		);
	}

	float Fractal(uint64_t seed, double x, double y, int octaves, bool ridged) {
		double sum = 0.0;
		double amplitude = 1.0;
		double total = 0.0;
		double frequency = 1.0;
		for (int octave = 0; octave < std::max(octaves, 1); ++octave) {
			double value = Value(seed, x * frequency, y * frequency, octave);
			if (ridged) value = 1.0 - 2.0 * std::abs(value);
			sum += value * amplitude;
			total += amplitude;
			amplitude *= 0.5;
			frequency *= 2.0;
		}
		return static_cast<float>(std::clamp(sum / total, -1.0, 1.0));
	}

	FractalMap::FractalMap(uint64_t seed, int octaves)
		: Seed(seed), Octaves(static_cast<size_t>(std::max(octaves, 1))) {}

	float FractalMap::At(double x, double y) {
		double sum = 0.0;
		double amplitude = 1.0;
		double total = 0.0;
		int octave = 0;
		for (Square &held : Octaves) {
			const double floorX = std::floor(x);
			const double floorY = std::floor(y);
			const auto cellX = static_cast<int64_t>(floorX);
			const auto cellY = static_cast<int64_t>(floorY);
			if (!held.Known || held.X != cellX || held.Y != cellY)
				held = {cellX, cellY, true, CornersOf(Seed, cellX, cellY, octave)};
			sum += Between(held.Corners, x - floorX, y - floorY) * amplitude;
			total += amplitude;
			amplitude *= 0.5;
			x *= 2.0;
			y *= 2.0;
			++octave;
		}
		return static_cast<float>(std::clamp(sum / total, -1.0, 1.0));
	}
}
