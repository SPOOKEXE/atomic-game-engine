#include "VoxelSolid.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace engine::collision {

	namespace {
		// The most columns one mesh may test while it is laid on the grid. Past it
		// the grid is halved.
		constexpr uint64_t MAXIMUM_COLUMN_TESTS = 64'000'000;
		constexpr int MINIMUM_RESOLUTION = 8;

		// How far inside the first cell the mesh's bound starts. A face lying
		// exactly on a cell wall would otherwise fill the cells on both sides.
		constexpr double MARGIN = 1.0e-3;
		constexpr double SLACK = 1.0e-6;

		// Twice the area, in cells, under which a triangle has no direction.
		constexpr double LEAST_DOUBLE_AREA = 1.0e-10;

		// The sizes a decomposition makes sense at. Outside them the arithmetic
		// of a float contact is already lost.
		constexpr double SMALLEST_SIDE = 1.0e-5;
		constexpr double LARGEST_COORDINATE = 1.0e9;

		int Floor(double value) {
			return static_cast<int>(std::floor(value));
		}

		// Marks every cell one triangle touches, column by column along the axis
		// its normal leans on most.
		void FillTriangle(VoxelSolid &solid, const Point3 *corners) {
			const Point3 &a = corners[0];
			const Point3 normal = (corners[1] - a).Cross(corners[2] - a);
			const double lean[3] = {std::abs(normal.X), std::abs(normal.Y), std::abs(normal.Z)};
			const size_t depth = lean[0] >= lean[1] && lean[0] >= lean[2] ? 0 : (lean[1] >= lean[2] ? 1 : 2);
			const size_t across = (depth + 1) % 3;
			const size_t up = (depth + 2) % 3;

			double low[3];
			double high[3];
			for (size_t axis = 0; axis < 3; axis++) {
				low[axis] = std::min({corners[0][axis], corners[1][axis], corners[2][axis]});
				high[axis] = std::max({corners[0][axis], corners[1][axis], corners[2][axis]});
			}
			const double slopeAcross = normal[across] / normal[depth];
			const double slopeUp = normal[up] / normal[depth];
			const double spread = 0.5 * (std::abs(slopeAcross) + std::abs(slopeUp)) + SLACK;

			// The three edges as outward lines in the projected plane, pushed out
			// by half a cell so a touched column is never missed.
			struct Line {
				double Across, Up, Offset;
			} lines[3];
			const double turn = normal[depth] > 0.0 ? 1.0 : -1.0;
			for (size_t edge = 0; edge < 3; edge++) {
				const Point3 &from = corners[edge];
				const Point3 &to = corners[(edge + 1) % 3];
				const double lineAcross = (to[up] - from[up]) * turn;
				const double lineUp = -(to[across] - from[across]) * turn;
				lines[edge] = {
					lineAcross,
					lineUp,
					lineAcross * from[across] + lineUp * from[up] +
						0.5 * (std::abs(lineAcross) + std::abs(lineUp)) + SLACK,
				};
			}

			for (int v = Floor(low[up] - SLACK); v <= Floor(high[up] + SLACK); v++) {
				for (int u = Floor(low[across] - SLACK); u <= Floor(high[across] + SLACK); u++) {
					const double centreU = u + 0.5;
					const double centreV = v + 0.5;
					bool touched = true;
					for (const Line &line : lines) {
						touched = touched && line.Across * centreU + line.Up * centreV <= line.Offset;
					}
					if (!touched) {
						continue;
					}
					const double middle =
						a[depth] - slopeAcross * (centreU - a[across]) - slopeUp * (centreV - a[up]);
					const int first = Floor(std::max(middle - spread, low[depth] - SLACK));
					const int last = Floor(std::min(middle + spread, high[depth] + SLACK));
					for (int w = first; w <= last; w++) {
						int cell[3];
						cell[depth] = w;
						cell[across] = u;
						cell[up] = v;
						solid.Cells[solid.Index(cell[0], cell[1], cell[2])] = Voxel::Surface;
					}
				}
			}
		}

		// Turns every cell the outside cannot reach into an interior one.
		void FillInterior(VoxelSolid &solid) {
			std::vector<uint8_t> reached(solid.Cells.size(), 0);
			std::vector<uint32_t> pending;
			pending.push_back(0);
			reached[0] = 1;
			const auto wide = static_cast<uint32_t>(solid.Size[0]);
			const uint32_t slab = wide * static_cast<uint32_t>(solid.Size[1]);
			while (!pending.empty()) {
				const uint32_t at = pending.back();
				pending.pop_back();
				const uint32_t x = at % wide;
				const uint32_t y = (at / wide) % static_cast<uint32_t>(solid.Size[1]);
				const uint32_t z = at / slab;
				const auto visit = [&](bool inside, uint32_t next) {
					if (inside && reached[next] == 0 && solid.Cells[next] == Voxel::Outside) {
						reached[next] = 1;
						pending.push_back(next);
					}
				};
				visit(x > 0, at - 1);
				visit(x + 1 < wide, at + 1);
				visit(y > 0, at - wide);
				visit(y + 1 < static_cast<uint32_t>(solid.Size[1]), at + wide);
				visit(z > 0, at - slab);
				visit(z + 1 < static_cast<uint32_t>(solid.Size[2]), at + slab);
			}
			for (size_t at = 0; at < solid.Cells.size(); at++) {
				if (reached[at] == 0 && solid.Cells[at] == Voxel::Outside) {
					solid.Cells[at] = Voxel::Interior;
				}
			}
		}

		// The exact squared distance transform, one axis at a time. Integers, so
		// the result does not depend on an order of additions.
		void MeasureDistance(VoxelSolid &solid) {
			solid.Distance.assign(solid.Cells.size(), VoxelSolid::FAR_SQUARED);
			for (size_t at = 0; at < solid.Cells.size(); at++) {
				if (solid.Cells[at] != Voxel::Outside) {
					solid.Distance[at] = 0;
				}
			}
			const size_t stride[3] = {
				1,
				static_cast<size_t>(solid.Size[0]),
				static_cast<size_t>(solid.Size[0]) * static_cast<size_t>(solid.Size[1]),
			};
			std::vector<uint32_t> line;
			for (size_t axis = 0; axis < 3; axis++) {
				const size_t other = (axis + 1) % 3;
				const size_t last = (axis + 2) % 3;
				const int length = solid.Size[axis];
				line.resize(static_cast<size_t>(length));
				for (int v = 0; v < solid.Size[last]; v++) {
					for (int u = 0; u < solid.Size[other]; u++) {
						const size_t start =
							static_cast<size_t>(v) * stride[last] + static_cast<size_t>(u) * stride[other];
						bool flat = true;
						for (int at = 0; at < length; at++) {
							line[static_cast<size_t>(at)] =
								solid.Distance[start + static_cast<size_t>(at) * stride[axis]];
							flat = flat && line[static_cast<size_t>(at)] == line[0];
						}
						if (flat) {
							continue;
						}
						for (int at = 0; at < length; at++) {
							uint32_t best = line[static_cast<size_t>(at)];
							for (int step = 1; step < length; step++) {
								const auto square = static_cast<uint32_t>(step * step);
								if (square >= best) {
									break;
								}
								if (at >= step) {
									best = std::min(best, line[static_cast<size_t>(at - step)] + square);
								}
								if (at + step < length) {
									best = std::min(best, line[static_cast<size_t>(at + step)] + square);
								}
							}
							solid.Distance[start + static_cast<size_t>(at) * stride[axis]] =
								static_cast<uint16_t>(std::min<uint32_t>(best, VoxelSolid::FAR_SQUARED));
						}
					}
				}
			}
			solid.RowTotal.resize(solid.Distance.size());
			for (size_t at = 0; at < solid.Distance.size(); at++) {
				const uint32_t before = at % stride[1] == 0 ? 0 : solid.RowTotal[at - 1];
				solid.RowTotal[at] = before + solid.Distance[at];
			}
		}
	}

	VoxelSolid
	Voxelise(std::span<const core::Vector3> vertices, std::span<const uint32_t> indices, int resolution) {
		VoxelSolid solid;
		const auto usable = [&vertices](uint32_t index) {
			if (index >= vertices.size()) {
				return false;
			}
			const core::Vector3 &point = vertices[index];
			return std::abs(point.X) <= LARGEST_COORDINATE && std::abs(point.Y) <= LARGEST_COORDINATE &&
				   std::abs(point.Z) <= LARGEST_COORDINATE;
		};

		constexpr double INFINITE = std::numeric_limits<double>::infinity();
		std::array<double, 3> low{INFINITE, INFINITE, INFINITE};
		std::array<double, 3> high{-INFINITE, -INFINITE, -INFINITE};
		for (size_t at = 0; at + 2 < indices.size(); at += 3) {
			if (!usable(indices[at]) || !usable(indices[at + 1]) || !usable(indices[at + 2])) {
				continue;
			}
			for (size_t corner = 0; corner < 3; corner++) {
				const core::Vector3 &point = vertices[indices[at + corner]];
				const double value[3] = {point.X, point.Y, point.Z};
				for (size_t axis = 0; axis < 3; axis++) {
					low[axis] = std::min(low[axis], value[axis]);
					high[axis] = std::max(high[axis], value[axis]);
				}
				solid.Corners.push_back({point.X, point.Y, point.Z});
			}
		}
		const double longest = std::max({high[0] - low[0], high[1] - low[1], high[2] - low[2]});
		if (!(longest >= SMALLEST_SIDE)) {
			solid.Corners.clear();
			return solid;
		}

		for (;; resolution /= 2) {
			solid.CellSize = longest / (static_cast<double>(resolution) - 2.0 * MARGIN);
			uint64_t columns = 0;
			for (size_t at = 0; at + 2 < solid.Corners.size(); at += 3) {
				const Point3 edge = solid.Corners[at + 1] - solid.Corners[at];
				const Point3 side = solid.Corners[at + 2] - solid.Corners[at];
				double span[3];
				for (size_t axis = 0; axis < 3; axis++) {
					span[axis] =
						(std::max({0.0, edge[axis], side[axis]}) - std::min({0.0, edge[axis], side[axis]})) /
							solid.CellSize +
						1.0;
				}
				// The projected box, whichever axis the normal picks.
				const double widest = std::max({span[0] * span[1], span[1] * span[2], span[0] * span[2]});
				columns += static_cast<uint64_t>(widest);
			}
			if (columns <= MAXIMUM_COLUMN_TESTS || resolution / 2 < MINIMUM_RESOLUTION) {
				break;
			}
		}

		size_t cells = 1;
		for (size_t axis = 0; axis < 3; axis++) {
			// One empty layer on each side.
			solid.Origin[axis] = low[axis] - (1.0 + MARGIN) * solid.CellSize;
			solid.Size[axis] = Floor((high[axis] - low[axis]) / solid.CellSize + 2.0 * MARGIN) + 3;
			cells *= static_cast<size_t>(solid.Size[axis]);
		}
		solid.Cells.assign(cells, Voxel::Outside);

		size_t kept = 0;
		for (size_t at = 0; at + 2 < solid.Corners.size(); at += 3) {
			Point3 placed[3];
			for (size_t corner = 0; corner < 3; corner++) {
				const Point3 &point = solid.Corners[at + corner];
				placed[corner] = {
					(point.X - solid.Origin[0]) / solid.CellSize,
					(point.Y - solid.Origin[1]) / solid.CellSize,
					(point.Z - solid.Origin[2]) / solid.CellSize,
				};
			}
			const Point3 normal = (placed[1] - placed[0]).Cross(placed[2] - placed[0]);
			if (!(normal.Dot(normal) > LEAST_DOUBLE_AREA * LEAST_DOUBLE_AREA)) {
				continue;
			}
			FillTriangle(solid, placed);
			for (const Point3 &corner : placed) {
				solid.Corners[kept++] = corner;
			}
		}
		solid.Corners.resize(kept);
		if (kept == 0) {
			solid.Cells.clear();
			return solid;
		}

		FillInterior(solid);
		MeasureDistance(solid);
		return solid;
	}
}
