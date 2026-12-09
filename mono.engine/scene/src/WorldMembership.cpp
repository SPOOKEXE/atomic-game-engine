#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/characters/Characters.hpp>

#include <utility>
#include <vector>

namespace engine::scene {

	namespace {
		using ecs::Entity;
		using ecs::Hierarchy;
		using ecs::NULL_ENTITY;
		using ecs::Store;

		// Past this many changed tree rows a full walk is the cheaper answer.
		constexpr size_t LOCAL_SYNC_LIMIT = 4096;

		// A walk's next row, whether its parent is presented, and the nearest
		// physics-enabled ViewportFrame at or above its parent (null for none).
		struct PendingRow {
			Entity Row;
			bool Presented = false;
			Entity SubRoot;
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
		// The same pair for `PhysicsRoot`.
		std::vector<Entity> &RootMarks() {
			static thread_local std::vector<Entity> marks;
			return marks;
		}
		std::vector<Entity> &RootClears() {
			static thread_local std::vector<Entity> clears;
			return clears;
		}
		// `PhysicsRootMember` writes (row, root) and removals.
		std::vector<std::pair<Entity, Entity>> &MemberSets() {
			static thread_local std::vector<std::pair<Entity, Entity>> sets;
			return sets;
		}
		std::vector<Entity> &MemberClears() {
			static thread_local std::vector<Entity> clears;
			return clears;
		}

		// `ViewportFrame` is registered by `gui`, which `scene` does not link,
		// so it is found by name. Invalid until gui's classes are registered,
		// and then nothing is a viewport.
		ecs::ClassId ViewportFrameClass() {
			return ecs::Classes::Find(core::Name("ViewportFrame"));
		}

		// The tag a ViewportFrame carries while `PhysicsEnabled` is true.
		// Invalid until gui registers it, and then no frame is a physics root.
		ecs::ComponentId ViewportPhysicsFlag() {
			return ecs::Components::Find(core::Name(VIEWPORT_PHYSICS_COMPONENT));
		}

		// What the walk needs to tell a physics-enabled ViewportFrame apart.
		struct RootClasses {
			ecs::ClassId Viewport;
			ecs::ComponentId Flag;
		};

		RootClasses FindRootClasses() {
			return RootClasses{ViewportFrameClass(), ViewportPhysicsFlag()};
		}

		bool IsSubRoot(const Store &store, Entity entity, const RootClasses &classes) {
			return classes.Viewport.IsValid() && classes.Flag.IsValid() &&
				   store.HasComponent(entity, classes.Flag) && store.IsA(entity, classes.Viewport);
		}

