#pragma once

// Which jointed bodies are solved as one system, and in what order.
//
// A long chain or a loaded mechanism needs far more sweeps than a step has when
// its bodies are solved one at a time. Solved together the joints hold exactly.
// This finds each set of bodies joints connect and the order to eliminate them
// in that couples the fewest pairs: none beyond the joints themselves for a
// chain or a ragdoll, a few more for a ladder or a net.
//
// @tier L8 · shared

#include "RigidBlocks.hpp"

#include <cmath>

namespace engine::physics {

	// Fills the cluster arrays of `blocks` and each joint's and island's `Direct`, and
	// makes room for every cluster's factor.
	// A set too tangled to be worth it is left to the sweeps.
	void ClusterJoints(RigidBlocks &blocks);

	// Whether a row may push and pull without end. A stop, a rope and a motor may
	// not.
	inline bool FirmRow(const JointBlock &joint, size_t lane) {
		return std::isinf(joint.Lower[lane]) && std::isinf(joint.Upper[lane]);
	}
}
