#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/Visibility.hpp>

#include <cstdint>
#include <vector>

namespace engine::scene {

	namespace {
		using ecs::Entity;
		using ecs::Hierarchy;
		using ecs::NULL_ENTITY;
		using ecs::Store;

		// The walk's stack, kept between calls so a steady scene allocates
		// nothing.
		//
		// **Scratch and only scratch**: it is cleared on entry and carries no
		// meaning across calls, so reusing it cannot make one tick depend on the
		// last. `thread_local` rather than a member because a world is ticked by
		// whichever worker claimed it - two worlds syncing at once must not share
		// one buffer, and which worker runs which world is not this function's to
		// know.
		std::vector<Entity> &Stack() {
			static thread_local std::vector<Entity> stack;
			return stack;
		}

		// --- the fold --------------------------------------------------------
		//
		// `gui/Compile.cpp`'s and `studio/Hierarchy.cpp`'s, kept identical on
		// purpose: the same constant, the same finaliser, the same order
		// dependence. Three signatures in one repository that mix differently
		// are three things a reviewer has to hold separately, and none of them
		// is more correct than the others.

		constexpr uint64_t GOLDEN = 0x9E3779B97F4A7C15ull;

		// splitmix64's finaliser: the cheapest mix that avalanches every input
		// bit across all sixty-four output ones.
		//
		// **Not `std::hash`.** The standard says nothing about what it
		// produces, so two builds of this program may disagree. Nothing here
		// crosses a process - the comparison is this frame against the last,
		// in one store - but a hash whose value is a property of the compiler
		// is one nobody can write a test for, and the test is what keeps the
		// field list honest.
		constexpr uint64_t Scramble(uint64_t value) {
			value ^= value >> 30;
			value *= 0xBF58476D1CE4E5B9ull;
			value ^= value >> 27;
			value *= 0x94D049BB133111EBull;
			value ^= value >> 31;
			return value;
		}

		// The order distinguishes component channels; a commutative combine
		// would let identical changes in different channels cancel.
		constexpr uint64_t Fold(uint64_t running, uint64_t term) {
			return (running ^ Scramble(term)) * GOLDEN;
		}

		// Whether a row's own state says it is drawn: authored so, or shown on this
		// machine alone.
		bool IsShown(const Store &store, Entity entity, const Visual &visual) {
			if (visual.Visible) return true;
			// A restored row reads 0 until its viewer shows it again.
			const LocalReveal *reveal = store.Get<LocalReveal>(entity);
			return reveal != nullptr && reveal->Share != 0.0f;
		}

		// Every input to the walk and to Workspace's class-based root lookup.
		// The memo is world-owned, so no store address belongs in its key.
		uint64_t Signature(Store &store) {
			store.Observe<Hierarchy>();
			store.Observe<Visual>();
			store.Observe<ecs::InstanceClass>();

			// Epochs survive ClearChanges. Membership catches destruction and
			// same-count replacement; class writes can change the chosen service
			// without changing a hierarchy link. Class ancestry is immutable.
			uint64_t stamp = 0;
			stamp = Fold(stamp, store.ComponentChangeVersion<Hierarchy>());
			stamp = Fold(stamp, store.ComponentMembershipVersion<Hierarchy>());
			stamp = Fold(stamp, store.ComponentChangeVersion<Visual>());
			stamp = Fold(stamp, store.ComponentMembershipVersion<Visual>());
			stamp = Fold(stamp, store.ComponentMembershipVersion<LocalReveal>());
			stamp = Fold(stamp, store.ComponentChangeVersion<ecs::InstanceClass>());
			stamp = Fold(stamp, store.ComponentMembershipVersion<ecs::InstanceClass>());
			return stamp;
		}

		// The inputs that decide which entities are Workspace descendants
		// carrying a `Visual`: everything in `Signature` but `Visual` writes and
		// reveals. While this holds still, only `IsShown` can change the answer.
		uint64_t Structure(Store &store) {
			uint64_t stamp = 0;
			stamp = Fold(stamp, store.ComponentChangeVersion<Hierarchy>());
			stamp = Fold(stamp, store.ComponentMembershipVersion<Hierarchy>());
			stamp = Fold(stamp, store.ComponentMembershipVersion<Visual>());
			stamp = Fold(stamp, store.ComponentChangeVersion<ecs::InstanceClass>());
			stamp = Fold(stamp, store.ComponentMembershipVersion<ecs::InstanceClass>());
			return stamp;
		}

