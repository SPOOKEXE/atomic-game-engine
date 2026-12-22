#pragma once

// Which pairs of colliders may meet, and direct exclusions between two parts.
//
// **The filter order is fixed**: a live collider, then the same rigid assembly,
// then a direct exclusion, then the collision group matrix, then the two layer
// masks. `DiagnosePair` answers with the first of them that refused.
//
// An exclusion is for a pair no group can name, such as a projectile and
// whoever fired it. It is not a `NoCollisionConstraint`: it belongs to no
// instance, it leaves by itself when either part is destroyed, and a world
// document does not hold it. A snapshot does.
//
// @tier L8 · shared

#include <engine/ecs/Entity.hpp>

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::physics {

	// Two parts that never collide with each other, with `A` the smaller id.
	struct PairExclusion {
		ecs::Entity A;
		ecs::Entity B;

		constexpr bool operator==(const PairExclusion &) const = default;

		constexpr bool operator<(const PairExclusion &other) const {
			return A.Id != other.A.Id ? A.Id < other.A.Id : B.Id < other.B.Id;
		}
	};

	// How many direct exclusions one world may hold.
	inline constexpr size_t MAXIMUM_PAIR_EXCLUSIONS = 16384;

	// The world's direct exclusions, sorted. A resource.
	struct PairExclusions {
		std::vector<PairExclusion> Pairs;
	};

	enum class PairExclusionStatus : uint8_t {
		Ok,
		// A part is dead, is not a collider, or is named twice.
		InvalidPart,
		// `MAXIMUM_PAIR_EXCLUSIONS` are held.
		Full,
	};

	// What a status means, as a sentence fragment for an error message.
	std::string_view Describe(PairExclusionStatus status);

	// Stops two parts colliding, or lets them again. Takes effect on the next
	// step, which ends their contact and wakes them.
	//
	// @param store    The world.
	// @param first    One part.
	// @param second   The other, in either order.
	// @param excluded Whether they pass through each other.
	// @return `Ok`, also when nothing changed.
	PairExclusionStatus
	SetPairExcluded(ecs::Store &store, ecs::Entity first, ecs::Entity second, bool excluded);

	// Whether two parts are excluded from each other, in either order.
	bool PairExcluded(const ecs::Store &store, ecs::Entity first, ecs::Entity second);

	// Why two colliders do or do not reach the narrow phase, in filter order.
	enum class PairVerdict : uint8_t {
		Admitted,
		// One of them is dead or has no collider.
		NotACollider,
		// Both are in one rigid assembly.
		SameAssembly,
		// `SetPairExcluded` named them.
		Excluded,
		// The collision group matrix keeps their groups apart.
		GroupsApart,
		// A collider's own mask leaves the other's layer out.
		MasksApart,
	};

	std::string_view Describe(PairVerdict verdict);

	// The first filter that refuses a pair, or `Admitted`. For diagnostics and
	// tests; the broad phase asks the same questions in one branch.
	PairVerdict DiagnosePair(const ecs::Store &store, ecs::Entity first, ecs::Entity second);
}
