#pragma once

// Deterministic procedural patterns shared by CPU evaluation. Integer hashing keeps a
// seed's lattice identical on every platform; imagegraph.comp mirrors these in float.

#include <engine/imagegraph/Document.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>

namespace engine::imagegraph::detail {
	inline uint32_t Mix(uint32_t x) {
		x ^= x >> 16;
		x *= 0x7feb352du;
		x ^= x >> 15;
		x *= 0x846ca68bu;
		x ^= x >> 16;
		return x;
	}
	inline uint32_t Lattice(int64_t x, int64_t y, uint32_t seed) {
		return Mix(static_cast<uint32_t>(x) ^ Mix(static_cast<uint32_t>(y) ^ Mix(seed)));
	}
	inline double Unit(uint32_t hash) {
		return hash * (1.0 / 4294967296.0);
	}
	inline double Fade(double t) {
		return t * t * t * (t * (t * 6 - 15) + 10);
	}
	inline double Lerp(double a, double b, double t) {
		return a + (b - a) * t;
	}
	// A lattice index wrapped into [0, period), which repeats the lattice
	// every `period` cells; 0 leaves it unwrapped.
	inline int64_t Wrap(int64_t index, int64_t period) {
		if (period <= 0) return index;
		const int64_t rest = index % period;
		return rest < 0 ? rest + period : rest;
	}
	// The whole number of cells a seamless pattern of `cells` per extent repeats over.
	inline int64_t SeamlessCells(double cells) {
		return std::max<int64_t>(1, std::llround(cells));
	}
	inline double LatticeNoise(NoiseType type, double x, double y, uint32_t seed, int64_t period = 0) {
		const double fx = std::floor(x), fy = std::floor(y);
		const auto ix = static_cast<int64_t>(fx), iy = static_cast<int64_t>(fy);
		const double tx = x - fx, ty = y - fy;
		const auto corner = [&](int64_t dx, int64_t dy) {
			const uint32_t hash = Lattice(Wrap(ix + dx, period), Wrap(iy + dy, period), seed);
			if (type == NoiseType::Value) return Unit(hash);
			const double angle = Unit(hash) * 2 * std::numbers::pi;
			return std::cos(angle) * (tx - dx) + std::sin(angle) * (ty - dy);
		};
		const double u = Fade(tx), v = Fade(ty);
		const double value =
			Lerp(Lerp(corner(0, 0), corner(1, 0), u), Lerp(corner(0, 1), corner(1, 1), u), v);
		// Gradient noise spans about +-sqrt(0.5); map it onto [0, 1].
		return type == NoiseType::Value ? value : 0.5 + value * std::numbers::sqrt2 * 0.5;
	}
	inline double Fractal(
		NoiseType type, double x, double y, uint32_t octaves, double lacunarity, double gain, uint32_t seed
	) {
		double sum = 0, amplitude = 1, norm = 0, frequency = 1;
		for (uint32_t octave = 0; octave < octaves; ++octave) {
			sum += amplitude * LatticeNoise(type, x * frequency, y * frequency, seed + octave * 0x9e3779b9u);
			norm += amplitude;
			amplitude *= gain;
			frequency *= lacunarity;
		}
		return norm > 0 ? sum / norm : 0;
	}

	// Seamless noise at normalized (u, v): each octave's lattice has a whole
	// number of cells across the extent and wraps there.
	inline double SeamlessNoiseAt(const Noise &noise, double u, double v) {
		double sum = 0, amplitude = 1, norm = 0, frequency = 1;
		for (uint32_t octave = 0; octave < noise.Octaves; ++octave) {
			const uint32_t seed = noise.Seed + octave * 0x9e3779b9u;
			const int64_t period = SeamlessCells(noise.Scale * frequency);
			const double x = u * double(period), y = v * double(period);
			sum += amplitude * LatticeNoise(noise.Type, x, y, seed, period);
			norm += amplitude;
			amplitude *= noise.Gain;
			frequency *= noise.Lacunarity;
		}
		return norm > 0 ? sum / norm : 0;
	}
	// Value or gradient noise at normalized (u, v). GaborField gives gabor noise.
	inline double NoiseAt(const Noise &noise, double u, double v) {
		if (noise.Seamless) return SeamlessNoiseAt(noise, u, v);
		return Fractal(
			noise.Type,
			u * noise.Scale,
			v * noise.Scale,
			noise.Octaves,
			noise.Lacunarity,
			noise.Gain,
			noise.Seed
		);
	}