		// Whether `entity` sits somewhere under `workspace`, not counting itself.
		bool UnderWorkspace(const Store &store, Entity entity, Entity workspace) {
			if (workspace == NULL_ENTITY || entity == workspace) return false;
			for (Entity at = store.ParentOf(entity); at != NULL_ENTITY; at = store.ParentOf(at)) {
				if (at == workspace) return true;
			}
			return false;
		}

		// Tags an entity that was not drawn last frame, seeding its previous
		// frame from where it is so it does not interpolate in from wherever it
		// was created. The walk below explains why this is the one place that
		// may. `Set` is structural, so nothing read before it survives it.
		void Appear(Store &store, Entity entity, uint8_t mark) {
			if (const Transform *placed = store.Get<Transform>(entity); placed != nullptr) {
				if (PreviousTransform *previous = store.GetUnobserved<PreviousTransform>(entity);
					previous != nullptr) {
					previous->Frame = placed->Frame;
				}
			}
			store.Set(entity, Rendered{mark, {}});
		}

		// Gives one entity the tag its own `Visual` and ancestry call for.
		void Reconcile(Store &store, Entity entity, bool underWorkspace) {
			const Visual *visual = store.Get<Visual>(entity);
			const bool wanted = underWorkspace && visual != nullptr && IsShown(store, entity, *visual);
			const bool tagged = store.Has<Rendered>(entity);
			if (wanted && !tagged)
				Appear(store, entity, 0);
			else if (!wanted && tagged)
				store.Remove<Rendered>(entity);
		}

		// Brings every tag in line with its row's `Visible` flag, assuming the
		// tree around it is already answered. A column pass over `Visual`.
		// `workspace` may be null, and is then looked up only if needed.
		void ReconcileFlags(Store &store, Entity workspace) {
			ENGINE_PROFILE_CAT("sync rendered.flags", engine::core::ProfileCategory::ECS);
			std::vector<Entity> &hide = Stack();
			hide.clear();
			static thread_local std::vector<Entity> show;
			show.clear();
			store.Each<const Visual>([&](Entity entity, const Visual &visual) {
				const bool tagged = store.Has<Rendered>(entity), shown = IsShown(store, entity, visual);
				if (tagged && !shown)
					hide.push_back(entity);
				else if (!tagged && shown)
					show.push_back(entity);
			});
			for (const Entity entity : hide) {
				store.Remove<Rendered>(entity);
			}
			if (!show.empty()) {
				// Visible and untagged is ordinary outside Workspace, so only
				// these pay for the lookup and the ancestry walk.
				if (workspace == NULL_ENTITY) workspace = WorkspaceOf(store);
				for (const Entity entity : show) {
					if (UnderWorkspace(store, entity, workspace)) Appear(store, entity, 0);
				}
			}
		}

		// Past this many changed rows a full walk is the cheaper answer.
		constexpr size_t VISIBILITY_SYNC_LIMIT = 4096;

