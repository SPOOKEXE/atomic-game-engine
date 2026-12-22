#pragma once

// `GpuBodyField`: what its debris is made of, and making, pushing and removing it.
//
// A field is presentation. None of these can tell a script where a body is, and
// nothing a body does reaches gameplay.
//
// Methods raise for an argument of the wrong type and return false for one out
// of range, or for a command refused because too many came at once.

#include <span>

namespace engine::script {
	struct InstanceMethod;

	// The class's methods:
	//
	// - `SetShape(index, kind, size, options?)` -> boolean: shape slot 0 to 7 as
	//   a `Sphere`, `Box` or `Capsule` of a full size, or `None`.
	// - `SetHull(index, points, options?)` -> boolean: the slot as the convex
	//   hull of up to 24 points.
	//   Options of both are `Color`, `Density`, `MinimumScale`, `Layer`,
	//   `EventMask`, `Events` and `ImpulseThreshold`.
	// - `Spawn(index, frame, velocity?, angularVelocity?, lifetime?)` -> boolean.
	// - `Burst(count, frame, size, options?)` -> boolean: bodies filling a box.
	//   Options are `Shape`, `Velocity`, `AngularVelocity`, `Spread`, `Lifetime`
	//   and `Seed`.
	// - `Impulse(position, radius, speed)` -> boolean: pushes bodies from a point.
	// - `ClearBodies()` -> boolean.
	std::span<const InstanceMethod> BodyFieldInstanceMethods();
}
