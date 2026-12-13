#pragma once

// arch-waiver public-header: forward physics API. Body assembly hosts use this
// complete weld constraint contract.

// Resolving Weld and WeldConstraint instances into rigid assemblies.
//
// The authored rows live in scene. Every physics step captures the implicit
// relative frame of a new WeldConstraint, finds the connected parts, and moves
// each set as one body led by one root. Welds in a loop that does not close are
// switched off together.
//
// @tier L8 · shared

namespace engine::ecs {
	class Store;
}

namespace engine::physics {
	// Finds the primary root's assemblies and places every part from its root,
	// without stepping anything. The physics step does this by itself.
	void SolveRigidJoints(ecs::Store &store);
}
