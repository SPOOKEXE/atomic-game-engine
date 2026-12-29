#pragma once

// Which instances are in the world: `Workspace` and its descendants.
//
// Roblox simulates a part only while it is under Workspace. Everything else in
// the tree - `ServerStorage`, `ReplicatedStorage`, a template under
// `StarterGui`, an instance a script has not parented yet - is storage. The
// renderer already follows that rule through `Rendered` (see Visibility.hpp);
// physics did not, so an imported tower defence game with its maps kept in
// ServerStorage collided with, and rebuilt its static index over, about 200k
// stored parts it never showed.
//
// A world with no Workspace at all has nothing to call storage, so nothing in it
// is marked.
//
// `OutsideWorld` marks instances that are not in the world, and `InsideWorld`
// marks the ones that are. Rows that are not instances at all - a test's bare
// Transform and Collider, a benchmark's bodies - carry neither, and count as in
// the world. So does an instance created since the last sync. That is why walks
// skip storage with `Without<OutsideWorld>()`: `With<InsideWorld>()` would drop
// those rows, and every row of a world with no Workspace.
//
// The same sweep marks physics roots. `Workspace` is one, and so is each
// `ViewportFrame` whose `PhysicsEnabled` is true: it carries `PhysicsRoot`, and
// everything below it carries `PhysicsRootMember`, so physics simulates it in
// a world of its own even though it is `OutsideWorld`. A change of that
// property re-walks the tree.
//
// Kept by `SyncWorldMembership`, a sweep in the same spirit as `SyncRendered`:
// derived from the tree, never maintained by reparent hooks. After the first
// full walk it reads a `MembershipJournal` of what was added, moved or
// destroyed and re-walks only those subtrees. It walks everything again after a
// load, when another Workspace answers, or when most of the tree is new.
//
// @tier L7 · shared

#include <engine/ecs/Entity.hpp>
#include <engine/ecs/StoreFwd.hpp>

#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace engine::ecs {
	class Scheduler;
}

namespace engine::scene {

	// On an instance that is not Workspace or one of its descendants.
	//
	// Derived; written only by `SyncWorldMembership`. Never replicated or saved
	// as authored data: every host derives its own from its own tree.
	//
	// @since v0.26
	struct OutsideWorld {};

	// On an instance that is Workspace or one of its descendants.
	//
	// Once synced, every instance row (one with `Hierarchy`) carries exactly
	// one of `InsideWorld` and `OutsideWorld`, unless the world has no
	// Workspace, when it carries neither. A row with no `Hierarchy` never
	// carries either. Use it for "instances in Workspace" only where a row
	// the sync has not yet seen may be left out.
	//
	// Derived; written only by `SyncWorldMembership`, like `OutsideWorld`.
	//
	// @since v0.26
	struct InsideWorld {};

	// On an instance that is neither in the world nor a `ViewportFrame` or
	// inside one: what Roblox never shows, so nothing animates or skins it.
	// Every `Unpresented` row is also `OutsideWorld`; a ViewportFrame's
	// contents are `OutsideWorld` but not `Unpresented`.
	//
	// Derived; written only by `SyncWorldMembership`, like `OutsideWorld`.
	//
	// @since v0.26
	struct Unpresented {};

	// On the root of an isolated physics scene: `Workspace`, and a
	// `ViewportFrame` while its `PhysicsEnabled` property is true. Bodies under
	// different roots never touch, and each root's broad phase, contacts,
	// solver data, joints and budget live apart; see `physics/AGENTS.md`.
	//
	// Derived; written only by `SyncWorldMembership`, like `OutsideWorld`. The
	// authored half is the ViewportFrame's `gui.ViewportPhysicsEnabled` tag,
	// which its `PhysicsEnabled` property attaches and detaches. That tag is
	// found by name because `scene` does not link `gui`.
	//
	// @since v0.26
	struct PhysicsRoot {};

	// On an instance whose nearest physics root is a `ViewportFrame` rather
	// than `Workspace`: every descendant of a physics-enabled ViewportFrame.
	// Such a row is also `OutsideWorld` when the frame is outside Workspace,
	// which is the usual case. Workspace's own bodies never carry it, so a
	// world with no physics-enabled ViewportFrame has no row with it.
	//
	// A row with neither this nor a place in the world (`OutsideWorld` alone)
	// is inert to physics.
	//
	// Derived; written only by `SyncWorldMembership`, like `OutsideWorld`.
	//
	// @since v0.26
	struct PhysicsRootMember {
		// The ViewportFrame whose physics scene this row belongs to.
		ecs::Entity Root;
	};

