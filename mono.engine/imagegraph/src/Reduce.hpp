#pragma once

// The down-filters of image.reduce, mirrored in float by resources/shaders/imagegraph-nodes.glsl.

#include "Surface.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace engine::imagegraph::detail {
	inline double DecodeSrgb(double value) {
		return value <= 0.04045 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4);
	}
	inline double EncodeSrgb(double value) {
		value = std::clamp(value, 0.0, 1.0);
		return value <= 0.0031308 ? value * 12.92 : 1.055 * std::pow(value, 1 / 2.4) - 0.055;
	}
	// What averaging unit normals to `length` adds to a squared GGX or Beckmann alpha: twice the
	// variance of their slopes, from a von Mises-Fisher lobe fitted to the length. The first
	// 0.00002 is the rounding of an eight bit normal map and does not count.
	inline double LostVariance(double length) {
		if (length >= 1) return 0;
		const double lost = 2 * (1 - length * length) / std::max(length * (3 - length * length), 1e-6);
		return std::max(lost - 2e-5, 0.0);
	}

	// One output pixel and the share of its block at or above the cutout's threshold.
	struct ReducedBlock {
		Pixel Value{};
		double Covered = 0;
	};
	template <class I>
	ReducedBlock ReduceBlock(
		const I &image, const I *normals, const Reduce &node, uint32_t x, uint32_t y, uint32_t w, uint32_t h
	) {
		const auto range = [](uint32_t at, uint32_t from, uint32_t to) {
			const uint32_t first = at * from / to;
			return std::array<uint32_t, 2>{first, std::max(first + 1, (at + 1) * from / to)};
		};
		const auto columns = range(x, image.Width, w), rows = range(y, image.Height, h);
		const bool colour = node.Map == ReduceMap::Colour || node.Map == ReduceMap::Cutout;
		Pixel total{}, flat{};
		Vector direction{};
		double weight = 0, covered = 0;
		for (uint32_t row = rows[0]; row < rows[1]; ++row)
			for (uint32_t column = columns[0]; column < columns[1]; ++column) {
				Pixel pixel = At(image, column, row);
				if (pixel[3] >= node.Threshold * 255.0) ++covered;
				if (colour)
					for (size_t channel = 0; channel < 3; ++channel) {
						const double linear = DecodeSrgb(pixel[channel] / 255.0);
						total[channel] += linear * pixel[3];
						flat[channel] += linear;
					}
				else if (node.Map == ReduceMap::Normal) {
					const Vector unit = Unit(DecodeNormal(pixel));
					for (size_t axis = 0; axis < 3; ++axis)
						direction[axis] += unit[axis];
				} else
					for (size_t channel = 0; channel < 4; ++channel)
						if (node.Map == ReduceMap::Roughness && (node.Channels & (1u << channel)))
							total[channel] += std::pow(pixel[channel] / 255.0, 4);
						else
							total[channel] += pixel[channel];
				if (node.Map == ReduceMap::Roughness && normals != nullptr) {
					const Vector unit = Unit(DecodeNormal(At(*normals, column, row)));
					for (size_t axis = 0; axis < 3; ++axis)
						direction[axis] += unit[axis];
				}
				if (node.Map != ReduceMap::Data && node.Map != ReduceMap::Roughness) total[3] += pixel[3];
				++weight;
			}
		ReducedBlock out;
		out.Covered = covered / weight;
		for (size_t channel = 0; channel < 4; ++channel)
			out.Value[channel] = total[channel] / weight;
		if (colour)
			// Colour under transparent pixels does not bleed in, unless there is nothing else.
			for (size_t channel = 0; channel < 3; ++channel)
				out.Value[channel] =
					EncodeSrgb(total[3] > 0 ? total[channel] / total[3] : flat[channel] / weight) * 255.0;
		else if (node.Map == ReduceMap::Normal) {
			const Vector unit = Unit({direction[0] / weight, direction[1] / weight, direction[2] / weight});
			for (size_t axis = 0; axis < 3; ++axis)
				out.Value[axis] = (unit[axis] * 0.5 + 0.5) * 255.0;
		} else if (node.Map == ReduceMap::Roughness) {
			const double lost =
				normals == nullptr ? 0 : LostVariance(std::sqrt(Dot(direction, direction)) / weight);
			for (size_t channel = 0; channel < 4; ++channel)
				if (node.Channels & (1u << channel))
					out.Value[channel] = std::pow(std::min(out.Value[channel] + lost, 1.0), 0.25) * 255.0;
		}
		return out;
	}

	// Filters a whole image. A cutout keeps, in each tile of 8 by 8 output pixels, as many
	// pixels at or above the threshold as the input had share, taking the most opaque first.
	template <class I> void ReduceImage(const I &image, const I *normals, const Reduce &node, I &out) {
		constexpr uint32_t TILE = 8;
		std::array<ReducedBlock, TILE * TILE> tile{};
		const double threshold = node.Threshold * 255.0;
		for (uint32_t top = 0; top < out.Height; top += TILE)
			for (uint32_t left = 0; left < out.Width; left += TILE) {
				const uint32_t width = std::min(TILE, out.Width - left),
							   height = std::min(TILE, out.Height - top);
				double share = 0;
				for (uint32_t index = 0; index < TILE * TILE; ++index) {
					const uint32_t x = index % TILE, y = index / TILE;
					if (x >= width || y >= height) continue;
					tile[index] = ReduceBlock(image, normals, node, left + x, top + y, out.Width, out.Height);
					tile[index].Value[3] = std::floor(tile[index].Value[3] * 257.0 + 0.5) / 257.0;
					share += tile[index].Covered;
				}
				const double kept = std::floor(share + 0.5);
				for (uint32_t index = 0; index < TILE * TILE; ++index) {
					const uint32_t x = index % TILE, y = index / TILE;
					if (x >= width || y >= height) continue;
					Pixel pixel = tile[index].Value;
					if (node.Map == ReduceMap::Cutout) {
						double rank = 0;
						for (uint32_t other = 0; other < TILE * TILE; ++other)
							if (other % TILE < width && other / TILE < height &&
								(tile[other].Value[3] > pixel[3] ||
								 (tile[other].Value[3] == pixel[3] && other < index)))
								++rank;
						// One whole step to either side, so storage cannot move it across.
						pixel[3] = rank < kept ? std::max(pixel[3], std::min(threshold + 1, 255.0))
											   : std::min(pixel[3], std::max(threshold - 1, 0.0));
					}
					Put(out, left + x, top + y, pixel);
				}
			}
	}
}
