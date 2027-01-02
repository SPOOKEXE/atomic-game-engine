#pragma once

// Noise made of waves that are scattered over cells: gabor noise adds them up, and phasor noise keeps
// only the phase of their sum. A wave reaches one cell, so nine cells matter to a pixel, and its
// neighbours look at the same nine. Each cell's waves are therefore worked out once and kept.
// imagegraph-nodes.glsl mirrors this in float, without the keeping.

#include "Patterns.hpp"

#include <engine/imagegraph/Document.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <vector>

namespace engine::imagegraph::detail {
	// One wave: its place in its cell, its phase in turns, and what the noise adds to it.
	struct ScatteredWave {
		double X, Y, Phase;
		// Gabor noise only.
		double Weight;
		// Phasor noise only: the direction, which costs too much to work out for a wave no pixel is near.
		double Cosine, Sine;
		bool Turned;
	};

	// The waves of the cells looked at last. A cell has one slot it can be in, and the next cell for that
	// slot takes it, so a canvas of a million cells needs no more memory than one of a thousand.
	class WaveCells {
	  public:
		// `cells` is how many the canvas holds along a side.
		WaveCells(uint32_t impulses, double cells, uint32_t seed, int64_t period)
			: Impulses(impulses), Seed(seed), Period(period),
			  Side(std::bit_ceil(uint32_t(std::clamp(cells + 3, 1.0, double(MAXIMUM_SIDE))))),
			  Kept(size_t(Side) * Side), Waves(Kept.size() * impulses) {}

		// Calls `add(wave, cellX, cellY, dx, dy, r2)` for every wave that reaches (x, y), which lies (dx, dy)
		// from it. `weighted` says whether a wave has a weight of its own.
		template <class Add> void Near(double x, double y, bool weighted, const Add &add) {
			const double fx = std::floor(x), fy = std::floor(y);
			const auto cx = static_cast<int64_t>(fx), cy = static_cast<int64_t>(fy);
			for (int64_t j = -1; j <= 1; ++j)
				for (int64_t i = -1; i <= 1; ++i) {
					ScatteredWave *waves = Cell(cx + i, cy + j, weighted);
					for (uint32_t impulse = 0; impulse < Impulses; ++impulse) {
						ScatteredWave &wave = waves[impulse];
						const double dx = x - fx - i - wave.X, dy = y - fy - j - wave.Y;
						const double r2 = dx * dx + dy * dy;
						if (r2 < 1) add(wave, cx + i, cy + j, dx, dy, r2);
					}
				}
		}

	  private:
		static constexpr uint32_t MAXIMUM_SIDE = 32;
		struct Slot {
			int64_t X = 0, Y = 0;
			bool Filled = false;
		};

		ScatteredWave *Cell(int64_t x, int64_t y, bool weighted) {
			const size_t index = (size_t(y) & (Side - 1)) * Side + (size_t(x) & (Side - 1));
			ScatteredWave *waves = &Waves[index * Impulses];
			Slot &slot = Kept[index];
			if (slot.Filled && slot.X == x && slot.Y == y) return waves;
			slot = {x, y, true};
			uint32_t hash = Lattice(Wrap(x, Period), Wrap(y, Period), Seed);
			for (uint32_t impulse = 0; impulse < Impulses; ++impulse) {
				ScatteredWave &wave = waves[impulse];
				wave.Turned = false;
				hash = Mix(hash + 0x9e3779b9u);
				wave.X = Unit(hash);
				hash = Mix(hash);
				wave.Y = Unit(hash);
				hash = Mix(hash);
				if (weighted) {
					wave.Weight = Unit(hash) * 2 - 1;
					hash = Mix(hash);
				}
				wave.Phase = Unit(hash);
			}
			return waves;
		}

		uint32_t Impulses, Seed;
		int64_t Period;
		uint32_t Side;
		std::vector<Slot> Kept;
		std::vector<ScatteredWave> Waves;
	};

	// How far a wave has faded at the squared distance `r2` from it.
	inline double WaveWindow(double r2, double falloff) {
		return (1 - r2) * (1 - r2) * std::exp(-falloff * r2);
	}

