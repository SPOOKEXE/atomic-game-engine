#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/MembershipJournal.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/characters/Characters.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <span>
#include <utility>
#include <vector>

namespace engine::scene {

	namespace {
		using ecs::Entity;
		using ecs::Hierarchy;
		using ecs::NULL_ENTITY;
		using ecs::Store;
		using ParentEntry = WorldMembershipMemo::ParentEntry;

		// Up to this many moved rows are always answered one by one. Past it, and
		// past half of the tree, a full walk is the cheaper answer.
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

		// Queues a row that is no longer an instance to lose every marker.
		void QueueClears(const Store &store, Entity entity) {
			if (store.Has<OutsideWorld>(entity)) Clears().push_back(entity);
			if (store.Has<InsideWorld>(entity)) EnterClears().push_back(entity);
			if (store.Has<Unpresented>(entity)) HideClears().push_back(entity);
			if (store.Has<PhysicsRoot>(entity)) RootClears().push_back(entity);
			if (store.Has<PhysicsRootMember>(entity)) MemberClears().push_back(entity);
		}

		// The entry of `row` in `Parents`, or null.
		ParentEntry *KnownParent(WorldMembershipMemo &memo, uint64_t row) {
			const auto known = std::lower_bound(
				memo.Parents.begin(), memo.Parents.end(), row, [](const ParentEntry &entry, uint64_t key) {
					return entry.Row < key;
				}
			);
			return known != memo.Parents.end() && known->Row == row ? &*known : nullptr;
		}

		// Records `row`'s parent. An entry already in `Parents` is updated in
		// place; a new one waits in `NewParents` until `SettleParents`.
		void RememberParent(WorldMembershipMemo &memo, uint64_t row, uint64_t parent) {
			if (ParentEntry *known = KnownParent(memo, row); known != nullptr)
				known->Parent = parent;
			else
				memo.NewParents.push_back({row, parent});
		}

		// Records whether `row` is a ViewportFrame, and one with physics.
		void RememberViewport(WorldMembershipMemo &memo, uint64_t row, bool viewport, bool subRoot) {
			if (viewport)
				memo.Viewports[row] = subRoot;
			else if (!memo.Viewports.empty())
				memo.Viewports.erase(row);
		}

