#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/WorldMembership.hpp>

#include <vector>

namespace engine::scene {

	namespace {
		using ecs::Entity;
		using ecs::Hierarchy;
		using ecs::NULL_ENTITY;
		using ecs::Store;

		// Past this many changed tree rows a full walk is the cheaper answer.
		constexpr size_t LOCAL_SYNC_LIMIT = 4096;

		// A walk's next row and whether its parent is presented.
		struct PendingRow {
			Entity Row;
			bool Presented = false;
		};

		// Scratch only; cleared on entry. Per thread because whichever worker
		// claimed a world ticks it.
		std::vector<PendingRow> &Pending() {
			static thread_local std::vector<PendingRow> pending;
			return pending;
		}
		std::vector<Entity> &Marks() {
			static thread_local std::vector<Entity> marks;
			return marks;
		}
		std::vector<Entity> &Clears() {
			static thread_local std::vector<Entity> clears;
			return clears;
		}
		// The same pair for `InsideWorld`.
		std::vector<Entity> &EnterMarks() {
			static thread_local std::vector<Entity> marks;
			return marks;
		}
		std::vector<Entity> &EnterClears() {
			static thread_local std::vector<Entity> clears;
			return clears;
		}
		// The same pair for `Unpresented`.
		std::vector<Entity> &HideMarks() {
			static thread_local std::vector<Entity> marks;
			return marks;
		}
		std::vector<Entity> &HideClears() {
			static thread_local std::vector<Entity> clears;
			return clears;
		}

		// `ViewportFrame` is registered by `gui`, which `scene` does not link,
		// so it is found by name. Invalid until gui's classes are registered,
		// and then nothing is a viewport.
		ecs::ClassId ViewportFrameClass() {
			return ecs::Classes::Find(core::Name("ViewportFrame"));
		}

		// Whether `entity` is a ViewportFrame or inside one.
		bool InViewport(const Store &store, Entity entity, ecs::ClassId viewport) {
			if (!viewport.IsValid()) return false;
			for (Entity at = entity; at != NULL_ENTITY; at = store.ParentOf(at))
				if (store.IsA(at, viewport)) return true;
			return false;
		}

		// Whether `entity` is Workspace or under it. A world with no Workspace
		// has no storage to tell apart, so everything in it is in the world.
		bool InWorld(const Store &store, Entity entity, Entity workspace) {
			if (workspace == NULL_ENTITY) return true;
			for (Entity at = entity; at != NULL_ENTITY; at = store.ParentOf(at)) {
				if (at == workspace) return true;
			}
			return false;
		}

		// Queues `entity` to carry or lose the markers. Structural writes wait
		// until the walk is over. `inside` is `inWorld` in a world that has a
		// Workspace, and false in one that has none.
		void Decide(const Store &store, Entity entity, bool inWorld, bool inside, bool presented) {
			const bool marked = store.Has<OutsideWorld>(entity);
			if (inWorld && marked)
				Clears().push_back(entity);
			else if (!inWorld && !marked)
				Marks().push_back(entity);
			const bool entered = store.Has<InsideWorld>(entity);
			if (!inside && entered)
				EnterClears().push_back(entity);
			else if (inside && !entered)
				EnterMarks().push_back(entity);
			const bool hidden = store.Has<Unpresented>(entity);
			if (presented && hidden)
				HideClears().push_back(entity);
			else if (!presented && !hidden)
				HideMarks().push_back(entity);
		}

		// Walks `root` and everything under it, which all share its world
		// answer. Presentation also turns on below a ViewportFrame.
		void DecideSubtree(
			Store &store,
			Entity root,
			bool inWorld,
			bool hasWorkspace,
			bool parentPresented,
			ecs::ClassId viewport,
			WorldMembershipMemo &memo
		) {
			std::vector<PendingRow> &pending = Pending();
			pending.clear();
			pending.push_back({root, parentPresented});
			while (!pending.empty()) {
				const PendingRow current = pending.back();
				pending.pop_back();
				memo.Parents[current.Row.Id] = store.ParentOf(current.Row).Id;
				const bool presented =
					inWorld || current.Presented || (viewport.IsValid() && store.IsA(current.Row, viewport));
				Decide(store, current.Row, inWorld, inWorld && hasWorkspace, presented);
				store.EachChild(current.Row, [presented](Entity child) {
					Pending().push_back({child, presented});
				});
			}
		}

		void Apply(Store &store) {
			for (const Entity entity : Marks())
				store.Set(entity, OutsideWorld{});
			for (const Entity entity : Clears())
				store.Remove<OutsideWorld>(entity);
			for (const Entity entity : EnterMarks())
				store.Set(entity, InsideWorld{});
			for (const Entity entity : EnterClears())
				store.Remove<InsideWorld>(entity);
			for (const Entity entity : HideMarks())
				store.Set(entity, Unpresented{});
			for (const Entity entity : HideClears())
				store.Remove<Unpresented>(entity);
		}

		void ClearScratch() {
			Marks().clear();
			Clears().clear();
			EnterMarks().clear();
			EnterClears().clear();
			HideMarks().clear();
			HideClears().clear();
		}

