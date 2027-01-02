#pragma once

// image.scatter: copies of a stamp over a canvas that tiles. Scattered in
// resources/shaders/imagegraph-nodes.glsl does the same from the pixel's side, in float.

#include "Execution.hpp"
#include "Patterns.hpp"
#include "Pixels.hpp"

#include <engine/imagegraph/Document.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>
#include <vector>

namespace engine::imagegraph::detail {
	// Where one copy lies. Every number is drawn from its cell and its place in it.
	struct ScatterCopy {
		// Middle and sides, in cells.
		double X = 0, Y = 0, SizeX = 0, SizeY = 0;
		// Direction of the stamp's X on the canvas.
		double Cosine = 1, Sine = 0;
		// Height of the copy, and what it gains from the middle to each edge.
		double Level = 0, LeanX = 0, LeanY = 0;
		// Chance drawn against the density.
		double Chance = 0;
		// The copy's own number. It also decides between two copies of one height.
		uint32_t Number = 0;
	};
	// The next number of a copy's chain, in [0, 1).
	inline double Draw(uint32_t &hash) {
		hash = Mix(hash + 0x9e3779b9u);
		return Unit(hash);
	}
	// Reads the next copy of cell (column, row), whose chain `hash` starts as ScatterStart.
	inline ScatterCopy NextCopy(const Scatter &node, int64_t column, int64_t row, uint32_t &hash) {
		ScatterCopy copy;
		copy.X = double(column) + Draw(hash);
		copy.Y = double(row) + Draw(hash);
		copy.SizeX = node.SizeX * (1 - node.SizeRandom * Draw(hash));
		copy.SizeY = node.SizeY * (1 - node.SizeRandom * Draw(hash));
		const double degrees =
			std::remainder(node.Degrees, 360.0) + node.DegreesRandom * (Draw(hash) * 2 - 1);
		copy.Cosine = std::cos(degrees * std::numbers::pi / 180.0);
		copy.Sine = std::sin(degrees * std::numbers::pi / 180.0);
		copy.Level = node.Depth * Draw(hash);
		copy.LeanX = node.Lean * (Draw(hash) * 2 - 1);
		copy.LeanY = node.Lean * (Draw(hash) * 2 - 1);
		copy.Chance = Draw(hash);
		(void)Draw(hash);
		copy.Number = hash;
		return copy;
	}
	inline uint32_t ScatterStart(const Scatter &node, int64_t column, int64_t row) {
		return Lattice(Wrap(column, node.Cells), Wrap(row, node.Cells), node.Seed);
	}

	// Lays each copy once and touches only the pixels it can cover, so the time follows the area
	// the copies cover and not how many could reach a pixel.
	template <class I> void ScatterImage(const I &stamp, const I *density, const Scatter &node, I &output) {
		const double acrossX = double(node.Cells) / output.Width,
					 acrossY = double(node.Cells) / output.Height;
		std::vector<double> heights(
			size_t(output.Width) * output.Height, -std::numeric_limits<double>::infinity()
		);
		std::vector<uint32_t> numbers(heights.size());
		const imagegraph::Lookup sampling{};
		for (int64_t row = 0; row < node.Cells; ++row)
			for (int64_t column = 0; column < node.Cells; ++column) {
				uint32_t hash = ScatterStart(node, column, row);
				for (uint32_t index = 0; index < node.Copies; ++index) {
					const ScatterCopy copy = NextCopy(node, column, row, hash);
					if (density != nullptr) {
						const Pixel chance =
							At(*density,
							   int64_t(copy.X / node.Cells * density->Width),
							   int64_t(copy.Y / node.Cells * density->Height),
							   true);
						if (copy.Chance >= chance[0] / 255.0) continue;
					}
					const double wide =
						0.5 * (std::abs(copy.Cosine) * copy.SizeX + std::abs(copy.Sine) * copy.SizeY);
					const double high =
						0.5 * (std::abs(copy.Sine) * copy.SizeX + std::abs(copy.Cosine) * copy.SizeY);
					const auto left = int64_t(std::floor((copy.X - wide) / acrossX));
					const auto right = int64_t(std::ceil((copy.X + wide) / acrossX));
					const auto top = int64_t(std::floor((copy.Y - high) / acrossY));
					const auto bottom = int64_t(std::ceil((copy.Y + high) / acrossY));
					for (int64_t y = top; y <= bottom; ++y)
						for (int64_t x = left; x <= right; ++x) {
							const double dx = (double(x) + 0.5) * acrossX - copy.X;
							const double dy = (double(y) + 0.5) * acrossY - copy.Y;
							const double u = (copy.Cosine * dx + copy.Sine * dy) / copy.SizeX;
							const double v = (-copy.Sine * dx + copy.Cosine * dy) / copy.SizeY;
							if (std::abs(u) > 0.5 || std::abs(v) > 0.5) continue;
							const Pixel pixel = Lookup(stamp, u + 0.5, v + 0.5, sampling);
							if (pixel[3] < 127.5) continue;
							const double height = copy.Level + (1 - node.Depth) * pixel[0] / 255.0 +
												  2 * (copy.LeanX * u + copy.LeanY * v);
							const auto atX = uint32_t(Wrap(x, output.Width)),
									   atY = uint32_t(Wrap(y, output.Height));
							const size_t at = size_t(atY) * output.Width + atX;
							if (height < heights[at] || (height == heights[at] && copy.Number <= numbers[at]))
								continue;
							heights[at] = height;
							numbers[at] = copy.Number;
							Put(
								output, atX, atY, {height * 255.0, pixel[1], Unit(copy.Number) * 255.0, 255.0}
							);
						}
				}
			}
	}
}
