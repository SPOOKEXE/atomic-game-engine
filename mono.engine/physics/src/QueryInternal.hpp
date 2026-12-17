#pragma once

// What every world query shares: the colliders a filter admits, gathered
// without a candidate limit and in an order no index layout can change.

#include "ShapeSupport.hpp"

#include <engine/core/types/AABB.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/physics/Query.hpp>

#include <span>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::physics {

	// One collider a filter admitted, with its geometry resolved.
	struct QueriedCollider {
		// The part it stands for. Several cells of one split mesh share one.
		ecs::Entity Owner;
		ShapeInstance Shape;
		// The collider's own row.
		ecs::Entity Row;
	};

	// Whether a filter names `entity` in a list. See `PhysicsQueryParams::Ignore`.
	bool QuerySetHolds(std::span<const ecs::Entity> set, ecs::Entity entity);

	// Leaves one hit per part, its nearest: the cells of a split mesh are hit
	// one by one. Sorts by owner.
	void KeepNearestPerPart(std::vector<ColliderHit> &hits);

	// Every collider `params` admits whose bounds meet `box` somewhere while it
	// moves by `motion`, by ascending owner and then row.
	//
	// Grows its scratch until the indexes have said everything, so nothing is
	// dropped however crowded the place is.
	//
	// @return False when the store holds no physics for the root asked.
	bool GatherQueried(
		const ecs::Store &store,
		const core::AABB &box,
		const core::Vector3 &motion,
		const PhysicsQueryParams &params,
		std::vector<QueriedCollider> &into
	);

	// Whether two placed shapes touch, testing every triangle of a mesh that
	// the other reaches.
	bool ShapesTouch(const ShapeInstance &convex, const ShapeInstance &other);

	// Counts answered rows for the host reading query work, when one is.
	void CountQueryHits(const ecs::Store &store, size_t hits);
}
