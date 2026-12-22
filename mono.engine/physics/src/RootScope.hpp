#pragma once

// Which physics root a pipeline stage works on, and that root's own state.
//
// A world has one physics scene per physics root (`scene::PhysicsRoot`):
// Workspace, and each ViewportFrame whose `PhysicsEnabled` is true. Every
// stage takes a `PhysicsScope` and touches only its root's rows and its root's
// state, so two roots never read or write each other's data. See "One
// physics world per physics root" in this module's `AGENTS.md`.
//
// **The primary root keeps the resources it always had.** `PhysicsWorld`,
// `PhysicsWorkBudget` and `JointState` stay store resources, so a world with no
// physics-enabled ViewportFrame costs exactly what it did before roots existed,
// and every reader outside this module (queries, debug views, benchmarks) still
// finds Workspace's world where it always was. A ViewportFrame root's state
// lives in `PhysicsRootWorlds`, one entry per root.

#include "JointsInternal.hpp"

#include <engine/ecs/Entity.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/WorkBudget.hpp>
#include <engine/scene/WorldMembership.hpp>

#include <cstdint>
#include <map>
#include <vector>

namespace engine::physics {

	// One ViewportFrame root's physics state, owned by `PhysicsRootWorlds`.
	//
	// @since v0.26
	struct PhysicsRootState {
		// Its broad phase, contacts, islands, solver arrays and weld poses.
		PhysicsWorld World;
		// Its work accounting. Limits are copied from the primary root's each
		// tick; the count of work done is its own.
		PhysicsWorkBudget Budget;
		// Its joint anchors.
		JointState Joints;
		// Set when one of its steps ran out of budget. The root stops stepping
		// until its frame is detached and attached again; Workspace goes on.
		bool Failed = false;
	};

	// The ViewportFrame roots' state, keyed by the root instance's id. Iterated
	// in id order, which is what keeps stepping several roots deterministic.
	//
	// Derived: a snapshot writes nothing and a load starts every root fresh, as
	// `PhysicsWorld` does for its own indexes.
	//
	// @since v0.26
	struct PhysicsRootWorlds {
		std::map<uint64_t, PhysicsRootState> Roots;
		// What `TakeRootStatics` took for the step, for all of the roots.
		std::vector<ecs::Entity> Changed;
	};

	inline constexpr const char *PHYSICS_ROOT_WORLDS_COMPONENT = "physics.PhysicsRootWorlds";

	// Registers `PhysicsRootWorlds`. Called by `RegisterPhysicsComponents`.
	void RegisterPhysicsRootWorlds();

	// What one stage works on.
	//
	// The pointers are resolved when the scope is made and stay valid while no
	// resource is added to the store, which no stage does. Make a scope per
	// system run rather than keeping one across ticks.
	//
	// @since v0.26
	struct PhysicsScope {
		// The root instance. Null for the primary root of a world with no
		// Workspace.
		ecs::Entity Root;
		// Workspace's root, or the single scene of a world with no Workspace.
		// Its rows are those without `OutsideWorld` and without
		// `scene::PhysicsRootMember`.
		bool Primary = true;
		// The root's physics state, or null when the world was never prepared.
		PhysicsWorld *World = nullptr;
		// Where its work is charged, or null for unlimited.
		PhysicsWorkBudget *Budget = nullptr;
		// Its joint anchors, or null when joints have nowhere to keep them.
		JointState *Joints = nullptr;
		// A ViewportFrame root's: the rows that may have become, stopped being or
		// moved as a still collider of any world since the step before. Null
		// sends the root to look at every row.
		const std::vector<ecs::Entity> *Changed = nullptr;
	};

	// The primary root's scope: the store's own resources.
	//
	// @param store The world.
	// @return The scope; its `World` is null for a world never prepared.
	PhysicsScope PrimaryScope(ecs::Store &store);

	// A ViewportFrame root's scope.
	//
	// @param root  The root instance.
	// @param state Its state in `PhysicsRootWorlds`.
	// @return The scope.
	PhysicsScope RootScope(ecs::Entity root, PhysicsRootState &state);

	// The physics world `body` belongs to: its ViewportFrame root's, the
	// primary one, or null for an inert row or an unprepared world.
	//
	// @param store The world.
	// @param body  Any row.
	// @return The world, or `nullptr`.
	const PhysicsWorld *WorldOfBody(const ecs::Store &store, ecs::Entity body);
	PhysicsWorld *WorldOfBodyMutable(ecs::Store &store, ecs::Entity body);

