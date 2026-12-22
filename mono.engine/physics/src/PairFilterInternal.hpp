#pragma once

// The broad phase's and the sweep's one question about a pair, and the waking
// that follows when its answer changes under a sleeping body.
//
// @tier L8 · shared

#include "PipelineInternals.hpp"
#include "RootScope.hpp"

#include <engine/ecs/Entity.hpp>
#include <engine/physics/Broadphase.hpp>
#include <engine/physics/PairFilter.hpp>
#include <engine/physics/PhysicsWorld.hpp>

#include <algorithm>
#include <utility>
#include <vector>

namespace engine::physics {

	inline PairExclusion OrderedPair(ecs::Entity first, ecs::Entity second) {
		if (second.Id < first.Id) std::swap(first, second);
		return PairExclusion{first, second};
	}

	// Whether a sorted list names a pair.
	inline bool Names(const std::vector<PairExclusion> &pairs, ecs::Entity first, ecs::Entity second) {
		return !pairs.empty() && std::binary_search(pairs.begin(), pairs.end(), OrderedPair(first, second));
	}

	// Whether two colliders reach the narrow phase. The masks go first because
	// they are in hand and refuse the most; `DiagnosePair` reports the reasons
	// in their documented order.
	inline bool PairMeets(const PhysicsWorld &world, const ColliderRecord &a, const ColliderRecord &b) {
		return PairAdmitted(a, b) && !world.RigidlyConnected(a.Owner, b.Owner) &&
			   !Names(PipelineInternals::Exclusions(world), a.Owner, b.Owner) &&
			   !Names(PipelineInternals::JointedPairs(world), a.Owner, b.Owner);
	}

	// Brings a root's copy of the exclusions up to date, dropping pairs whose
	// part is gone. Run before a stage filters pairs.
	void RefreshPairExclusions(ecs::Store &store, const PhysicsScope &scope);

	// Registers `PairExclusions`.
	void RegisterPairFilterComponents();
}
