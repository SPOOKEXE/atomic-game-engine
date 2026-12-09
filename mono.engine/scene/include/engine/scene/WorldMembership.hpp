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
// Kept by `SyncWorldMembership`, a sweep in the same spirit as `SyncRendered`:
// derived from the tree, never maintained by reparent hooks. After the first
// full walk it re-walks only the subtrees whose parent changed, and walks
// everything again when it cannot tell what changed.
//
// @tier L7 · shared

#include <engine/ecs/StoreFwd.hpp>

#include <cstddef>
#include <cstdint>
#include <unordered_map>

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
		// Instance class writes and membership, which can change which root is Workspace.
		uint64_t ClassWrites = 0;
		uint64_t ClassMembership = 0;
		// Each instance's parent at the last sync, to tell a moved subtree from a
		// row whose sibling or child links changed around it.
		std::unordered_map<uint64_t, uint64_t> Parents;
		// Size of `Parents` after its last prune.
		size_t ParentsKept = 0;
	};

	// Brings `OutsideWorld`, `InsideWorld` and `Unpresented` in line with the tree.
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
