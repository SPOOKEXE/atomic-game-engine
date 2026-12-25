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
		const auto cellX = static_cast<int64_t>(floorX);
		const auto cellY = static_cast<int64_t>(floorY);
		const double blendX = Smooth(x - floorX);
		const double blendY = Smooth(y - floorY);
		const double a = Lattice(seed, cellX, cellY, octave);
		const double b = Lattice(seed, cellX + 1, cellY, octave);
		const double c = Lattice(seed, cellX, cellY + 1, octave);
		const double d = Lattice(seed, cellX + 1, cellY + 1, octave);
		const double top = a + (b - a) * blendX;
		const double bottom = c + (d - c) * blendX;
		return top + (bottom - top) * blendY;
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
}