		// Reconciles only what the changed `Hierarchy` rows can reach.
		//
		// `Visual` is not read from change records: presentation systems write
		// it after this sync and before the next clear, so its records are
		// rarely complete. The caller follows with the flag pass instead.
		//
		// A changed tree row is either a moved entity, whose whole subtree may
		// have entered or left Workspace, or a parent or sibling whose links
		// moved around it, which changes nothing below. The remembered parent
		// tells the two apart. Returns false, having changed nothing, when the
		// change is one only the full walk answers.
		bool SyncLocally(Store &store, RenderedSignature &memo) {
			static thread_local std::vector<Entity> moved;
			static thread_local std::vector<Entity> touched;
			moved.clear();
			touched.clear();
			store.EachChanged<const Hierarchy>([&](Entity entity, const Hierarchy &hierarchy) {
				const auto known = memo.Parents.find(entity.Id);
				if (known == memo.Parents.end() || known->second != hierarchy.Parent.Id)
					moved.push_back(entity);
				else
					touched.push_back(entity);
			});
			if (moved.size() + touched.size() > VISIBILITY_SYNC_LIMIT) return false;

			// Workspace is the lowest-id root of its class. The remembered one
			// still answers while it is such a root and no changed row became
			// another candidate.
			const Entity workspace = memo.Workspace;
			const ecs::ClassId service = ecs::Classes::Find(core::Name("Workspace"));
			if (!store.Alive(workspace) || store.ParentOf(workspace) != NULL_ENTITY ||
				!store.IsA(workspace, service)) {
				return false;
			}
			bool rival = false;
			store.EachChanged<const ecs::InstanceClass>([&](Entity entity, const ecs::InstanceClass &) {
				rival = rival || (entity != workspace && store.IsA(entity, service));
			});
			if (rival) return false;
			for (const Entity root : moved) {
				// Moving Workspace or one of its ancestors re-roots everything.
				if (root == workspace || store.IsA(root, service) || UnderWorkspace(store, workspace, root))
					return false;
			}
			// Spawned and destroyed rows leave entries behind.
			if (memo.Parents.size() > memo.ParentsKept * 2 + VISIBILITY_SYNC_LIMIT) {
				std::erase_if(memo.Parents, [&store](const auto &entry) {
					return !store.Alive(Entity(entry.first));
				});
				memo.ParentsKept = memo.Parents.size();
			}

			std::vector<Entity> &pending = Stack();
			for (const Entity root : moved) {
				const bool under = UnderWorkspace(store, root, workspace);
				pending.clear();
				pending.push_back(root);
				while (!pending.empty()) {
					const Entity current = pending.back();
					pending.pop_back();
					store.EachChild(current, [](Entity child) { Stack().push_back(child); });
					Reconcile(store, current, under);
				}
				memo.Parents[root.Id] = store.ParentOf(root).Id;
			}
			for (const Entity entity : touched) {
				memo.Parents[entity.Id] = store.ParentOf(entity).Id;
				Reconcile(store, entity, UnderWorkspace(store, entity, workspace));
			}

			if (store.ComponentMembershipVersion<Visual>() != memo.VisualMembership ||
				store.ComponentChangeVersion<Visual>() != memo.VisualWrites ||
				store.ComponentMembershipVersion<LocalReveal>() != memo.RevealMembership)
				ReconcileFlags(store, workspace);
			// A row that lost `Visual` or `Hierarchy` reports no change of its own.
			if ((store.ComponentMembershipVersion<Hierarchy>() != memo.HierarchyMembership ||
				 store.ComponentMembershipVersion<Visual>() != memo.VisualMembership) &&
				store.CountMatching<Rendered>() != store.CountMatching<Rendered, Visual, Hierarchy>()) {
				std::vector<Entity> &stale = Stack();
				stale.clear();
				store.Each<const Rendered>([&](Entity entity, const Rendered &) {
					if (!store.Has<Visual>(entity) || !store.Has<Hierarchy>(entity)) stale.push_back(entity);
				});
				for (const Entity entity : stale) {
					store.Remove<Rendered>(entity);
				}
			}
			return true;
		}

		// Records the epochs a later local sync starts from.
		void Consume(Store &store, RenderedSignature &memo) {
			memo.HierarchyWrites = store.ComponentChangeVersion<Hierarchy>();
			memo.VisualWrites = store.ComponentChangeVersion<Visual>();
			memo.ClassWrites = store.ComponentChangeVersion<ecs::InstanceClass>();
			memo.HierarchyMembership = store.ComponentMembershipVersion<Hierarchy>();
			memo.VisualMembership = store.ComponentMembershipVersion<Visual>();
			memo.RevealMembership = store.ComponentMembershipVersion<LocalReveal>();
		}

	}