	// On a part every host makes for itself from a replicated recipe: a chunk of
	// generated ground, a plant's trunk. Such a part is local to its host, and
	// local parts are left out of an authority's physics because nobody else has
	// them. These the others do have, so physics takes them in.
	//
	// The class that makes such parts lists it. Whatever makes them must place
	// the same shapes from the same recipe on every host, on the same tick.
	//
	// @since v0.28
	struct HostDerived {};

	// The name of the tag a ViewportFrame carries while `PhysicsEnabled` is
	// true. Registered by `gui`; read here by name.
	inline constexpr const char *VIEWPORT_PHYSICS_COMPONENT = "gui.ViewportPhysicsEnabled";

	// Whether physics ignores `instance`: outside Workspace and not under a
	// physics-enabled ViewportFrame. A row the sync has not seen counts as live.
	//
	// @param store    The world.
	// @param instance Any row.
	// @return True for a stored row no physics root claims.
	// @since v0.26
	bool PhysicsInert(const ecs::Store &store, ecs::Entity instance);

	// The physics root `instance` belongs to, as the root instance: the
	// ViewportFrame of a `PhysicsRootMember`, or `Workspace` for a row in the
	// world. Null for an inert row, and for every row of a world with no
	// Workspace, whose one physics scene has no root instance.
	//
	// @param store    The world.
	// @param instance Any row.
	// @return The root instance, or `ecs::NULL_ENTITY`.
	// @since v0.26
	ecs::Entity PhysicsRootOf(const ecs::Store &store, ecs::Entity instance);

	// Whether `instance` is presented: in `Workspace` or inside a
	// `ViewportFrame`. A row the sync has not seen (or a bare row that is not
	// an instance) counts as presented. Presentation systems that touch rigs,
	// such as animation and skinning, skip what this rejects.
	//
	// @param store    The world.
	// @param instance Any row.
	// @return False only for a row marked `Unpresented`.
	// @since v0.26
	bool IsPresented(const ecs::Store &store, ecs::Entity instance);

	// What `SyncWorldMembership` compares the tree against. Derived state: it
	// saves nothing and loads empty, so the first sync after a load walks.
	//
	// @since v0.26
	struct WorldMembershipMemo {
		// Whether a full walk has run since the memo was created or loaded.
		bool Fresh = false;
		// The Workspace the last walk used.
		uint64_t Workspace = 0;
		// Hierarchy write and membership epochs the last sync consumed.
		uint64_t HierarchyWrites = 0;
		uint64_t HierarchyMembership = 0;
		// Membership of the ViewportFrame physics tag, which adds and drops roots.
		uint64_t PhysicsFlagMembership = 0;
		// Instance class writes and membership, which can change which root is Workspace.
		uint64_t ClassWrites = 0;
		uint64_t ClassMembership = 0;
		// One instance's parent at the last sync, both as entity ids.
		struct ParentEntry {
			uint64_t Row = 0;
			uint64_t Parent = 0;
		};
		// Each instance's parent at the last sync, to tell a moved subtree from a
		// row whose sibling or child links changed around it. Sorted by `Row`:
		// one flat array rather than a node per instance.
		std::vector<ParentEntry> Parents;
		// Rows a subtree walk met that `Parents` did not hold yet, merged into
		// it at the end of the sync. Empty between syncs.
		std::vector<ParentEntry> NewParents;
		// Each ViewportFrame by entity id, and whether it was a physics root.
		// Its class or its tag may change with its parent staying, and
		// everything below it is then answered again.
		std::unordered_map<uint64_t, bool> Viewports;
		// Size of `Parents` after its last prune.
		size_t ParentsKept = 0;
	};

	// Brings `OutsideWorld`, `InsideWorld`, `Unpresented`, `PhysicsRoot` and
	// `PhysicsRootMember` in line with the tree.
	//
	// @param store The world.
	// @return How many rows carry `OutsideWorld` afterwards.
	size_t SyncWorldMembership(ecs::Store &store);

	// Registers `scene.world-membership.present`, a `PreRender` run of
	// `SyncWorldMembership`, on a scheduler whose world is presented.
	//
	// The physics syncs run inside a tick, and a world can be presented without
	// one: the studio edits a suspended world, and a replica runs no physics
	// tick at all. Ordered after `script-render-stepped` and before the systems
	// that gather what is drawn, where those are registered. A steady tree costs
	// the epoch compare.
	//
	// @param scheduler The presented world's scheduler.
	void RegisterPresentedWorldMembership(ecs::Scheduler &scheduler);
}
