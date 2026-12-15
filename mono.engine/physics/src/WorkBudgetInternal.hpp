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
#include <limits>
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
	// Builds an index of the world's colliders: `build(budget, entries)` runs a
	// scheduled one and `direct()` one outside a tick.
	//
	// A build is a few passes over rows `PhysicsWorkLimits::Colliders` has already
	// admitted, and `GridEntries` bounds what it generates. The tick is charged
	// `units` and not each pass, so a world that opens with half a million bodies
	// awake is slow for a while and not ended.
	template <class Build, class Direct>
	void BuildPhysicsIndex(const PhysicsScope &scope, uint64_t units, Build &&build, Direct &&direct) {
		if (!PhysicsWorkActive(scope)) {
			direct();
			return;
		}
		ChargePhysicsWork(scope, PhysicsWorkStage::BroadphaseSync, units);
		spatial::TraversalBudget budget{std::numeric_limits<size_t>::max()};
		build(budget, RemainingPhysicsGridEntries(scope));
		if (budget.Exhausted) FailPhysicsWork(scope, PhysicsWorkStage::BroadphaseSync);
		scope.Budget->GridEntriesUsed += budget.GeneratedEntries;
	}
	inline void RebuildPhysicsGrid(
		const PhysicsScope &scope, spatial::HashGrid &grid, std::span<const spatial::Proxy> proxies
	) {
		BuildPhysicsIndex(
			scope,
			proxies.size(),
			[&](spatial::TraversalBudget &budget, size_t entries) { grid.Rebuild(proxies, budget, entries); },
			[&] { grid.Rebuild(proxies); }
		);
	}
	inline void RebuildPhysicsGridParallel(
		const PhysicsScope &scope,
		spatial::HashGrid &grid,
		std::span<const spatial::Proxy> proxies,
		const spatial::HashGrid::RangeDispatcher &dispatcher
	) {
		BuildPhysicsIndex(
			scope,
			proxies.size(),
			[&](spatial::TraversalBudget &budget, size_t entries) {
				grid.RebuildParallel(proxies, dispatcher, budget, entries);
			},
			[&] { grid.RebuildParallel(proxies, dispatcher); }
		);
	}
	template <class Fill>
	void RebuildPhysicsGridGenerated(
		const PhysicsScope &scope, spatial::HashGrid &grid, size_t count, Fill &&fill, bool measure
	) {
		BuildPhysicsIndex(
			scope,
			count,
			[&](spatial::TraversalBudget &budget, size_t entries) {
				grid.RebuildGenerated(count, fill, measure, budget, entries);
			},
			[&] { grid.RebuildGenerated(count, fill, measure); }
		);
	}
	// The grid of what stands still, built whole when a world opens and seldom
	// after. Nothing of the tick's is charged.
	template <class Fill>
	void RebuildResidentGrid(
		const PhysicsScope &scope, spatial::HashGrid &grid, size_t count, Fill &&fill, bool measure
	) {
		BuildPhysicsIndex(
			scope,
			0,
			[&](spatial::TraversalBudget &budget, size_t entries) {
				grid.RebuildGenerated(count, fill, measure, budget, entries);
			},
			[&] { grid.RebuildGenerated(count, fill, measure); }
		);
	}
	template <class Fill>
	void RebuildPhysicsGridGeneratedParallel(
		const PhysicsScope &scope,
		spatial::HashGrid &grid,
		size_t count,
		Fill &&fill,
		const spatial::HashGrid::RangeDispatcher &dispatcher,
		bool measure
	) {
		BuildPhysicsIndex(
			scope,
			count,
			[&](spatial::TraversalBudget &budget, size_t entries) {
				grid.RebuildGeneratedParallel(count, fill, dispatcher, measure, budget, entries);
			},
			[&] { grid.RebuildGeneratedParallel(count, fill, dispatcher, measure); }
		);
	}
	inline void RebuildPhysicsTree(
		const PhysicsScope &scope, spatial::DynamicBvh &tree, std::span<const spatial::Proxy> proxies
	) {
		BuildPhysicsIndex(
			scope,
			proxies.size(),
			[&](spatial::TraversalBudget &budget, size_t) { tree.Rebuild(proxies, budget); },
			[&] { tree.Rebuild(proxies); }
		);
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