	size_t SyncRendered(Store &store) {
		ENGINE_PROFILE_CAT("sync rendered", engine::core::ProfileCategory::ECS);

		uint64_t stamp = 0;
		{
			ENGINE_PROFILE_CAT("sync rendered.revision", engine::core::ProfileCategory::ECS);
			stamp = Signature(store);
		}

		// --- the early-out: has anything the answer depends on moved? --------
		//
		// On a steady frame the epochs settle this before Workspace lookup,
		// which otherwise scans every hierarchy row to find the service.
		//
		// **A memo, not a hook.** `scene/AGENTS.md` argues that this tag is
		// derived by a sweep rather than maintained at every reparent, because
		// ancestry is not local and no set of hooks is ever complete. Nothing
		// here maintains anything: the passes below re-derive the tag from the
		// tree the moment it, a `Visual` or a class moves, and what is skipped is
		// work that would have written back exactly the rows already present.
		// The argument survives, which is the thing a reviewer should check first.
		//
		// The resource is created here rather than by `InstallServices`,
		// because this function is the only thing that reads or writes it and
		// a fixture nobody could explain is worse than a lazy one. It is
		// registered explicitly in `RegisterSceneComponents` - an unregistered
		// resource type is minted under the compiler's spelling and
		// `Store::Save` then refuses the world.
		if (!store.HasResource<RenderedSignature>()) {
			store.SetResource(RenderedSignature{});
		}

		RenderedSignature &memo = *store.ResourceMutable<RenderedSignature>();

		if (memo.Fresh != 0 && memo.Stamp == stamp) {
			// **Counted rather than remembered.** The sweep leaves every
			// surviving row with `Mark` at zero, so the number of rows
			// carrying the tag *is* the answer this returns, and
			// `CountMatching` keeps its query per store rather than building
			// one per call. Caching the count in the resource instead would be
			// a second copy of a derived fact, which is the thing `ecs`'s own
			// invariants open by refusing.
			ENGINE_PROFILE_CAT("sync rendered.count", engine::core::ProfileCategory::ECS);
			return store.CountMatching<Rendered>();
		}

		// --- the flag pass: the tree held still and only `Visual` was written --
		//
		// A walk reads exactly one field of `Visual`, `Visible`, and a hidden
		// entity's children are still walked, so with the structure unchanged
		// the tag is right for every entity whose `Visible` agrees with it.
		// Scanning `Visual` rows for a disagreement is a column pass instead of
		// a tree walk; a scene that animates colour or transparency every tick
		// was re-walking thousands of parts to change nothing.
		const uint64_t structure = Structure(store);
		if (memo.Fresh != 0 && memo.Structure == structure) {
			ReconcileFlags(store, NULL_ENTITY);
			memo.Stamp = stamp;
			Consume(store, memo);
			const size_t rendered = store.CountMatching<Rendered>();
			core::Metrics::SetGauge("scene.rendered", static_cast<double>(rendered));
			return rendered;
		}

		// --- the local pass: a few rows moved or were relinked -----------------
		//
		// Change records are only complete while no clear has discarded a write
		// this memo has not consumed.
		if (memo.Fresh != 0 && store.ComponentClearedChangeVersion<Hierarchy>() <= memo.HierarchyWrites &&
			store.ComponentClearedChangeVersion<ecs::InstanceClass>() <= memo.ClassWrites) {
			bool local = false;
			{
				ENGINE_PROFILE_CAT("sync rendered.local", engine::core::ProfileCategory::ECS);
				local = SyncLocally(store, memo);
			}
			if (local) {
				memo.Stamp = stamp;
				memo.Structure = structure;
				Consume(store, memo);
				const size_t rendered = store.CountMatching<Rendered>();
				core::Metrics::SetGauge("scene.rendered", static_cast<double>(rendered));
				return rendered;
			}
		}

		const Entity workspace = WorkspaceOf(store);
		memo.Stamp = stamp;
		memo.Structure = structure;
		memo.Workspace = workspace;
		memo.Fresh = 1;
		// A full walk consumed changes the memo never saw, so it is rebuilt from
		// the walk. Workspace is a root by definition.
		memo.Parents.clear();
		if (workspace != NULL_ENTITY) memo.Parents[workspace.Id] = NULL_ENTITY.Id;

		// --- the walk: mark every visible descendant of Workspace ------------
		//
		// Depth first over an explicit stack. Recursion would put the depth of
		// the scene onto the C stack, and a scene's depth is the author's to
		// choose - the same reason `InstanceGetDescendants` spells its walk out
		// in the bindings.
		//
		// A world with no Workspace marks nothing and the sweep below then
		// clears everything, which is the empty screen `Visibility.hpp` argues
		// for rather than a scene that draws its own storage.
		if (workspace != NULL_ENTITY) {
			ENGINE_PROFILE_CAT("sync rendered.walk", engine::core::ProfileCategory::ECS);
			std::vector<Entity> &pending = Stack();
			pending.clear();
			pending.push_back(workspace);

			while (!pending.empty()) {
				const Entity current = pending.back();
				pending.pop_back();

				// Children collected before the row is touched. `Set` below is
				// structural and may move `current`'s row; entity handles
				// survive that and component pointers do not, so nothing read
				// here may outlive it.
				const size_t before = pending.size();
				store.EachChild(current, [&pending](Entity child) { pending.push_back(child); });
				// Only a parent's subtree is worth not walking later; a leaf
				// missing from the memo costs a local pass exactly itself.
				if (pending.size() != before) memo.Parents[current.Id] = store.ParentOf(current).Id;

				// **The Workspace itself is not drawn.** It is a service - a
				// container with a place in the tree and nothing to render -
				// and it carries no `Visual` anyway. Skipped explicitly because
				// "is a descendant of" is the rule, and a thing is not a
				// descendant of itself.
				if (current == workspace) {
					continue;
				}

				// Not every descendant is drawable, and that is ordinary rather
				// than exceptional: a `Folder`, a `Script`, a `Camera` and a
				// model's own node all sit in `Workspace` and none of them has a
				// `Visual`. They are walked *through* - their children may well
				// be parts - and not marked.
				const Visual *visual = store.Get<Visual>(current);
				if (visual == nullptr || !IsShown(store, current, *visual)) {
					continue;
				}

				// **`GetUnobserved` and not `GetMutable`, and the difference is
				// not a micro-optimisation.** A mutable pointer handed out by
				// `GetMutable` counts as a write, and a write marks a dirty bit
				// in any table carrying a `DirtyBits` column - which in the
				// studio is every table holding a `Transform`, because that one
				// is watched. So this line used to do `state.Changes++` once per
				// rendered entity per `PreRender` frame, setting a bit nothing
				// reads and permanently falsifying the invariant
				// `physics/SyncBroadphase.cpp` states and depends on: *"an
				// unchanged counter means nothing authored has happened."* Its
				// outer gate never held and two dirty-bit scans ran every tick
				// for nothing. `gui/Compile.hpp` rests on the same counter.
				//
				// Safe here **only** because of the rule in `Visibility.hpp`:
				// nothing outside this function may add, remove or write a
				// `Rendered`, so there is no observer whose change could be
				// lost by not reporting this one. If that rule is ever relaxed,
				// this line goes back to `GetMutable` in the same commit.
				if (Rendered *mark = store.GetUnobserved<Rendered>(current); mark != nullptr) {
					mark->Mark = 1;
					continue;
				}

				// --- it was not drawn last frame ------------------------------
				//
				// **A thing that has just appeared did not come from anywhere,
				// and the draw list has to be told.** `client::BuildDrawList`
				// interpolates `PreviousTransform` towards `Transform`, and a
				// row that has only just arrived carries whatever previous frame
				// it was *created* with - the identity, for anything
				// `Instance.new` made and a script then placed. Drawing that
				// interpolation is a part flying in from the origin for as long
				// as it takes the next tick's `capture-previous` to run: at 300
				// frames against a 60 Hz tick, five frames of it. That is the
				// flash `examples/Slide.luau` shows on every block it spawns.
				//
				// **Seeded here rather than in `PlaceInstance`, which
				// deliberately does not touch it.** An authored write to a part
				// already on screen *is* motion, and clearing the previous frame
				// there turns every scripted animation in the engine into
				// stepped motion at the tick rate - `Part.cpp` carries that
				// refutation and it still stands. The difference is *appearing*
				// versus *moving*, and this branch is the one place that knows
				// which of the two happened.
				//
				// It covers the same fault arriving by three other doors: an
				// entity replicated into a world, one whose `Visible` was turned
				// back on after being moved while hidden, and one reparented
				// into `Workspace` from somewhere outside it. None of them
				// travelled from where they were last drawn, because they were
				// not drawn.
				//
				// **Before the `Set`, because that is structural.** A row may
				// move when a component is added, and a pointer read before it
				// does not survive - the same rule the child walk above obeys.
				//
				// `GetUnobserved` for the reason the `Rendered` write above
				// gives: this is presentation state derived by this pass, and
				// marking a dirty bit for it would falsify "an unchanged counter
				// means nothing authored has happened" for every table holding a
				// `Transform`.
				Appear(store, current, 1);
			}
		}

		// --- the sweep: drop the tag from everything the walk did not mark ----
		//
		// This is what makes the pass correct without hooking every reparent:
		// an entity that left `Workspace`, was hidden, or had its ancestor
		// moved is simply one the walk did not reach, and it loses the tag here
		// whatever the reason was.
		//
		// `Remove` inside `Each` is deferred by the store until the loop ends,
		// so the rows are not moved underneath the iteration that asked for it.
		size_t rendered = 0;
		{
			ENGINE_PROFILE_CAT("sync rendered.sweep", engine::core::ProfileCategory::ECS);
			store.Each<Rendered>([&store, &rendered](Entity entity, Rendered &tag) {
				if (tag.Mark == 0) {
					store.Remove<Rendered>(entity);
					return;
				}

				// Cleared for the next pass, which is what keeps the field zero
				// everywhere a snapshot or a comparison can see it.
				tag.Mark = 0;
				rendered++;
			});
		}

		// **A gauge and not a counter**: this is a level, and how many entities
		// a world is drawing is the first number to ask for when the answer to
		// "why is nothing on screen" is "everything left the walk".
		memo.ParentsKept = memo.Parents.size();
		Consume(store, memo);
		core::Metrics::SetGauge("scene.rendered", static_cast<double>(rendered));
		ENGINE_TRACE("{} entity/entities are rendered", rendered);
		return rendered;
	}
}
