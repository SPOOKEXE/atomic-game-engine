#pragma once

// The colliders that cannot move: anchored parts and sleepers.
//
// There may be a million of them and a tick touches a handful, so nothing here
// looks at them all. `ecs::TakeMembership` names the rows that came, went, fell
// asleep or woke, the change lists name the ones written, and each is put right
// by itself.
//
// They are indexed twice. `PhysicsWorld::StaticIndex` is a grid that is built
// whole, and holds most of them. `PhysicsWorld::LooseStatics` is a tree that
// takes one at a time, and holds those that came or moved since the grid was
// built; the grid's old entry for such a slot is skipped. Once the tree or
// the skipped entries grow to half the grid, the grid is built again from the
// records, which costs what the edits since the last time have already earned.
// So it is when one sync moves an eighth of it, a crater in voxel ground: one
// build is cheaper than that many inserts.
//
// @tier L8 · shared

#include "RootScope.hpp"

#include <engine/ecs/Entity.hpp>
#include <engine/ecs/StoreFwd.hpp>

#include <cstddef>

namespace engine::scene {
	class ColliderShapes;
}

namespace engine::physics {

	// Whether a collider is part of this world at all. One made on a viewer's
	// own machine is drawn and does not collide, unless it is terrain, which
	// every host builds alike.
	bool ClientLocalForPhysics(ecs::Store &store, const PhysicsScope &scope, ecs::Entity entity);

	struct ColliderAdmission {
		ecs::Store *Store = nullptr;
		const PhysicsScope *Scope = nullptr;
		// How many of the root's colliders are a viewer's own. None asks nothing.
		size_t Local = 0;

		bool operator()(ecs::Entity entity) const {
			return InScopeRow(*Store, entity, *Scope) &&
				   (Local == 0 || !ClientLocalForPhysics(*Store, *Scope, entity));
		}
	};

	// Brings the static colliders up to date with the store, and lists the ones
	// that changed under something in `PhysicsWorld::Disturbed`.
	//
	// @param expected How many there should be, counted from the archetypes. A
	//                 difference after the edits gathers them all again.
	// @param baked    What geometry each collider has.
	void SyncStaticColliders(
		ecs::Store &store,
		const PhysicsScope &scope,
		const ColliderAdmission &admitted,
		size_t expected,
		const scene::ColliderShapes &baked
	);

	// Takes what changed under the ViewportFrame roots since their last step, in
	// one list for all of them, so a world full of frames keeps one. Called once
	// before each step they take.
	void TakeRootStatics(ecs::Store &store, PhysicsRootWorlds &roots);

	// Stops the store keeping that list, for a world whose last root is gone.
	void ForgetRootStatics(ecs::Store &store);
}
