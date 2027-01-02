#pragma once

// A whole canvas of lattice noise, with the bytes NoiseAt gives pixel by pixel. Neighbours share
// their lattice corners, so a corner's sine and cosine are worked out once for each row of cells
// and not four times for each pixel.

#include "Patterns.hpp"
#include "Pixels.hpp"

#include <engine/imagegraph/Document.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <vector>

namespace engine::imagegraph::detail {
	// One octave of the noise, walked down the canvas a row at a time.
	class NoiseOctave {
	  public:
		// `cells` is how many the canvas holds, and `period` after how many the lattice repeats, or 0.
		NoiseOctave(
			NoiseType type, uint32_t width, double scale, double frequency, uint32_t seed, int64_t period
		)
			: Kind(type), Scale(scale), Frequency(frequency), Seed(seed), Period(period), Columns(width),
			  Above(width), Below(width) {
			for (uint32_t x = 0; x < width; ++x) {
				const double at = Along((x + 0.5) / width), cell = std::floor(at);
				Columns[x] = {int64_t(cell), at - cell, Fade(at - cell)};
			}
		}
		// Adds `amplitude` times the octave at every pixel of the row at normalized height `v`.
		void Add(double v, double amplitude, std::vector<double> &row) {
			const double at = Along(v), cell = std::floor(at), ty = at - cell, fade = Fade(ty);
			const auto wanted = int64_t(cell);
			if (!Filled || wanted != Row) {
				if (Filled && wanted == Row + 1)
					Above.swap(Below);
				else
					Fill(wanted, Above);
				Fill(wanted + 1, Below);
				Row = wanted;
				Filled = true;
			}
			for (size_t x = 0; x < row.size(); ++x) {
				const Column &column = Columns[x];
				const Corners &above = Above[x], &below = Below[x];
				if (Kind == NoiseType::Value) {
					row[x] += amplitude * Lerp(
											  Lerp(above.X[0], above.X[1], column.Fade),
											  Lerp(below.X[0], below.X[1], column.Fade),
											  fade
										  );
					continue;
				}
				const double left = column.Within, right = column.Within - 1;
				const double value = Lerp(
					Lerp(
						above.X[0] * left + above.Y[0] * ty, above.X[1] * right + above.Y[1] * ty, column.Fade
					),
					Lerp(
						below.X[0] * left + below.Y[0] * (ty - 1),
						below.X[1] * right + below.Y[1] * (ty - 1),
						column.Fade
					),
					fade
				);
				row[x] += amplitude * (0.5 + value * std::numbers::sqrt2 * 0.5);
			}
		}

	  private:
		// A pixel column: its cell, how far into it, and that eased.
		struct Column {
			int64_t Cell;
			double Within, Fade;
		};
		// What the left and the right corner of a cell hold: a direction, or a value in X.
		struct Corners {
			std::array<double, 2> X, Y;
		};
		// The place in the lattice of a normalized one. The order is NoiseAt's, or the last bit differs.
		double Along(double normalized) const {
			return Period > 0 ? normalized * double(Period) : normalized * Scale * Frequency;
		}
		void Fill(int64_t row, std::vector<Corners> &corners) const {
			for (size_t x = 0; x < corners.size(); ++x) {
				if (x > 0 && Columns[x].Cell == Columns[x - 1].Cell) {
					corners[x] = corners[x - 1];
					continue;
				}
				for (int64_t side = 0; side < 2; ++side) {
					const double unit =
						Unit(Lattice(Wrap(Columns[x].Cell + side, Period), Wrap(row, Period), Seed));
					const double angle = unit * 2 * std::numbers::pi;
					corners[x].X[size_t(side)] = Kind == NoiseType::Value ? unit : std::cos(angle);
					corners[x].Y[size_t(side)] = Kind == NoiseType::Value ? 0 : std::sin(angle);
				}
			}
		}

		NoiseType Kind;
		double Scale, Frequency;
		uint32_t Seed;
		int64_t Period;
		std::vector<Column> Columns;
		std::vector<Corners> Above, Below;
		int64_t Row = 0;
		bool Filled = false;
	};

	// Value and gradient noise. Gabor noise has no corners to share.
	template <class I> void NoiseImage(const Noise &noise, I &output) {
		std::vector<NoiseOctave> octaves;
		std::vector<double> amplitudes;
		double amplitude = 1, norm = 0, frequency = 1;
		for (uint32_t octave = 0; octave < noise.Octaves; ++octave) {
			octaves.emplace_back(
				noise.Type,
				output.Width,
				noise.Scale,
				frequency,
				noise.Seed + octave * 0x9e3779b9u,
				noise.Seamless ? SeamlessCells(noise.Scale * frequency) : 0
			);
			amplitudes.push_back(amplitude);
			norm += amplitude;
			amplitude *= noise.Gain;
			frequency *= noise.Lacunarity;
		}
		std::vector<double> row(output.Width);
		for (uint32_t y = 0; y < output.Height; ++y) {
			std::fill(row.begin(), row.end(), 0.0);
			for (size_t octave = 0; octave < octaves.size(); ++octave)
				octaves[octave].Add((y + 0.5) / output.Height, amplitudes[octave], row);
			for (uint32_t x = 0; x < output.Width; ++x) {
				const double grey = std::clamp(norm > 0 ? row[x] / norm : 0, 0.0, 1.0) * 255.0;
				Put(output, x, y, {grey, grey, grey, 255.0});
			}
		}
	}
}
