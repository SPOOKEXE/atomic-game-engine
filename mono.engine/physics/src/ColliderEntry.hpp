#pragma once

// One collider as the broad phase keeps it: its proxy, its record and its
// placed shape. Private to this module.

#include "ShapeSupport.hpp"

#include <engine/ecs/Entity.hpp>
#include <engine/physics/Broadphase.hpp>
#include <engine/physics/NarrowPhase.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/spatial/HashGrid.hpp>

#include <cstdint>
#include <vector>

namespace engine::physics {

	// Writes one collider's proxy and its record: in place when the tables
	// already hold `index`, appended otherwise.
	//
	// `Proxy::Id` is the index the two arrays share, not the entity - see
	// `PhysicsWorld`, which explains why. The entity is on the record, so
	// resolving a candidate is a subscript and never a store lookup.
	inline core::AABB WriteEntry(
		spatial::Proxy &proxy,
		uint64_t index,
		std::vector<ColliderRecord> &records,
		std::vector<PlacedCollider> &shapes,
		const scene::CollisionShapes *baked,
		ecs::Entity entity,
		const scene::Transform &transform,
		const scene::Collider &collider,
		const scene::Motion *motion,
		float deltaSeconds
	) {
		// A caller filling rows in parallel sizes both tables first and each
		// worker writes only its own index; a serial caller appends.
		const bool positional = index < records.size();
		if (positional) {
			records[index] = ColliderRecord{entity, collider.Layer, collider.Mask};
		} else {
			records.push_back(ColliderRecord{entity, collider.Layer, collider.Mask});
		}

		// **The placed shape, resolved here because this is where the two
		// components are already in hand.** The narrow phase used to do this
		// once per *pair* - twenty-five thousand times for ten thousand
		// colliders - and every one of those was a re-read of the
		// `Transform` this loop has just read. See `PlacedCollider`, which
		// carries the measurement.
		//
		// The table is looked up only for the kinds that name one, so a
		// world of boxes pays nothing for a feature it does not use.
		const collision::ConvexHull *hull = nullptr;
		const collision::TriangleMesh *mesh = nullptr;
		const collision::CompoundHull *compound = nullptr;
		if (baked != nullptr) {
			if (collider.Shape == scene::ShapeKind::Hull) {
				hull = baked->FindHull(collider.Geometry);
			} else if (collider.Shape == scene::ShapeKind::Mesh) {
				mesh = baked->FindMesh(collider.Geometry);
			} else if (collider.Shape == scene::ShapeKind::Compound) {
				compound = baked->FindCompound(collider.Geometry);
			}
		}

		PlacedCollider placed{
			ShapeInstance{transform.Frame, collider.Extent, collider.Shape, hull, mesh, compound},
			collider.Trigger,
			core::Vector3::Zero,
			core::Vector3::Zero,
		};
		placed.TouchDisabled = collider.TouchDisabled;
		const core::AABB bounds = ShapeReach(placed.Shape);
		core::AABB queryBounds = bounds;
		placed.MaximumRadius = bounds.Size().Magnitude() * 0.5f;
		if (motion != nullptr && deltaSeconds > 0.0f) {
			placed.LinearVelocity = motion->Linear;
			placed.AngularVelocity = motion->Angular;

			if (motion->Linear.MagnitudeSquared() > 0.0f || motion->Angular.MagnitudeSquared() > 0.0f) {
				const core::Vector3 margin{SPECULATIVE_DISTANCE, SPECULATIVE_DISTANCE, SPECULATIVE_DISTANCE};
				queryBounds = core::AABB{queryBounds.Minimum - margin, queryBounds.Maximum + margin};
			}
		}

		proxy = spatial::Proxy{index, bounds, collider.Layer};
		if (positional) {
			shapes[index] = placed;
		} else {
			shapes.push_back(placed);
		}
		return queryBounds;
	}

	// Whether a rewritten static entry differs in anything a contact reads.
	inline bool SameEntry(
		const ColliderRecord &wasRecord,
		const PlacedCollider &was,
		const ColliderRecord &record,
		const PlacedCollider &now
	) {
		return wasRecord.Layer == record.Layer && wasRecord.Mask == record.Mask &&
			   was.Trigger == now.Trigger && was.Shape.Frame.Position == now.Shape.Frame.Position &&
			   was.Shape.Frame.Rotation() == now.Shape.Frame.Rotation() &&
			   was.Shape.Extent == now.Shape.Extent && was.Shape.Shape == now.Shape.Shape &&
			   was.Shape.Hull == now.Shape.Hull && was.Shape.Mesh == now.Shape.Mesh &&
			   was.Shape.Compound == now.Shape.Compound;
	}

}