	// The physics world of the root instance `root`: the primary world for a
	// null root or for Workspace, a ViewportFrame root's own world, or null for
	// anything else.
	//
	// @param store The world.
	// @param root  A root instance, or `ecs::NULL_ENTITY`.
	// @return The world, or `nullptr`.
	const PhysicsWorld *WorldOfRoot(const ecs::Store &store, ecs::Entity root);

	// Narrows a query to the rows of `scope`'s root, per archetype. For a
	// ViewportFrame root this keeps every ViewportFrame root's rows, so the
	// walk still asks `InScopeRow` of each one it visits.
	//
	// @param selection A `Store::Query` selection.
	// @param scope     The root.
	// @return The same selection, for chaining.
	template <class Selection> Selection &Scoped(Selection &&selection, const PhysicsScope &scope) {
		if (scope.Primary) return selection.template Without<scene::OutsideWorld, scene::PhysicsRootMember>();
		return selection.template With<scene::PhysicsRootMember>();
	}

	// Whether a row a `Scoped` walk visited belongs to `scope`. Always true for
	// the primary root, whose filter is exact.
	//
	// @param store The world.
	// @param row   A row the walk visited.
	// @param scope The root.
	// @return Whether the row is the root's.
	inline bool InScopeRow(const ecs::Store &store, ecs::Entity row, const PhysicsScope &scope) {
		if (scope.Primary) return true;
		const scene::PhysicsRootMember *member = store.Get<scene::PhysicsRootMember>(row);
		return member != nullptr && member->Root == scope.Root;
	}

	// How many rows of `scope`'s root a selection matches. `make` returns a
	// fresh `Store::Query` selection, which this narrows with `Scoped`. The
	// primary root's answer is the archetype count; a ViewportFrame root's is a
	// walk over the ViewportFrame roots' rows.
	//
	// @param store The world.
	// @param scope The root.
	// @param make  Returns the selection to count.
	// @return The count.
	template <class Make>
	size_t CountScoped(const ecs::Store &store, const PhysicsScope &scope, Make &&make) {
		if (scope.Primary) return Scoped(make(), scope).Count();
		size_t count = 0;
		Scoped(make(), scope).Each([&](ecs::Entity row, const auto &...) {
			count += InScopeRow(store, row, scope) ? 1 : 0;
		});
		return count;
	}

	// Whether any row belongs to `scope`, for a lookup that did not come from
	// a `Scoped` walk.
	//
	// @param store The world.
	// @param row   Any row.
	// @param scope The root.
	// @return Whether the row is the root's.
	inline bool InScope(const ecs::Store &store, ecs::Entity row, const PhysicsScope &scope) {
		if (scope.Primary)
			return !store.Has<scene::OutsideWorld>(row) && !store.Has<scene::PhysicsRootMember>(row);
		return InScopeRow(store, row, scope);
	}

	// Adds, keeps and drops `PhysicsRootWorlds` entries to match the
	// ViewportFrame roots `SyncWorldMembership` last marked. A root that lost
	// its tag, or was destroyed, drops its state; one that gained it starts
	// fresh.
	//
	// @param store The world.
	// @return The state, or `nullptr` when there are no ViewportFrame roots.
	PhysicsRootWorlds *SyncPhysicsRoots(ecs::Store &store);

	// The pipeline stages, each against one root. The public overloads without
	// a scope run the primary root.
	//
	// `ApplyPersistentLoads` wakes loaded dynamic bodies, applies `RigidBody`
	// linear and angular damping as drag, then adds their persistent forces and
	// torques to velocities for one step. It runs immediately before integration.
	void ApplyPersistentLoads(ecs::Store &store, const PhysicsScope &scope);
	void IntegrateMotion(ecs::Store &store, const PhysicsScope &scope);
	void SweepFastBodies(ecs::Store &store, const PhysicsScope &scope);
	void SyncBroadphase(ecs::Store &store, const PhysicsScope &scope);
	void BroadPhase(ecs::Store &store, const PhysicsScope &scope);
	void NarrowPhase(ecs::Store &store, const PhysicsScope &scope);
	void Solve(ecs::Store &store, const PhysicsScope &scope);
	void Publish(ecs::Store &store, const PhysicsScope &scope);
}
