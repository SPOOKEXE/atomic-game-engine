#pragma once

// `Terrain`'s methods: building, digging and painting smooth ground.
//
// Places are world points, a ball has a radius and a block has whole sides
// along the world's axes. A layer is the `Index` of a `TerrainLayer`, and none
// leaves the ground to the layers' own rules.
//
// Each change answers whether the ground took it: false on a Terrain that is
// not `Smooth`, for a shape past 256 voxels a side (1024 for heights), and
// past the end of the lattice.

#include <span>

namespace engine::script {
	class ScriptCall;
	struct InstanceMethod;

	// The class's methods:
	//
	// - `FillBall(centre, radius, layer?, blend?)` -> boolean
	// - `FillBlock(centre, size, layer?, blend?)` -> boolean
	// - `FillHeights(corner, spacing, columns, heights, layer?, blend?)` -> boolean
	// - `DigBall(centre, radius, blend?)` -> boolean
	// - `DigBlock(centre, size, blend?)` -> boolean
	// - `FillWaterBall(centre, radius, blend?)` -> boolean: paints water, which stays where it
	//   is put and leaves the ground as it is.
	// - `FillWaterBlock(centre, size, blend?)` -> boolean
	// - `DrainBall(centre, radius, blend?)` -> boolean: takes painted water away.
	// - `DrainBlock(centre, size, blend?)` -> boolean
	// - `SmoothBall(centre, radius, strength?)` -> boolean
	// - `FlattenBall(centre, radius, strength?)` -> boolean
	// - `PaintBall(centre, radius, layer?)` -> boolean
	// - `GetDistance(position)` -> number: metres to the ground, negative inside.
	// - `FindGround(origin, direction)` -> Vector3?: where a line of `direction`'s
	//   length first meets the ground, however far from any viewer.
	// - `GetEditedRegions()` -> {string}: the key of every region that was edited, each 32
	//   voxels a side.
	// - `ReadRegion(key)` -> buffer?: its edits, or nil where there are none.
	// - `WriteRegion(key, buffer)`: puts them back. An empty buffer takes them away. Raises for
	//   bytes that are not of that region or not whole, and changes nothing then.
	std::span<const InstanceMethod> TerrainInstanceMethods();

	// `Clear()` on a Terrain: puts the ground back as its recipe makes it and takes painted
	// water away. True when there was an edit to take away, as with every other `Clear`. Called
	// by the `Clear` that every class with one shares.
	void ClearTerrain(ScriptCall &call);
}
