#pragma once

// `InstanceGroup`'s methods: giving it points and reading them back.
//
// Points cross as a buffer of 48 bytes each, little endian, in the group's frame:
//
//   0   position x, y, z as float32, in metres
//   12  turn x, y, z as float32: those of a unit quaternion whose w is not negative
//   24  scale x, y, z as float32, or all nought for one
//   36  colour as red, green, blue and an unused byte, or nought for white
//   40  mesh as uint32: an `InstanceMesh.Index`, nought for any by weight, or
//       0xFFFFFFFF for a point that is not drawn
//   44  value as float32, 0 to 1, which a `Vertex` reads as `v.Value`
//
// So a fresh buffer needs only positions.

#include <span>

namespace engine::script {
	struct InstanceMethod;

	// The class's methods. All but the last two answer false, and change nothing, for
	// too many points or a number that is not finite.
	//
	// - `SetPoints(points)` -> boolean: replaces every point.
	// - `WritePoints(first, points)` -> boolean: writes over the points from `first`
	//   on, which counts from nought, and adds those past the end.
	// - `SetFrames(frames, mesh?)` -> boolean: replaces every point by one at each
	//   CFrame of a list, all of one mesh.
	// - `AddFrames(frames, mesh?)` -> boolean: adds such points.
	// - `GetPoints()` -> buffer.
	// - `GetPointCount()` -> number.
	std::span<const InstanceMethod> InstanceGroupInstanceMethods();
}
