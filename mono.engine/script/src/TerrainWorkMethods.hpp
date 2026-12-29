#pragma once

// Methods that read the ground in bulk, and those of `TerrainRoad`.
//
// Places are world points, as in `TerrainMethods.hpp`. These wait for islands and rivers
// that are still being worked out, so that what they answer is what the ground will be.

#include <span>

namespace engine::script {
	struct InstanceMethod;

	// Of a Terrain:
	//
	// - `ReadHeights(corner, spacing, columns, rows)` -> buffer: float32 metres over Y zero,
	//   `spacing` apart, a row along X after the other along Z. The recipe's ground with its
	//   rivers, roads and pads, without what brushes and scripts dug or filled.
	// - `ReadWater(corner, spacing, columns, rows)` -> buffer: the same places' float32 metres
	//   from the edge of the nearest river or pond, below zero in it, and 6 further off.
	//
	// Of a TerrainRoad:
	//
	// - `SetPoints(points)`: a list of Vector3 to run through. Their Y is not read.
	// - `GetPoints()` -> { Vector3 }: the same at Y zero.
	// - `GetPath()` -> { Vector3 }: the middle of the finished road, a point each four
	//   metres or less, at its own height. Empty for a road that is not under the Terrain.
	// - `GetBridges()` -> { { From, To, Width, Water } }: where it stops for a river or a pond,
	//   and goes on behind it.
	std::span<const InstanceMethod> TerrainWorkInstanceMethods();
}
