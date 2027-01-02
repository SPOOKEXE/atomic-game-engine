#pragma once

// What ground is made of, in generators and in graphs: hashes, noise and furrows that give the
// same bits on every machine.
//
// Only for files that `CMakeLists.txt` compiles without fusing products. Everything here is
// of the file that includes it, so that no other file's copy, compiled otherwise, is linked
// in its place.
//
// @tier L6 · shared

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>

namespace engine::terraingraph::ground {
	namespace {
		[[maybe_unused]] uint64_t Mix(uint64_t value) {
			value = (value ^ (value >> 30)) * 0xbf58476d1ce4e5b9ull;
			value = (value ^ (value >> 27)) * 0x94d049bb133111ebull;
			return value ^ (value >> 31);
		}
		[[maybe_unused]] uint64_t Hash(uint64_t seed, int64_t x, int64_t z) {
			return Mix(seed + uint64_t(x) * 0x9e3779b97f4a7c15ull + uint64_t(z) * 0xc2b2ae3d27d4eb4full);
		}
		// -1 to 1 from some of a hash's bits.
		[[maybe_unused]] double Part(uint64_t hash, int from) {
			return double((hash >> from) & 0xfffff) * (2.0 / 1048576.0) - 1.0;
		}

		[[maybe_unused]] double Length(double x, double z) {
			return std::sqrt(x * x + z * z);
		}
		[[maybe_unused]] double Mix(double from, double to, double share) {
			return from + (to - from) * share;
		}
		// The sine and the cosine of some whole turns, to about a millionth.
		struct Wave {
			double Sine, Cosine;
		};
		[[maybe_unused]] Wave WaveOf(double turns) {
			// Within an eighth of a turn of a quarter, where a short series is enough.
			const double quarter = std::floor(turns * 4.0 + 0.5);
			const double angle = (turns - quarter * 0.25) * (2.0 * std::numbers::pi), square = angle * angle;
			const double sine = angle * (1.0 - square / 6.0 * (1.0 - square / 20.0 * (1.0 - square / 42.0)));
			const double cosine =
				1.0 - square / 2.0 * (1.0 - square / 12.0 * (1.0 - square / 30.0 * (1.0 - square / 56.0)));
			switch (int64_t(quarter) & 3) {
			case 0:
				return {sine, cosine};
			case 1:
				return {cosine, -sine};
			case 2:
				return {-sine, -cosine};
			default:
				return {-cosine, sine};
			}
		}

		[[maybe_unused]] double Smooth(double t) {
			return t * t * t * (t * (t * 6.0 - 15.0) + 10.0);
		}
		[[maybe_unused]] double Step(double from, double to, double at) {
			const double t = std::clamp((at - from) / (to - from), 0.0, 1.0);
			return t * t * (3.0 - 2.0 * t);
		}

		// Gradient noise, about -1 to 1, a hill or a hollow to a unit.
		[[maybe_unused]] double Noise(uint64_t seed, double x, double z) {
			const double lowX = std::floor(x), lowZ = std::floor(z);
			const auto cellX = int64_t(lowX), cellZ = int64_t(lowZ);
			const double u = x - lowX, v = z - lowZ;
			const auto corner = [&](int right, int up) {
				const uint64_t hash = Hash(seed, cellX + right, cellZ + up);
				return Part(hash, 0) * (u - right) + Part(hash, 24) * (v - up);
			};
			const double across = Smooth(u);
			return Mix(Mix(corner(0, 0), corner(1, 0), across),
					   Mix(corner(0, 1), corner(1, 1), across),
					   Smooth(v)) *
				   1.6;
		}

		// Octaves of it, each turned, so the lattice does not show.
		//
		// @param wave Metres of the widest one.
		[[maybe_unused]] double Rolling(uint64_t seed, double x, double z, double wave, int octaves) {
			double sum = 0.0, total = 0.0, height = 1.0, atX = x / wave, atZ = z / wave;
			for (int octave = 0; octave < octaves; ++octave) {
				sum += height * Noise(seed + uint64_t(octave) * 0xa0761d6478bd642full, atX, atZ);
				total += height;
				height *= 0.5;
				const double turned = (atX * 0.8 - atZ * 0.6) * 2.03;
				atZ = (atX * 0.6 + atZ * 0.8) * 2.03;
				atX = turned;
			}
			return sum / total;
		}

		// Furrows that run along `along`: waves across it, one patch of them round each
		// lattice point, joined by how near each is.
		struct Furrow {
			double Height, X, Z;
		};
		[[maybe_unused]] Furrow Furrows(uint64_t seed, double x, double z, double alongX, double alongZ) {
			constexpr double TURN = 2.0 * std::numbers::pi;
			// How far a patch is off the middle of its cell, and the square of how far
			// it reaches. A patch two cells away is never in reach, or it would come
			// in with a step, and one is always near enough.
			constexpr double JITTER = 0.25, REACH_SQUARED = (1.5 - JITTER) * (1.5 - JITTER);
			const double acrossX = -alongZ, acrossZ = alongX;
			const double lowX = std::floor(x), lowZ = std::floor(z);
			Furrow sum{};
			double total = 0.0;
			for (int up = -1; up <= 1; ++up)
				for (int right = -1; right <= 1; ++right) {
					const uint64_t hash = Hash(seed, int64_t(lowX) + right, int64_t(lowZ) + up);
					const double fromX = x - lowX - right - 0.5 - Part(hash, 0) * JITTER;
					const double fromZ = z - lowZ - up - 0.5 - Part(hash, 24) * JITTER;
					const double left = std::max(1.0 - (fromX * fromX + fromZ * fromZ) / REACH_SQUARED, 0.0);
					if (left <= 0.0) continue;
					const double weight = left * left * left;
					const Wave wave = WaveOf(fromX * acrossX + fromZ * acrossZ);
					const double slope = -wave.Sine * TURN * weight;
					sum.Height += wave.Cosine * weight;
					sum.X += slope * acrossX;
					sum.Z += slope * acrossZ;
					total += weight;
				}
			return {sum.Height / total, sum.X / total, sum.Z / total};
		}
	}
}
