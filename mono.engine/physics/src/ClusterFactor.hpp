#pragma once

// The linear algebra of one joint cluster: a block Cholesky factor over the
// bodies joints connect, six unknowns each, and the solves made with it.
//
// In doubles: a held joint is ten thousand times stiffer than the mass it holds,
// and what a long chain does as a whole is what is left when the two cancel.
//
// @tier L8 · shared

#include "RigidBlocks.hpp"

#include <cstddef>
#include <cstdint>

namespace engine::physics {

	// The order and couplings of one cluster, as `ClusterJoints` found them.
	struct ClusterShape {
		const ClusterBody *Bodies = nullptr;
		// The whole of `RigidBlocks::ClusterLinks` and `ClusterFills`.
		const ClusterLink *Links = nullptr;
		const uint32_t *Fills = nullptr;
		uint32_t Count = 0;
	};

	// Replaces each body's own equations, of which the lower half is read, and the
	// couplings with their factor.
	void FactorCluster(const ClusterShape &shape, ClusterMatrix *own, ClusterMatrix *couplings);

	// Replaces the pushes on the bodies with the changes of velocity that answer
	// them.
	void SolveFactored(
		const ClusterShape &shape,
		const ClusterMatrix *own,
		const ClusterMatrix *couplings,
		double (*push)[CLUSTER_UNKNOWNS]
	);
}