		// The nearest physics-enabled ViewportFrame at or above `entity`.
		Entity NearestSubRoot(const Store &store, Entity entity, const RootClasses &classes) {
			if (!classes.Flag.IsValid()) return NULL_ENTITY;
			for (Entity at = entity; at != NULL_ENTITY; at = store.ParentOf(at))
				if (IsSubRoot(store, at, classes)) return at;
			return NULL_ENTITY;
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
		void Decide(
			const Store &store,
			Entity entity,
			bool inWorld,
			bool inside,
			bool presented,
			bool root,
			Entity subRoot
		) {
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
			const bool rooted = store.Has<PhysicsRoot>(entity);
			if (root && !rooted)
				RootMarks().push_back(entity);
			else if (!root && rooted)
				RootClears().push_back(entity);
			const PhysicsRootMember *member = store.Get<PhysicsRootMember>(entity);
			if (subRoot == NULL_ENTITY) {
				if (member != nullptr) MemberClears().push_back(entity);
			} else if (member == nullptr || member->Root != subRoot) {
				MemberSets().emplace_back(entity, subRoot);
			}
		}

		// Walks `root` and everything under it, which all share its world
		// answer. Presentation also turns on below a ViewportFrame, and a
		// physics-enabled ViewportFrame becomes the physics root of everything
		// under it.
		void DecideSubtree(
			Store &store,
			Entity root,
			bool inWorld,
			Entity workspace,
			bool parentPresented,
			Entity parentSubRoot,
			const RootClasses &classes,
			WorldMembershipMemo &memo
		) {
			std::vector<PendingRow> &pending = Pending();
			pending.clear();
			pending.push_back({root, parentPresented, parentSubRoot});
			while (!pending.empty()) {
				const PendingRow current = pending.back();
				pending.pop_back();
				memo.Parents[current.Row.Id] = store.ParentOf(current.Row).Id;
				const bool viewport = classes.Viewport.IsValid() && store.IsA(current.Row, classes.Viewport);
				const bool presented = inWorld || current.Presented || viewport;
				const bool subRoot = viewport && IsSubRoot(store, current.Row, classes);
				const bool physicsRoot = subRoot || (workspace != NULL_ENTITY && current.Row == workspace);
				Decide(
					store,
					current.Row,
					inWorld,
					inWorld && workspace != NULL_ENTITY,
					presented,
					physicsRoot,
					current.SubRoot
				);
				const Entity below = subRoot ? current.Row : current.SubRoot;
				store.EachChild(current.Row, [presented, below](Entity child) {
					Pending().push_back({child, presented, below});
				});
			}
		}

		// A body that changed physics root arrives awake. Sleep is the body's
		// `Motion` taken away plus a record in the world it slept in, and the
		// new world has no such record, so without a `Motion` it would sit in
		// that world as static geometry. Anchored parts have no `Simulated`,
		// and character limbs (tool and accessory handles) go without `Motion`
		// on purpose; both are left alone.
		void WakeRehomed(Store &store, Entity entity) {
			if (store.Has<Motion>(entity) || !store.Has<Simulated>(entity) ||
				store.Has<CharacterLimb>(entity))
				return;
			const RigidBody *body = store.Get<RigidBody>(entity);
			if (body == nullptr || body->Kind != BodyKind::Dynamic) return;
			store.Set(entity, Motion{});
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
			for (const Entity entity : RootMarks())
				store.Set(entity, PhysicsRoot{});
			for (const Entity entity : RootClears())
				store.Remove<PhysicsRoot>(entity);
			for (const auto &[entity, root] : MemberSets()) {
				store.Set(entity, PhysicsRootMember{root});
				WakeRehomed(store, entity);
			}
			for (const Entity entity : MemberClears()) {
				store.Remove<PhysicsRootMember>(entity);
				if (!store.Has<OutsideWorld>(entity)) WakeRehomed(store, entity);
			}
		}

		void ClearScratch() {
			Marks().clear();
			Clears().clear();
			EnterMarks().clear();
			EnterClears().clear();
			HideMarks().clear();
			HideClears().clear();
			RootMarks().clear();
			RootClears().clear();
			MemberSets().clear();
			MemberClears().clear();
		}

		void FullWalk(Store &store, WorldMembershipMemo &memo, Entity workspace) {
			ENGINE_PROFILE_CAT("world membership.walk", core::ProfileCategory::ECS);
			memo.Parents.clear();
			const RootClasses classes = FindRootClasses();
			store.Each<const Hierarchy>([&](Entity entity, const Hierarchy &hierarchy) {
				if (hierarchy.Parent != NULL_ENTITY) return;
				DecideSubtree(
					store,
					entity,
					workspace == NULL_ENTITY || entity == workspace,
					workspace,
					false,
					NULL_ENTITY,
					classes,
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
			store.Query<const PhysicsRoot>().Without<Hierarchy>().Each(
				[&](Entity entity, const PhysicsRoot &) { RootClears().push_back(entity); }
			);
			store.Query<const PhysicsRootMember>().Without<Hierarchy>().Each(
				[&](Entity entity, const PhysicsRootMember &) { MemberClears().push_back(entity); }
			);
			memo.ParentsKept = memo.Parents.size();
			core::Metrics::Count("scene.world_membership.walks", 1);
		}

		// Membership version of the ViewportFrame physics tag, or zero before
		// gui registers it. A frame gaining or losing the tag re-walks.
		uint64_t FlagMembership(const Store &store) {
			const ecs::ComponentId flag = ViewportPhysicsFlag();
			return flag.IsValid() ? store.ComponentMembershipVersion(flag) : 0;
		}

		// Re-decides only subtrees whose root changed parent. False, having
		// changed nothing, when the change records cannot say what moved.
		bool LocalSync(Store &store, WorldMembershipMemo &memo, Entity workspace) {
			if (store.ComponentClearedChangeVersion<Hierarchy>() > memo.HierarchyWrites ||
				FlagMembership(store) != memo.PhysicsFlagMembership ||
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
			const RootClasses classes = FindRootClasses();
			for (const Entity root : moved) {
				if (!store.Alive(root) || !store.Has<Hierarchy>(root)) continue;
				const Entity parent = store.ParentOf(root);
				DecideSubtree(
					store,
					root,
					InWorld(store, root, workspace),
					workspace,
					InViewport(store, parent, classes.Viewport),
					NearestSubRoot(store, parent, classes),
					classes,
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
		if (const ecs::ComponentId flag = ViewportPhysicsFlag(); flag.IsValid()) store.Observe(flag);
		if (!store.HasResource<WorldMembershipMemo>()) store.SetResource(WorldMembershipMemo{});
		WorldMembershipMemo &memo = *store.ResourceMutable<WorldMembershipMemo>();

		const uint64_t writes = store.ComponentChangeVersion<Hierarchy>();
		const uint64_t membership = store.ComponentMembershipVersion<Hierarchy>();
		if (memo.Fresh && writes == memo.HierarchyWrites && membership == memo.HierarchyMembership &&
			FlagMembership(store) == memo.PhysicsFlagMembership &&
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
		kept.PhysicsFlagMembership = FlagMembership(store);
		return store.CountMatching<OutsideWorld>();
	}

	bool PhysicsInert(const Store &store, Entity instance) {
		return store.Has<OutsideWorld>(instance) && !store.Has<PhysicsRootMember>(instance);
	}

	Entity PhysicsRootOf(const Store &store, Entity instance) {
		if (const PhysicsRootMember *member = store.Get<PhysicsRootMember>(instance)) return member->Root;
		if (store.Has<OutsideWorld>(instance)) return NULL_ENTITY;
		return WorkspaceOf(store);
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
