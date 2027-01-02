#include "ExactHull.hpp"

#include "PointHull.hpp"

#include <engine/core/Profiling.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

namespace engine::collision {

	namespace {
		// The last step of the grid. `PointHull` is exact below 2^16.
		constexpr double LAST_STEP = 65535.0;

		// A face as the cloud sees it. `Offset` and the points it is compared with
		// are on the grid, and the distance is not.
		struct Side {
			Point3 Normal;
			double Offset = 0.0;
			// Grid units along `Normal` to a distance in the cloud.
			double Scale = 0.0;
		};
	}

	std::vector<ExactFacet> BuildExactHull(
		std::span<const core::Vector3> points, float tolerance, size_t maximumCorners, float &furthest
	) {
		ENGINE_PROFILE("collision hull exact");
		furthest = 0.0f;
		if (points.empty()) {
			return {};
		}

		core::Vector3 least = points[0];
		core::Vector3 most = points[0];
		for (const core::Vector3 &point : points) {
			least = {std::min(least.X, point.X), std::min(least.Y, point.Y), std::min(least.Z, point.Z)};
			most = {std::max(most.X, point.X), std::max(most.Y, point.Y), std::max(most.Z, point.Z)};
		}
		// Steps in one unit of the cloud. An axis with no extent holds one step.
		const auto rate = [](float low, float high) {
			const double extent = static_cast<double>(high) - low;
			return extent > 0.0 ? LAST_STEP / extent : 1.0;
		};
		const Point3 steps{rate(least.X, most.X), rate(least.Y, most.Y), rate(least.Z, most.Z)};

		// **Each axis has its own step.** Stretching an axis moves no point across a
		// plane, so the hull has the same faces, and a thin slab keeps its detail.
		std::vector<Point3> grid;
		grid.reserve(points.size());
		for (const core::Vector3 &point : points) {
			grid.push_back({
				std::floor((static_cast<double>(point.X) - least.X) * steps.X + 0.5),
				std::floor((static_cast<double>(point.Y) - least.Y) * steps.Y + 0.5),
				std::floor((static_cast<double>(point.Z) - least.Z) * steps.Z + 0.5),
			});
		}

		PointHull hull;
		if (!hull.Build(grid, 0.0, true)) {
			return {};
		}
		// Where each point given to `hull` stands in the cloud.
		std::vector<uint32_t> source;
		for (const Point3 &seed : hull.Points()) {
			source.push_back(static_cast<uint32_t>(std::find(grid.begin(), grid.end(), seed) - grid.begin()));
		}

		std::vector<uint32_t> outside(points.size());
		for (size_t index = 0; index < outside.size(); index++) {
			outside[index] = static_cast<uint32_t>(index);
		}
		std::vector<Side> sides;
		std::vector<uint32_t> corners;
		for (;;) {
			sides.clear();
			for (const PointHull::Face &face : hull.Faces()) {
				const Point3 normal{
					face.Normal.X * steps.X, face.Normal.Y * steps.Y, face.Normal.Z * steps.Z
				};
				sides.push_back({face.Normal, face.Offset, 1.0 / std::sqrt(normal.Dot(normal))});
			}

			// The hull only grows, so a point it holds once is held for good.
			size_t kept = 0;
			double reach = 0.0;
			uint32_t next = 0;
			for (const uint32_t index : outside) {
				double distance = 0.0;
				for (const Side &side : sides) {
					distance = std::max(distance, (side.Normal.Dot(grid[index]) - side.Offset) * side.Scale);
				}
				if (distance <= 0.0) {
					continue;
				}
				outside[kept++] = index;
				if (distance > reach) {
					reach = distance;
					next = index;
				}
			}
			outside.resize(kept);
			furthest = static_cast<float>(reach);

			hull.Corners(corners);
			if (reach <= tolerance || corners.size() >= maximumCorners || !hull.Add(grid[next])) {
				break;
			}
			source.push_back(next);
		}

		std::vector<ExactFacet> facets;
		facets.reserve(hull.Faces().size());
		for (const PointHull::Face &face : hull.Faces()) {
			const Point3 normal{face.Normal.X * steps.X, face.Normal.Y * steps.Y, face.Normal.Z * steps.Z};
			const double length = std::sqrt(normal.Dot(normal));
			ExactFacet facet;
			facet.Normal = {
				static_cast<float>(normal.X / length),
				static_cast<float>(normal.Y / length),
				static_cast<float>(normal.Z / length),
			};
			for (size_t at = 0; at < 3; at++) {
				facet.Vertex[at] = source[face.Corner[at]];
			}
			facet.Offset = -std::numeric_limits<float>::infinity();
			for (const uint32_t corner : corners) {
				facet.Offset = std::max(facet.Offset, facet.Normal.Dot(points[source[corner]]));
			}
			facets.push_back(facet);
		}
		return facets;
	}
}