	// Sparse-convolution Gabor noise: every cell scatters weighted sinusoids sharing one direction, each
	// faded out within one cell. Mapped so 0.5 is neutral and three standard deviations span [0, 1].
	class GaborField {
	  public:
		explicit GaborField(const Noise &noise)
			: Node(noise), Falloff(std::numbers::pi * noise.Bandwidth * noise.Bandwidth),
			  // Variance: impulses per cell, a third for the weight, a half for the phase, and
			  // about 1 / (2 b^2 + 1.6) for the squared window's area.
			  Deviation(std::sqrt(noise.Impulses / 6.0 / (2 * noise.Bandwidth * noise.Bandwidth + 1.6))) {
			const double radians = std::remainder(noise.Degrees, 360.0) * std::numbers::pi / 180.0;
			Cosine = std::cos(radians);
			Sine = std::sin(radians);
			double frequency = 1;
			for (uint32_t octave = 0; octave < noise.Octaves; ++octave) {
				const double cells = noise.Scale * frequency;
				Octaves.emplace_back(
					noise.Impulses,
					cells,
					noise.Seed + octave * 0x9e3779b9u,
					noise.Seamless ? SeamlessCells(cells) : 0
				);
				frequency *= noise.Lacunarity;
			}
		}
		// The noise at normalized (u, v).
		double At(double u, double v) {
			double sum = 0, amplitude = 1, norm = 0, frequency = 1;
			for (WaveCells &octave : Octaves) {
				double x = u * Node.Scale * frequency, y = v * Node.Scale * frequency;
				if (Node.Seamless) {
					const auto period = double(SeamlessCells(Node.Scale * frequency));
					x = u * period;
					y = v * period;
				}
				sum += amplitude * Octave(octave, x, y);
				norm += amplitude;
				amplitude *= Node.Gain;
				frequency *= Node.Lacunarity;
			}
			return norm > 0 ? sum / norm : 0;
		}

	  private:
		double Octave(WaveCells &cells, double x, double y) const {
			double sum = 0;
			cells.Near(
				x,
				y,
				true,
				[&](const ScatteredWave &wave, int64_t, int64_t, double dx, double dy, double r2) {
					sum +=
						wave.Weight * WaveWindow(r2, Falloff) *
						std::cos(
							2 * std::numbers::pi * (Node.Frequency * (dx * Cosine + dy * Sine) + wave.Phase)
						);
				}
			);
			return 0.5 + sum / (6 * Deviation);
		}

		const Noise &Node;
		double Falloff, Deviation, Cosine, Sine;
		std::vector<WaveCells> Octaves;
	};

	// Phasor noise: the waves round a place are added up as complex numbers, and the angle of the sum is
	// where in a ridge the place lies.
	class PhasorField {
	  public:
		explicit PhasorField(const Phasor &node)
			: Node(node), Turns(node.Seamless ? SeamlessCells(node.TurnScale) : 0),
			  Cells(node.Seamless ? double(SeamlessCells(node.Scale)) : node.Scale),
			  TurnCells((node.Seamless ? double(Turns) : node.TurnScale) / Cells),
			  Degrees(std::remainder(node.Degrees, 360.0)),
			  Falloff(std::numbers::pi * node.Bandwidth * node.Bandwidth),
			  Waves(node.Impulses, Cells, node.Seed, node.Seamless ? SeamlessCells(node.Scale) : 0) {}
		// The noise at normalized (u, v).
		double At(double u, double v) {
			double along = 0, across = 0;
			Waves.Near(
				u * Cells,
				v * Cells,
				false,
				[&](ScatteredWave &wave, int64_t x, int64_t y, double dx, double dy, double r2) {
					if (!wave.Turned) Turn(wave, x, y);
					const double window = WaveWindow(r2, Falloff);
					const double angle = 2 * std::numbers::pi *
										 (Node.Frequency * (dx * wave.Cosine + dy * wave.Sine) + wave.Phase);
					along += window * std::cos(angle);
					across += window * std::sin(angle);
				}
			);
			return Profiled(Node.Profile, std::atan2(across, along) / (2 * std::numbers::pi));
		}

	  private:
		// Gives a wave of cell (x, y) its direction, which the noise at the wave's own place turns.
		void Turn(ScatteredWave &wave, int64_t x, int64_t y) const {
			double radians = Degrees;
			if (Node.Turn > 0)
				radians += Node.Turn * (2 * LatticeNoise(
												NoiseType::Gradient,
												(double(x) + wave.X) * TurnCells,
												(double(y) + wave.Y) * TurnCells,
												Node.Seed ^ 0x5bd1e995u,
												Turns
											) -
										1);
			radians *= std::numbers::pi / 180.0;
			wave.Cosine = std::cos(radians);
			wave.Sine = std::sin(radians);
			wave.Turned = true;
		}

		const Phasor &Node;
		int64_t Turns;
		double Cells, TurnCells, Degrees, Falloff;
		WaveCells Waves;
	};
}
