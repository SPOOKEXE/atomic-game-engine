#pragma once

// Owner-thread admission and charging. Direct stages outside a scheduled tick
// retain their existing unlimited behavior, but never bypass a blocked store.
//
// A stage charges the budget of the physics root it works on, through its
// `PhysicsScope`. The store overloads charge the primary root's budget, for the
// admission and editable-mesh work that belongs to the world as a whole.

#include "RootScope.hpp"

#include <engine/ecs/Entity.hpp>
#include <engine/physics/WorkBudget.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/spatial/DynamicBvh.hpp>
#include <engine/spatial/HashGrid.hpp>
#include <engine/spatial/Query.hpp>

#include <algorithm>
#include <string_view>
#include <utility>
#include <vector>

namespace engine::physics {
	struct ShapeInstance;
	inline constexpr const char *PHYSICS_WORK_BUDGET_COMPONENT = "physics.PhysicsWorkBudget";
	void RegisterPhysicsWorkBudget();
	// @return Sorted instance ids whose collision bake waits for a later tick.
	std::vector<uint64_t> ReserveEditableMeshWork(ecs::Store &store);
	PhysicsWorkBudget *PreparedWorkBudgetMutable(ecs::Store &store);
	void BeginPhysicsWorkTick(ecs::Store &store);
	void FinishPhysicsWorkTick(ecs::Store &store);
	bool PhysicsWorkActive(const ecs::Store &store);
	void ChargePhysicsWork(ecs::Store &store, PhysicsWorkStage stage, uint64_t units);
	// @param limit Names the exceeded count cap and its values, or empty for work units.
	[[noreturn]] void FailPhysicsWork(ecs::Store &store, PhysicsWorkStage stage, std::string_view limit = {});
	// The same three against one root's budget.
	inline bool PhysicsWorkActive(const PhysicsScope &scope) {
		return scope.Budget != nullptr && scope.Budget->InProgress;
	}
	void ChargePhysicsWork(const PhysicsScope &scope, PhysicsWorkStage stage, uint64_t units);
	[[noreturn]] void
	FailPhysicsWork(const PhysicsScope &scope, PhysicsWorkStage stage, std::string_view limit = {});
	// @param what Names the counted rows in a refusal.
	void AdmitPhysicsCount(
		ecs::Store &store,
		PhysicsWorkStage stage,
		uint64_t count,
		uint64_t maximum,
		std::string_view what = "rows"
	);
	// Whether a moving body sits out the scheduled tick in progress. Always
	// false outside a tick, so direct stage calls simulate every body.
	inline bool PhysicsBodyParked(const PhysicsWorkBudget *budget, ecs::Entity body) {
		if (budget == nullptr || !budget->InProgress || !budget->Windowed) return false;
		if (!budget->ActiveBits.empty()) {
			// An id below `ActiveLow` wraps to far past the last word.
			const uint64_t offset = body.Id - budget->ActiveLow;
			if (offset / 64 >= budget->ActiveBits.size()) return true;
			return ((budget->ActiveBits[offset / 64] >> (offset % 64)) & 1u) == 0;
		}
		return !std::binary_search(budget->Active.begin(), budget->Active.end(), body.Id);
	}
	// Whether a joint row is solved in the scheduled tick in progress: inside
	// the cap `BeginPhysicsWorkTick` counted. Always true outside a tick, so
	// direct stage calls solve every joint.
	// The joint cap is the primary root's; a ViewportFrame root solves every joint.
	inline bool PhysicsJointAdmitted(const ecs::Store &store, const PhysicsScope &scope, ecs::Entity joint) {
		return !scope.Primary || !PhysicsWorkActive(scope) || scene::JointAdmitted(store, joint);
	}
	spatial::TraversalBudget PhysicsTraversalBudget(const PhysicsScope &scope);
	size_t RemainingPhysicsGridEntries(const PhysicsScope &scope);
	void FinishPhysicsTraversal(
		const PhysicsScope &scope,
		PhysicsWorkStage stage,
		const spatial::TraversalBudget &budget,
		size_t initial
	);
	uint64_t PhysicsShapeWork(const ShapeInstance &shape);
	void ChargePhysicsPairWork(
		const PhysicsScope &scope,
		PhysicsWorkStage stage,
		const ShapeInstance &first,
		const ShapeInstance &second
	);
	// The units `ChargePhysicsPairWork` would charge, saturating, without touching a
	// store. Worker threads total this and the owner charges the sum.
	//
	// @param reach How far the two may move towards each other, in metres.
	uint64_t PhysicsPairWork(const ShapeInstance &first, const ShapeInstance &second, float reach = 0.0f);
	// Keep unlimited direct calls on their original overload. Scheduled builds
	// charge the actual spatial traversal and admit generated entries in spatial.
	template <class... Arguments>
	void RebuildPhysicsGrid(const PhysicsScope &scope, spatial::HashGrid &grid, Arguments &&...arguments) {
		if (!PhysicsWorkActive(scope)) {
			grid.Rebuild(std::forward<Arguments>(arguments)...);
			return;
		}
		auto budget = PhysicsTraversalBudget(scope);
		const size_t initial = budget.Remaining;
		grid.Rebuild(std::forward<Arguments>(arguments)..., budget, RemainingPhysicsGridEntries(scope));
		FinishPhysicsTraversal(scope, PhysicsWorkStage::BroadphaseSync, budget, initial);
	}
	template <class... Arguments>
	void
	RebuildPhysicsGridParallel(const PhysicsScope &scope, spatial::HashGrid &grid, Arguments &&...arguments) {
		if (!PhysicsWorkActive(scope)) {
			grid.RebuildParallel(std::forward<Arguments>(arguments)...);
			return;
		}
		auto budget = PhysicsTraversalBudget(scope);
		const size_t initial = budget.Remaining;
		grid.RebuildParallel(
			std::forward<Arguments>(arguments)..., budget, RemainingPhysicsGridEntries(scope)
		);
		FinishPhysicsTraversal(scope, PhysicsWorkStage::BroadphaseSync, budget, initial);
	}
	template <class... Arguments>
	void RebuildPhysicsGridGenerated(
		const PhysicsScope &scope, spatial::HashGrid &grid, Arguments &&...arguments
	) {
		if (!PhysicsWorkActive(scope)) {
			grid.RebuildGenerated(std::forward<Arguments>(arguments)...);
			return;
		}
		auto budget = PhysicsTraversalBudget(scope);
		const size_t initial = budget.Remaining;
		grid.RebuildGenerated(
			std::forward<Arguments>(arguments)..., budget, RemainingPhysicsGridEntries(scope)
		);
		FinishPhysicsTraversal(scope, PhysicsWorkStage::BroadphaseSync, budget, initial);
	}
	template <class... Arguments>
	void RebuildPhysicsGridGeneratedParallel(
		const PhysicsScope &scope, spatial::HashGrid &grid, Arguments &&...arguments
	) {
		if (!PhysicsWorkActive(scope)) {
			grid.RebuildGeneratedParallel(std::forward<Arguments>(arguments)...);
			return;
		}
		auto budget = PhysicsTraversalBudget(scope);
		const size_t initial = budget.Remaining;
		grid.RebuildGeneratedParallel(
			std::forward<Arguments>(arguments)..., budget, RemainingPhysicsGridEntries(scope)
		);
		FinishPhysicsTraversal(scope, PhysicsWorkStage::BroadphaseSync, budget, initial);
	}
	inline void RebuildPhysicsTree(
		const PhysicsScope &scope, spatial::DynamicBvh &tree, std::span<const spatial::Proxy> proxies
	) {
		if (!PhysicsWorkActive(scope)) {
			tree.Rebuild(proxies);
			return;
		}
		auto budget = PhysicsTraversalBudget(scope);
		const size_t initial = budget.Remaining;
		tree.Rebuild(proxies, budget);
		FinishPhysicsTraversal(scope, PhysicsWorkStage::BroadphaseSync, budget, initial);
	}
	inline bool SyncPhysicsTree(
		const PhysicsScope &scope,
		spatial::DynamicBvh &tree,
		std::span<const spatial::Proxy> proxies,
		const spatial::DynamicBvhPreflight &preflight
	) {
		if (!PhysicsWorkActive(scope)) return tree.Sync(proxies, preflight);
		auto budget = PhysicsTraversalBudget(scope);
		const size_t initial = budget.Remaining;
		const bool synchronized = tree.Sync(proxies, preflight, budget);
		FinishPhysicsTraversal(scope, PhysicsWorkStage::BroadphaseSync, budget, initial);
		return synchronized;
	}

	template <class... Arguments>
	spatial::QueryResult QueryPhysicsOverlap(const PhysicsScope &scope, Arguments &&...arguments) {
		if (!PhysicsWorkActive(scope)) return spatial::OverlapBox(std::forward<Arguments>(arguments)...);
		auto budget = PhysicsTraversalBudget(scope);
		const size_t initial = budget.Remaining;
		const auto found = spatial::OverlapBox(std::forward<Arguments>(arguments)..., budget);
		FinishPhysicsTraversal(scope, PhysicsWorkStage::Continuous, budget, initial);
		return found;
	}
	template <class... Arguments>
	spatial::QueryResult QueryPhysicsShapeCast(const PhysicsScope &scope, Arguments &&...arguments) {
		if (!PhysicsWorkActive(scope)) return spatial::ShapeCast(std::forward<Arguments>(arguments)...);
		auto budget = PhysicsTraversalBudget(scope);
		const size_t initial = budget.Remaining;
		const auto found = spatial::ShapeCast(std::forward<Arguments>(arguments)..., budget);
		FinishPhysicsTraversal(scope, PhysicsWorkStage::Continuous, budget, initial);
		return found;
	}
}