		// Sorts the entries `RememberParent` queued into `Parents`. A sync that
		// walks no row twice queues none twice.
		void SettleParents(WorldMembershipMemo &memo) {
			if (memo.NewParents.empty()) return;
			const auto byRow = [](const ParentEntry &a, const ParentEntry &b) { return a.Row < b.Row; };
			std::sort(memo.NewParents.begin(), memo.NewParents.end(), byRow);
			const size_t kept = memo.Parents.size();
			memo.Parents.insert(memo.Parents.end(), memo.NewParents.begin(), memo.NewParents.end());
			std::inplace_merge(
				memo.Parents.begin(),
				memo.Parents.begin() + static_cast<ptrdiff_t>(kept),
				memo.Parents.end(),
				byRow
			);
			memo.NewParents.clear();
			memo.NewParents.shrink_to_fit();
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
				RememberParent(memo, current.Row.Id, store.ParentOf(current.Row).Id);
				const bool viewport = classes.Viewport.IsValid() && store.IsA(current.Row, classes.Viewport);
				const bool presented = inWorld || current.Presented || viewport;
				const bool subRoot = viewport && IsSubRoot(store, current.Row, classes);
				RememberViewport(memo, current.Row.Id, viewport, subRoot);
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

		// Tags go on and off in bulk, so a first walk that tags every row of a
		// table moves the table whole instead of copying it a row at a time.
		void Apply(Store &store) {
			store.TagEach<OutsideWorld>(Marks());
			store.UntagEach<OutsideWorld>(Clears());
			store.TagEach<InsideWorld>(EnterMarks());
			store.UntagEach<InsideWorld>(EnterClears());
			store.TagEach<Unpresented>(HideMarks());
			store.UntagEach<Unpresented>(HideClears());
			store.TagEach<PhysicsRoot>(RootMarks());
			store.UntagEach<PhysicsRoot>(RootClears());
			for (const auto &[entity, root] : MemberSets()) {
				// From one frame to another it leaves and arrives, which is what a
				// cache of either frame's rows is told about.
				if (store.Has<PhysicsRootMember>(entity)) store.Remove<PhysicsRootMember>(entity);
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
			ENGINE_DELTA("scene.membership.tree.walk");
			memo.Parents.clear();
			memo.NewParents.clear();
			memo.Viewports.clear();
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
			// Every row was new to the cleared list, so it all sits in
			// `NewParents`; hand it over and sort it once.
			memo.Parents.swap(memo.NewParents);
			std::sort(
				memo.Parents.begin(), memo.Parents.end(), [](const ParentEntry &a, const ParentEntry &b) {
					return a.Row < b.Row;
				}
			);
			memo.NewParents = {};
			memo.ParentsKept = memo.Parents.size();
			core::Metrics::Count("scene.world_membership.walks", 1);
		}

		// Membership version of the ViewportFrame physics tag, or zero before
		// gui registers it. A frame gaining or losing the tag re-walks.
		uint64_t FlagMembership(const Store &store) {
			const ecs::ComponentId flag = ViewportPhysicsFlag();
			return flag.IsValid() ? store.ComponentMembershipVersion(flag) : 0;
		}

		// Takes every row whose answer may have moved since the last sync, sorted
		// by id and each named once: rows that gained or lost their tree node,
		// their class or the physics tag, and rows whose node or class was
		// written. The journal keeps the writes a clear took away, and the change
		// lists hold the ones since.
		//
		// @return False when the list is not whole, and every row has to be read.
		bool TakeChanged(Store &store, std::vector<Entity> &changed) {
			static const core::Name READER("scene.WorldMembership");
			const std::array<ecs::ComponentId, 3> subjects{
				ecs::Components::Of<Hierarchy>(),
				ecs::Components::Of<ecs::InstanceClass>(),
				ViewportPhysicsFlag()
			};
			const std::span<const ecs::ComponentId> all(subjects);
			const bool complete = ecs::TakeMembership(
				store, READER, all.first(subjects[2].IsValid() ? 3 : 2), changed, all.first(2)
			);
			if (!complete) return false;
			for (const std::span<const Entity> written :
				 {store.ChangedEntitiesOf<Hierarchy>(), store.ChangedEntitiesOf<ecs::InstanceClass>()})
				changed.insert(changed.end(), written.begin(), written.end());
			std::sort(changed.begin(), changed.end(), [](Entity a, Entity b) { return a.Id < b.Id; });
			changed.erase(std::unique(changed.begin(), changed.end()), changed.end());
			return true;
		}

		bool Holds(const std::vector<Entity> &sorted, Entity entity) {
			return std::binary_search(sorted.begin(), sorted.end(), entity, [](Entity a, Entity b) {
				return a.Id < b.Id;
			});
		}

		// What the rows above one row say about it.
		struct Above {
			// Under a row that is walked itself, which answers for this one too.
			bool Covered = false;
			bool InWorld = false;
			bool InViewport = false;
			Entity SubRoot = NULL_ENTITY;
		};

		Above LookAbove(
			const Store &store,
			Entity row,
			Entity workspace,
			const RootClasses &classes,
			const std::vector<Entity> &moved
		) {
			Above above;
			// A world with no Workspace has no storage to tell apart, so
			// everything in it is in the world.
			above.InWorld = workspace == NULL_ENTITY || row == workspace;
			for (Entity at = store.ParentOf(row); at != NULL_ENTITY; at = store.ParentOf(at)) {
				if (Holds(moved, at)) {
					above.Covered = true;
					return above;
				}
				if (at == workspace) above.InWorld = true;
				if (!classes.Viewport.IsValid() || !store.IsA(at, classes.Viewport)) continue;
				above.InViewport = true;
				if (above.SubRoot == NULL_ENTITY && IsSubRoot(store, at, classes)) above.SubRoot = at;
			}
			return above;
		}

		// Whether a listed instance has to be walked: it is new, it has another
		// parent, or it became or stopped being a ViewportFrame or a physics
		// root. A row whose sibling or child links changed around it has not.
		bool Moved(const Store &store, WorldMembershipMemo &memo, Entity row, const RootClasses &classes) {
			const ParentEntry *known = KnownParent(memo, row.Id);
			if (known == nullptr || known->Parent != store.ParentOf(row).Id) return true;
			const bool viewport = classes.Viewport.IsValid() && store.IsA(row, classes.Viewport);
			const auto held = memo.Viewports.find(row.Id);
			if ((held != memo.Viewports.end()) != viewport) return true;
			return viewport && held->second != IsSubRoot(store, row, classes);
		}

		// Re-decides only the subtrees whose root is one of `changed` and moved.
		// False when a full walk has to answer, or answers sooner.
		bool LocalSync(
			Store &store, WorldMembershipMemo &memo, Entity workspace, const std::vector<Entity> &changed
		) {
			ENGINE_PROFILE_CAT("world membership.local", core::ProfileCategory::ECS);
			ENGINE_DELTA("scene.membership.moved.sync");
			if (workspace.Id != memo.Workspace) return false;
			const RootClasses classes = FindRootClasses();
			const size_t limit = std::max(LOCAL_SYNC_LIMIT, memo.Parents.size() / 2);
			std::vector<Entity> moved;
			for (const Entity row : changed) {
				if (store.Has<Hierarchy>(row)) {
					if (!Moved(store, memo, row, classes)) continue;
					moved.push_back(row);
					if (moved.size() > limit) return false;
					continue;
				}
				memo.Viewports.erase(row.Id);
				if (!store.Alive(row)) continue;
				QueueClears(store, row);
				// Named as its own parent, so it counts as new if it is an
				// instance again.
				if (ParentEntry *known = KnownParent(memo, row.Id); known != nullptr) known->Parent = row.Id;
			}
			// Moving Workspace or one of its ancestors re-roots everything.
			for (Entity at = workspace; at != NULL_ENTITY; at = store.ParentOf(at))
				if (Holds(moved, at)) return false;

			for (const Entity root : moved) {
				const Above above = LookAbove(store, root, workspace, classes, moved);
				if (above.Covered) continue;
				DecideSubtree(
					store, root, above.InWorld, workspace, above.InViewport, above.SubRoot, classes, memo
				);
			}
			SettleParents(memo);
			// Destroyed rows leave entries behind.
			if (memo.Parents.size() > memo.ParentsKept * 2 + LOCAL_SYNC_LIMIT) {
				std::erase_if(memo.Parents, [&store](const ParentEntry &entry) {
					return !store.Alive(Entity(entry.Row));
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
		{
			// Taking the list may add the journal, which moves the memo.
			std::vector<Entity> changed;
			const bool listed = TakeChanged(store, changed);
			WorldMembershipMemo &memory = *store.ResourceMutable<WorldMembershipMemo>();
			if (!listed || !memory.Fresh || !LocalSync(store, memory, workspace, changed)) {
				ClearScratch();
				FullWalk(store, memory, workspace);
			}
		}
		{
			ENGINE_PROFILE_CAT("world membership.apply", core::ProfileCategory::ECS);
			Apply(store);
		}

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
