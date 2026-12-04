#pragma once

// Registration for the constraint joint pass's own resource, which lives in
// `Joints.cpp` and cannot be named from `Pipeline.cpp`.

namespace engine::physics {
	// Registers `physics.JointState`, the per-world anchors of joints pinned to
	// the world. Called from `RegisterPhysicsComponents`.
	void RegisterJointComponents();
}
