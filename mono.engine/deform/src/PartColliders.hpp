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
		std::vector<Collider> &out,
		float dt
	);

	// Whether a dynamic part moved from `from` to `to` further than its own
	// velocity carries it in a step of `dt`: a script put it there (a reset,
	// a teleport), so it is met where it is rather than swept through what
	// lies between. Anchored and scripted parts have no velocity of their own
	// and are always swept.
	bool Jumped(const ecs::Store &store, ecs::Entity part, const CFrame &from, const CFrame &to, float dt);
}
