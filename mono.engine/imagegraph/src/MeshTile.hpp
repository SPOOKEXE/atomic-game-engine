#pragma once

// The walk every mesh-reading node shares: which pixels of a UDIM tile a mesh's triangles
// cover, and the dilation that hides seams.

#include <engine/imagegraph/Document.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace engine::imagegraph::detail {
	// The UDIM tile a node fills.
	struct MeshTile {
		uint32_t Width = 0;
		uint32_t Height = 0;
		int32_t TileU = 0;
		int32_t TileV = 0;
	};

	// Calls `visit(pixel, triangle, weights)` for each pixel centre inside a triangle, either
	// winding, in triangle order, so a visitor that overwrites keeps the last one. `triangle`
	// is the offset of its first index. False when the bounds walked exceed the raster budget.
	// Indices must be in range of UVs.
	template <class Visit>
	bool CoverTile(const MeshTile &tile, const MeshAttributeData &mesh, const Visit &visit) {
		const uint32_t width = tile.Width, height = tile.Height;
		uint64_t work = 0;
		for (size_t triangle = 0; triangle < mesh.Indices.size(); triangle += 3) {
			std::array<double, 3> xs{}, ys{};
			for (size_t corner = 0; corner < 3; ++corner) {
				const auto &uv = mesh.UVs[mesh.Indices[triangle + corner]];
				xs[corner] = (double(uv[0]) - tile.TileU) * width;
				ys[corner] = (double(uv[1]) - tile.TileV) * height;
			}
			const double area = (xs[1] - xs[0]) * (ys[2] - ys[0]) - (xs[2] - xs[0]) * (ys[1] - ys[0]);
			if (!std::isfinite(area) || area == 0) continue;
			const double left = std::max(0.0, std::floor(*std::min_element(xs.begin(), xs.end())));
			const double right = std::min(double(width), std::ceil(*std::max_element(xs.begin(), xs.end())));
			const double top = std::max(0.0, std::floor(*std::min_element(ys.begin(), ys.end())));
			const double bottom =
				std::min(double(height), std::ceil(*std::max_element(ys.begin(), ys.end())));
			if (left >= right || top >= bottom) continue;
			work += uint64_t(right - left) * uint64_t(bottom - top);
			if (work > Limits::MaximumRasterWork) return false;
			for (auto y = uint32_t(top); y < uint32_t(bottom); ++y)
				for (auto x = uint32_t(left); x < uint32_t(right); ++x) {
					const double px = x + 0.5, py = y + 0.5;
					std::array<double, 3> weights{
						((xs[1] - px) * (ys[2] - py) - (xs[2] - px) * (ys[1] - py)) / area,
						((xs[2] - px) * (ys[0] - py) - (xs[0] - px) * (ys[2] - py)) / area,
						0
					};
					weights[2] = 1 - weights[0] - weights[1];
					if (weights[0] < 0 || weights[1] < 0 || weights[2] < 0) continue;
					visit(size_t(y) * width + x, triangle, weights);
				}
		}
		return true;
	}

	// Grows covered pixels (alpha one) of an RGBA float tile into uncovered neighbours, one
	// ring per pass, averaging the covered 4-neighbours. Without `blend` a pixel takes one of
	// them whole, for values that mean nothing when mixed.
	inline void DilateTile(
		uint32_t width, uint32_t height, uint32_t padding, std::vector<float> &rgba, bool blend = true
	) {
		const size_t pixels = size_t(width) * height;
		// Each ring reads only what earlier rings covered, so its pixels are averaged
		// first and written together; the next ring borders what this one wrote.
		const auto neighbours = [&](size_t index, const auto &visit) {
			const size_t x = index % width, y = index / width;
			if (x > 0) visit(index - 1);
			if (x + 1 < width) visit(index + 1);
			if (y > 0) visit(index - width);
			if (y + 1 < height) visit(index + width);
		};
		std::vector<size_t> ring;
		if (padding > 0)
			for (size_t index = 0; index < pixels; ++index) {
				if (rgba[index * 4 + 3] != 0) continue;
				bool borders = false;
				neighbours(index, [&](size_t other) { borders = borders || rgba[other * 4 + 3] != 0; });
				if (borders) ring.push_back(index);
			}
		std::vector<std::array<float, 3>> averages;
		for (uint32_t pass = 0; pass < padding && !ring.empty(); ++pass) {
			averages.clear();
			for (const size_t index : ring) {
				std::array<double, 3> sum{};
				int covered = 0;
				neighbours(index, [&](size_t other) {
					const float *neighbour = &rgba[other * 4];
					if (neighbour[3] == 0 || (!blend && covered > 0)) return;
					for (size_t channel = 0; channel < 3; ++channel)
						sum[channel] += neighbour[channel];
					++covered;
				});
				std::array<float, 3> average{};
				for (size_t channel = 0; channel < 3; ++channel)
					average[channel] = static_cast<float>(sum[channel] / covered);
				averages.push_back(average);
			}
			for (size_t member = 0; member < ring.size(); ++member) {
				float *pixel = &rgba[ring[member] * 4];
				std::copy(averages[member].begin(), averages[member].end(), pixel);
				pixel[3] = 1.0f;
			}
			std::vector<size_t> next;
			for (const size_t index : ring)
				neighbours(index, [&](size_t other) {
					if (rgba[other * 4 + 3] == 0) next.push_back(other);
				});
			std::sort(next.begin(), next.end());
			next.erase(std::unique(next.begin(), next.end()), next.end());
			ring = std::move(next);
		}
	}
}