	struct CellDistances {
		double F1 = 0, F2 = 0, Edge = 0, Cell = 0;
	};
	// The feature point in cell (x, y), within it; `period` wraps the cell
	// index as Wrap does, so a seamless set repeats its points.
	inline void CellPoint(
		int64_t x, int64_t y, double randomness, uint32_t seed, double &px, double &py, int64_t period = 0
	) {
		const uint32_t hash = Lattice(Wrap(x, period), Wrap(y, period), seed);
		px = 0.5 + (Unit(hash) - 0.5) * randomness;
		py = 0.5 + (Unit(Mix(hash)) - 0.5) * randomness;
	}
	inline CellDistances
	Cells(double x, double y, double randomness, uint32_t seed, bool edge, int64_t period = 0) {
		const double fx = std::floor(x), fy = std::floor(y);
		const auto cx = static_cast<int64_t>(fx), cy = static_cast<int64_t>(fy);
		const double ox = x - fx, oy = y - fy;
		CellDistances result{std::numeric_limits<double>::max(), std::numeric_limits<double>::max(), 0, 0};
		int64_t bestX = 0, bestY = 0;
		double nearX = 0, nearY = 0;
		for (int64_t j = -1; j <= 1; ++j)
			for (int64_t i = -1; i <= 1; ++i) {
				double px, py;
				CellPoint(cx + i, cy + j, randomness, seed, px, py, period);
				const double dx = i + px - ox, dy = j + py - oy;
				const double distance = std::sqrt(dx * dx + dy * dy);
				if (distance < result.F1) {
					result.F2 = result.F1;
					result.F1 = distance;
					bestX = i;
					bestY = j;
					nearX = dx;
					nearY = dy;
				} else if (distance < result.F2)
					result.F2 = distance;
			}
		result.Cell =
			Unit(Mix(Lattice(Wrap(cx + bestX, period), Wrap(cy + bestY, period), seed) ^ 0x68bc21ebu));
		if (edge) {
			result.Edge = std::numeric_limits<double>::max();
			for (int64_t j = -2; j <= 2; ++j)
				for (int64_t i = -2; i <= 2; ++i) {
					if (i == bestX && j == bestY) continue;
					double px, py;
					CellPoint(cx + i, cy + j, randomness, seed, px, py, period);
					const double dx = i + px - ox, dy = j + py - oy;
					const double ex = dx - nearX, ey = dy - nearY;
					const double length = std::sqrt(ex * ex + ey * ey);
					if (length < 1e-9) continue;
					result.Edge =
						std::min(result.Edge, (0.5 * (nearX + dx) * ex + 0.5 * (nearY + dy) * ey) / length);
				}
		}
		return result;
	}
	// One period of a wave, at `d` periods.
	inline double Profiled(WaveProfile profile, double d) {
		const double fraction = d - std::floor(d);
		switch (profile) {
		case WaveProfile::Sine:
			return 0.5 - 0.5 * std::cos(2 * std::numbers::pi * d);
		case WaveProfile::Saw:
			return fraction;
		case WaveProfile::Triangle:
			return 1 - std::abs(2 * fraction - 1);
		}
		return 0;
	}
	inline double WaveAt(const Wave &wave, double u, double v) {
		double d;
		if (wave.Type == WaveType::Bands) {
			const double radians = std::remainder(wave.Degrees, 360.0) * std::numbers::pi / 180.0;
			d = (u * std::cos(radians) + v * std::sin(radians)) * wave.Scale;
		} else
			d = std::hypot(u - 0.5, v - 0.5) * wave.Scale;
		if (wave.Distortion != 0)
			d += wave.Distortion * (Fractal(
										NoiseType::Value,
										u * wave.DetailScale,
										v * wave.DetailScale,
										wave.Detail,
										2,
										0.5,
										wave.Seed
									) * 2 -
									1);
		d += wave.Phase;
		return Profiled(wave.Profile, d);
	}
}