		void FullWalk(Store &store, WorldMembershipMemo &memo, Entity workspace) {
			ENGINE_PROFILE_CAT("world membership.walk", core::ProfileCategory::ECS);
			memo.Parents.clear();
			const ecs::ClassId viewport = ViewportFrameClass();
			store.Each<const Hierarchy>([&](Entity entity, const Hierarchy &hierarchy) {
				if (hierarchy.Parent != NULL_ENTITY) return;
				DecideSubtree(
					store,
					entity,
					workspace == NULL_ENTITY || entity == workspace,
					workspace != NULL_ENTITY,
					false,
					viewport,
					memo
				);
			});
			// A marker left on a row that is no longer an instance.
			store.Query<const OutsideWorld>().Without<Hierarchy>().Each(
				[&](Entity entity, const OutsideWorld &) { Clears().push_back(entity); }
			);
			store.Query<const InsideWorld>().Without<Hierarchy>().Each(
				[&](Entity entity, const InsideWorld &) { EnterClears().push_back(entity); }
			);
			store.Query<const Unpresented>().Without<Hierarchy>().Each(
				[&](Entity entity, const Unpresented &) { HideClears().push_back(entity); }
			);
			memo.ParentsKept = memo.Parents.size();
			core::Metrics::Count("scene.world_membership.walks", 1);
		}

		// Re-decides only subtrees whose root changed parent. False, having
		// changed nothing, when the change records cannot say what moved.
		bool LocalSync(Store &store, WorldMembershipMemo &memo, Entity workspace) {
			if (store.ComponentClearedChangeVersion<Hierarchy>() > memo.HierarchyWrites ||
				store.ComponentChangeVersion<ecs::InstanceClass>() != memo.ClassWrites ||
				store.ComponentMembershipVersion<ecs::InstanceClass>() != memo.ClassMembership ||
				workspace.Id != memo.Workspace)
				return false;
			std::vector<Entity> moved;
			bool overflow = false;
			store.EachChanged<const Hierarchy>([&](Entity entity, const Hierarchy &hierarchy) {
				if (overflow) return;
				const auto known = memo.Parents.find(entity.Id);
				if (known == memo.Parents.end() || known->second != hierarchy.Parent.Id) {
					moved.push_back(entity);
					overflow = moved.size() > LOCAL_SYNC_LIMIT;
				}
			});
			if (overflow) return false;
			for (const Entity root : moved) {
				if (!store.Alive(root) || !store.Has<Hierarchy>(root)) continue;
				// Moving Workspace or one of its ancestors re-roots everything.
				if (workspace != NULL_ENTITY && (root == workspace || InWorld(store, workspace, root)))
					return false;
			}
			const ecs::ClassId viewport = ViewportFrameClass();
			for (const Entity root : moved) {
				if (!store.Alive(root) || !store.Has<Hierarchy>(root)) continue;
				DecideSubtree(
					store,
					root,
					InWorld(store, root, workspace),
					workspace != NULL_ENTITY,
					InViewport(store, store.ParentOf(root), viewport),
					viewport,
					memo
				);
			}
			// Destroyed rows leave entries behind.
			if (memo.Parents.size() > memo.ParentsKept * 2 + LOCAL_SYNC_LIMIT) {
				std::erase_if(memo.Parents, [&store](const auto &entry) {
					return !store.Alive(Entity(entry.first));
				});
				memo.ParentsKept = memo.Parents.size();
			}
			return true;
		}
	}

	size_t SyncWorldMembership(Store &store) {
		ENGINE_PROFILE_CAT("world membership", core::ProfileCategory::ECS);
		store.Observe<Hierarchy>();
		store.Observe<ecs::InstanceClass>();
		if (!store.HasResource<WorldMembershipMemo>()) store.SetResource(WorldMembershipMemo{});
		WorldMembershipMemo &memo = *store.ResourceMutable<WorldMembershipMemo>();

		const uint64_t writes = store.ComponentChangeVersion<Hierarchy>();
		const uint64_t membership = store.ComponentMembershipVersion<Hierarchy>();
		if (memo.Fresh && writes == memo.HierarchyWrites && membership == memo.HierarchyMembership &&
			store.ComponentChangeVersion<ecs::InstanceClass>() == memo.ClassWrites &&
			store.ComponentMembershipVersion<ecs::InstanceClass>() == memo.ClassMembership)
			return store.CountMatching<OutsideWorld>();

		const Entity workspace = WorkspaceOf(store);
		ClearScratch();
		if (!memo.Fresh || !LocalSync(store, memo, workspace)) {
			ClearScratch();
			FullWalk(store, memo, workspace);
		}
		Apply(store);

		// Re-read: `Apply` and `SetResource` above may have moved the memo.
		WorldMembershipMemo &kept = *store.ResourceMutable<WorldMembershipMemo>();
		kept.Fresh = true;
		kept.Workspace = workspace.Id;
		kept.HierarchyWrites = store.ComponentChangeVersion<Hierarchy>();
		kept.HierarchyMembership = store.ComponentMembershipVersion<Hierarchy>();
		kept.ClassWrites = store.ComponentChangeVersion<ecs::InstanceClass>();
		kept.ClassMembership = store.ComponentMembershipVersion<ecs::InstanceClass>();
		return store.CountMatching<OutsideWorld>();
	}

	bool IsPresented(const Store &store, Entity instance) {
		return !store.Has<Unpresented>(instance);
	}

	void RegisterPresentedWorldMembership(ecs::Scheduler &scheduler) {
		scheduler.Add(
			"scene.world-membership.present",
			ecs::Phase::PreRender,
			[](Store &store) { (void)SyncWorldMembership(store); },
			ecs::SystemOrder{
				{},
				{},
				{"aim-surface-cameras",
				 "build-ribbons",
				 "collect-instances",
				 "collect-replicated",
				 "evaluate-animations",
				 "resolve-attachments",
				 "resolve-bones"},
				{"script-render-stepped"}
			}
		);
	}
}
