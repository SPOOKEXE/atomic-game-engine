#pragma once

// The non-trigger parts near a set of particles as solver colliders, each
// swept from where it was at the last step. What strands meet beside their
// DeformColliders.
//
// @tier L9 · shared

#include <engine/deform/ParticleSystem.hpp>
#include <engine/ecs/Entity.hpp>

#include <cstdint>
#include <map>
#include <span>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::deform::detail {

	// Replaces `out` with the parts whose bounds come within `margin` of the
	// box round `positions`, other than `skip`. `last` holds each part's frame
	// at the last step by entity (for those within a sweep's reach) and is
	// replaced by this step's, so a part that crossed the particles this step
	// is swept from where it was.
	void CollectPartColliders(
		ecs::Store &store,
		std::span<const Vector3> positions,
		float margin,
		ecs::Entity skip,
		std::map<uint64_t, CFrame> &last,
		std::vector<Collider> &out
	);
}
