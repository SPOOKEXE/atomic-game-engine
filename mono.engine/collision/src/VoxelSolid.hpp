#pragma once

// A triangle mesh laid on a voxel grid, for measuring how hollow a piece of it
// is.
//
// Voxel space puts cell `i` at `[i, i + 1]` on each axis. The outermost layer is
// always empty, so the outside is one connected region.

#include "PointHull.hpp"

#include <engine/core/types/Vector3.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::collision {

	// What one cell holds.
	enum class Voxel : uint8_t {
		Outside,
		// Touched by a triangle.
		Surface,
		// Not touched, and not reachable from outside.
		Interior,
	};

	// A half-open range of cells.
	struct CellBox {
		std::array<int, 3> Low{};
		std::array<int, 3> High{};

		friend bool operator==(const CellBox &, const CellBox &) = default;
	};

	struct VoxelSolid {
		// Cells along each axis, the empty border included.
		std::array<int, 3> Size{};
		std::vector<Voxel> Cells;
		// Squared distance in cells from each outside cell to the nearest solid
		// one, capped at `FAR_SQUARED`. Zero in a solid cell.
		std::vector<uint16_t> Distance;
		// The running sum of `Distance` along each row of X, this cell included.
		std::vector<uint32_t> RowTotal;

		// The mesh's usable triangles in voxel space, three corners each.
		std::vector<Point3> Corners;
		// Metres per cell, and the mesh-space position of voxel zero.
		double CellSize = 0.0;
		std::array<double, 3> Origin{};

		static constexpr uint16_t FAR_SQUARED = UINT16_MAX;

		size_t Index(int x, int y, int z) const {
			return (static_cast<size_t>(z) * static_cast<size_t>(Size[1]) + static_cast<size_t>(y)) *
					   static_cast<size_t>(Size[0]) +
				   static_cast<size_t>(x);
		}
		bool Solid(int x, int y, int z) const {
			return Cells[Index(x, y, z)] != Voxel::Outside;
		}
	};

	// Lays a mesh on a grid of at most `resolution` cells along its longest side.
	//
	// The grid is coarsened when filling it would cost more than a fixed number of
	// cell tests, so a mesh of many huge triangles stays bounded.
	//
	// @param vertices   The corners.
	// @param indices    Triangle list. Bad triangles are dropped.
	// @param resolution Cells along the longest side.
	// @return The grid, with no cells when no triangle was usable.
	VoxelSolid
	Voxelise(std::span<const core::Vector3> vertices, std::span<const uint32_t> indices, int resolution);
}
