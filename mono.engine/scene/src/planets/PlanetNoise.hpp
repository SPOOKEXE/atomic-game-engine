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
		// `std::floor`, which is a call on the oldest machines we build for.
		[[maybe_unused]] double Floor(double x) {
			const auto whole = double(int64_t(x));
			return whole - (x < whole ? 1.0 : 0.0);
		}
		[[maybe_unused]] uint64_t Hash(uint64_t seed, int64_t x, int64_t y, int64_t z) {
			return Mix(
				seed + uint64_t(x) * 0x9e3779b97f4a7c15ull + uint64_t(y) * 0xa0761d6478bd642full +
				uint64_t(z) * 0xc2b2ae3d27d4eb4full
			);
		}

		// Gradient noise, about -1 to 1, a hill or a hollow to a unit.
		[[maybe_unused]] double Noise(uint64_t seed, double x, double y, double z) {
			const double lowX = Floor(x), lowY = Floor(y), lowZ = Floor(z);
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

		// Three of it for little more than one, as a way to move a place by.
		[[maybe_unused]] std::array<double, 3> Noises(uint64_t seed, double x, double y, double z) {
			const double lowX = Floor(x), lowY = Floor(y), lowZ = Floor(z);
			const auto cellX = int64_t(lowX), cellY = int64_t(lowY), cellZ = int64_t(lowZ);
			const double u = x - lowX, v = y - lowY, w = z - lowZ;
			const double shareX = Smooth(u), shareY = Smooth(v), shareZ = Smooth(w);
			std::array<double, 3> sum{};
			for (int corner = 0; corner < 8; ++corner) {
				const int right = corner & 1, up = corner >> 1 & 1, on = corner >> 2;
				const double weight = (right != 0 ? shareX : 1.0 - shareX) *
									  (up != 0 ? shareY : 1.0 - shareY) * (on != 0 ? shareZ : 1.0 - shareZ);
				const uint64_t hash = Hash(seed, cellX + right, cellY + up, cellZ + on);
				const double a = Part(hash, 0), b = Part(hash, 21), c = Part(hash, 42);
				const double alongX = u - right, alongY = v - up, alongZ = w - on;
				sum[0] += weight * (a * alongX + b * alongY + c * alongZ);
				sum[1] += weight * (b * alongX + c * alongY - a * alongZ);
				sum[2] += weight * (c * alongX - a * alongY + b * alongZ);
			}
			return {sum[0] * 1.4, sum[1] * 1.4, sum[2] * 1.4};
		}

		// A place of the map pushed about by less than a cell, or its shores and borders would
		// be as smooth as the map between its cells.
		//
		// @param seed  `PlacesSeed`.
		// @param cells How many of the map lie on the length of the radius.
		[[maybe_unused]] std::array<double, 3>
		Wavered(uint64_t seed, const std::array<double, 3> &way, double cells) {
			std::array<double, 3> out = way;
			double wave = 1.9, far = 0.75;
			for (uint64_t octave = 0; octave < 2; ++octave, wave *= 0.43, far *= 0.4) {
				const double by = cells / wave;
				const std::array<double, 3> off =
					Noises(seed + octave, way[0] * by, way[1] * by, way[2] * by);
				for (size_t axis = 0; axis < 3; ++axis)
					out[axis] += off[axis] * (far / cells);
			}
			const double one = 1.0 / std::sqrt(out[0] * out[0] + out[1] * out[1] + out[2] * out[2]);
			return {out[0] * one, out[1] * one, out[2] * one};
		}
		// @param seed Of the planet.
		[[maybe_unused]] uint64_t PlacesSeed(uint32_t seed) {
			return Mix(uint64_t(seed) + 3) + 5;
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

		// About the sine of some whole turns, to a thousandth, with no branch to guess.
		[[maybe_unused]] double Round(double turns) {
			const double off = turns - Floor(turns + 0.5);
			const double arch = off * (8.0 - 16.0 * std::abs(off));
			return arch * (0.775 + 0.225 * std::abs(arch));
		}

		// `Furrows` on a ball: waves across `across`, which is of length one and lies along the
		// ground, moved by a part of a wave round each lattice point. The way `across` and its
		// opposite give the same height, for a fold has no front.
		struct Fold {
			// -1 to 1, and a quarter of a wave behind it.
			double Height, Behind;
			// How it rises, along `across`.
			double Rise;
		};
		// @param at In units of `patch` waves.
		[[maybe_unused]] Fold Folds(
			uint64_t seed, const std::array<double, 3> &at, const std::array<double, 3> &across, double patch
		) {
			const double lowX = Floor(at[0]), lowY = Floor(at[1]), lowZ = Floor(at[2]);
			const auto cellX = int64_t(lowX), cellY = int64_t(lowY), cellZ = int64_t(lowZ);
			const double u = at[0] - lowX, v = at[1] - lowY, w = at[2] - lowZ;
			const double shareX = Smooth(u), shareY = Smooth(v), shareZ = Smooth(w);
			double cosines = 0.0, sines = 0.0;
			for (int corner = 0; corner < 8; ++corner) {
				const int right = corner & 1, up = corner >> 1 & 1, on = corner >> 2;
				const double weight = (right != 0 ? shareX : 1.0 - shareX) *
									  (up != 0 ? shareY : 1.0 - shareY) * (on != 0 ? shareZ : 1.0 - shareZ);
				const uint64_t hash = Hash(seed, cellX + right, cellY + up, cellZ + on);
				const double along = (u - right - 0.35 * Part(hash, 0)) * across[0] +
									 (v - up - 0.35 * Part(hash, 21)) * across[1] +
									 (w - on - 0.35 * Part(hash, 42)) * across[2];
				const double turns = along * patch;
				cosines += weight * Round(turns + 0.25), sines += weight * Round(turns);
			}
			return {cosines, sines, -2.0 * std::numbers::pi * sines};
		}
	}
}
