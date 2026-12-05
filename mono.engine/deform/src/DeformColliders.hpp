#pragma once

// The DeformColliders a deformable meets: every enabled one whose Group is its
// ColliderGroup, in the same model, as solver colliders swept from where each
// was at the last step. Shared by cloth, soft bodies and strands.
//
// @tier L9 · shared

#include <engine/core/Name.hpp>
#include <engine/deform/ParticleSystem.hpp>
#include <engine/ecs/Entity.hpp>

#include <cstdint>
#include <map>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::deform::detail {

	// Appends `owner`'s group's colliders to `out`. `last` holds each
	// collider's frame at the last step by entity, and is replaced by this
	// step's; it is the caller's map for DeformColliders only.
	void AppendDeformColliders(
		const ecs::Store &store,
		ecs::Entity owner,
		core::Name group,
		std::map<uint64_t, CFrame> &last,
		std::vector<Collider> &out
	);

	// Whether two frames are the same bit for bit.
	bool SameFrame(const CFrame &a, const CFrame &b);
}
