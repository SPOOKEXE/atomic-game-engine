#pragma once

// Tags: a name outside the process, a bit inside it.
//
// `ROADMAP.md` v0.9 asks for tagging so the render pipeline can filter - "a
// redirected pipeline for tagged objects". This is that mechanism, and it is
// `SurfaceTable`'s shape almost exactly: the world holds a table mapping names
// to rows, a component holds the row, and the hot path never sees a string.
//
// **Sixty-four tags per world, and the ceiling is deliberate.** A mask on a
// draw instance is what makes "does this surface draw this thing" an `and`
// rather than a set lookup per instance per view, and a wider mask is bytes on
// every drawable row. Roblox's `CollectionService` has no such limit and pays
// for it with a hash lookup. Registering one more fails rather than
// silently aliasing onto an existing bit - an alias would mean one tag's
// objects appearing in another's pass, which is invisible until somebody
// notices the wrong thing reflected.
//
// **Any instance can carry tags.** Every `BasePart` has a `Tags` column for the
// draw walk; `AddTag` gives any other instance one the first time it is tagged,
// which is what lets `CollectionService` group models, folders and attachments.
//
// **A full table reclaims a name nothing uses.** `RegisterTag` frees the slot
// of a tag no `Tags` row and no camera filter holds before refusing,
// so renaming and deleting tags in an editor does not exhaust the table. A bit
// still set anywhere is never freed, which keeps the no-alias rule.
//
// **Every edge is logged.** `AddTag`, `RemoveTag` and `RegisterTag` append to
// `TagTable::Changes`, a bounded log each script runtime reads past its own
// cursor to fire `CollectionService`'s signals. A replica adopts its tags, so a
// runtime there compares them with what it last saw instead: see `TagCursor`.
//
// @tier L7 · shared

#include <engine/core/Name.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/scene/Components.hpp>

#include <cstdint>
#include <unordered_map>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {

	// What one entry of `TagTable::Changes` reports.
	enum class TagChangeKind : uint8_t {
		// An instance gained a tag it did not carry.
		InstanceAdded,
		// An instance lost a tag it carried.
		InstanceRemoved,
		// A name took a slot in the table.
		TagRegistered,
		// A name nothing used gave its slot back.
		TagReleased,
	};

	// One tag edge, in the order the world saw it.
	struct TagChange {
		// Increases by one per change over the life of the table.
		uint64_t Sequence = 0;
		TagChangeKind Kind = TagChangeKind::InstanceAdded;
		// The instance, or `ecs::NULL_ENTITY` for a table change.
		ecs::Entity Instance = ecs::NULL_ENTITY;
		core::Name Tag;
	};

	// The names a world's tag bits stand for.
	//
	// A resource, for `SurfaceTable`'s reason: it is one table per world rather
	// than a fact repeated on every row.
	//
	// @since v0.9
	struct TagTable {
		// How many tags one world may have.
		static constexpr size_t MAXIMUM = 64;

		// Changes kept for runtimes to read; older ones are dropped.
		static constexpr size_t CHANGE_CAPACITY = 4096;

		// The registered names, in registration order. A tag's bit is its index
		// in this list. A released slot holds an invalid name until a new
		// registration takes it.
		//
		// **Order is registration order and never sorted**, because the index
		// *is* the bit: sorting would renumber every mask already stored on a
		// row. `SurfaceTable::Rows` carries the same rule for the same reason.
		std::vector<core::Name> Names;

		// Recent tag edges, oldest first, at most `CHANGE_CAPACITY`. Never saved
		// or replicated: the writer carries `Names` only.
		std::vector<TagChange> Changes;

		// The sequence the next change gets.
		uint64_t NextChange = 1;

		// The bit a name stands for, registering it if it is new.
		//
		// Takes the first released slot before growing the list. Prefer
		// `RegisterTag`, which also reclaims unused names when the table is
		// full and logs the registration.
		//
		// @param name The tag.
		// @return The mask with that one bit set, or zero when the table is
		//         full or the name is invalid.
		TagBits Register(const core::Name &name);

		// Appends one change to `Changes`, dropping the oldest past capacity.
		//
		// @param kind     What happened.
		// @param instance The instance, or `ecs::NULL_ENTITY`.
		// @param tag      The tag.
		void Record(TagChangeKind kind, ecs::Entity instance, const core::Name &tag);

		// The bit a name stands for, without registering it.
		//
		// @param name The tag.
		// @return The mask, or zero when the name is not in the table.
		TagBits Find(const core::Name &name) const;

		// Every registered name whose bit is set in a mask.
		//
		// For a save file and a properties panel - the two places a mask has to
		// become text again.
		//
		// @param mask The mask.
		// @return The names, in bit order.
		std::vector<core::Name> Describe(TagBits mask) const;

		// Every name that holds a slot, in bit order.
		//
		// @return The registered names, without released slots.
		std::vector<core::Name> Registered() const;
	};

	// The names a replica's own scripts registered, by bit.
	//
	// The authority's `TagTable` arrives whole and replaces the replica's, which
	// would give a client's own tags to whatever the authority names next. So a
	// replica registers from the last bit down, keeps those names here, and
	// `KeepLocalTags` puts them back.
	struct LocalTagNames {
		std::vector<core::Name> Names;
	};

	// Puts a replica's own tag names back into the table it adopted.
	//
	// A name the authority has since registered too moves to the authority's bit
	// on every row that carries it. Does nothing in an authority.
	//
	// @param store The world.
	void KeepLocalTags(ecs::Store &store);

	// The world's tag table, creating it on first use.
	//
	// @param store The world.
	// @return The table.
	TagTable &TagsOf(ecs::Store &store);

	// The bit a name stands for, registering it and reclaiming unused names
	// when the table is full.
	//
	// A slot is reclaimed only when no `Tags` row, no `SurfaceCamera` filter
	// and no bit in `holding` has it set, so no stored mask changes meaning.
	//
	// A replica takes the last free bit instead and never reclaims, since the
	// names it holds are mostly the authority's.
	//
	// @param store   The world.
	// @param name    The tag.
	// @param holding Bits the caller has taken and not stored yet, such as a
	//                filter being assembled name by name.
	// @return The mask with that one bit set, or zero when every slot is in
	//         use or the name is invalid.
	TagBits RegisterTag(ecs::Store &store, const core::Name &name, TagBits holding = 0);

	// Adds a tag to an instance, registering the name if the world has not
	// seen it.
	//
	// An instance with no `Tags` component gets one. Every `BasePart` already
	// has one.
	//
	// @param store  The world.
	// @param entity The instance.
	// @param name   The tag.
	// @return `false` when the entity is not an instance or the table is full.
	bool AddTag(ecs::Store &store, ecs::Entity entity, const core::Name &name);

	// Removes a tag from an instance.
	//
	// **The name stays in the table.** A slot is given back only by
	// `RegisterTag` when the table is full and nothing holds the bit.
	//
	// @param store  The world.
	// @param entity The instance.
	// @param name   The tag.
	// @return `false` when the entity is not an instance.
	bool RemoveTag(ecs::Store &store, ecs::Entity entity, const core::Name &name);

	// Whether an entity carries a tag.
	//
	// @param store  The world.
	// @param entity The entity.
	// @param name   The tag.
	// @return `true` when the entity has the tag.
	bool HasTag(const ecs::Store &store, ecs::Entity entity, const core::Name &name);

	// Whether `CollectionService` counts an instance: it is a service or below
	// one.
	//
	// An unparented instance carries its tags and is not collected, as on
	// Roblox, so a clone kept as a spare announces nothing until it is parented.
	// A world with no Workspace has no tree to be in and counts every instance.
	//
	// @param store  The world.
	// @param entity The instance.
	// @return `true` when the instance is in the tree.
	bool IsCollected(const ecs::Store &store, ecs::Entity entity);

	// `IsCollected` for many instances of a world whose tree does not change
	// while this lives. Each ancestor is looked at once, so a forest under one
	// folder costs one step per tree.
	class CollectedWalk {
	  public:
		explicit CollectedWalk(const ecs::Store &store);

		bool operator()(ecs::Entity entity);

	  private:
		const ecs::Store &Store;
		ecs::Entity Workspace;
		std::unordered_map<uint64_t, bool> Known;
	};

	// The mask of every instance a reader knows carries a tag, in the order its
	// world walks them. A walk that meets the same rows again reads straight
	// along it; only a row out of place is looked up by id.
	class HeldTags {
	  public:
		// One instance the reader knows, and the tags it carries.
		struct Row {
			uint64_t Id = 0;
			TagBits Mask = 0;
		};

		// The row of an instance, or null for one not held.
		Row *RowOf(uint64_t id);

		// The mask held for an instance, or null for one not held. Valid until
		// the next call that adds or replaces rows.
		TagBits *Find(uint64_t id);

		// The mask held for an instance, which is added when it is missing.
		TagBits &operator[](uint64_t id);

		const std::vector<Row> &All() const {
			return Rows;
		}

		// Takes a new set of rows in place of this one.
		void Replace(std::vector<Row> rows);

	  private:
		std::vector<Row> Rows;
		// Where each id is in `Rows`; built when first asked.
		std::unordered_map<uint64_t, size_t> Places;
		bool Placed = false;
	};

	// One reader's place in the tag edges.
	//
	// An edge is an instance in the tree coming to carry a tag or ceasing to: by
	// a tag written, by entering or leaving the tree, or by a clone that arrives
	// tagged. Only the first is logged, and a replica adopts `Tags` rows with no
	// log at all, so the reader keeps what it last saw and compares.
	struct TagCursor {
		// The next `TagTable::Changes` sequence to read.
		uint64_t Sequence = 1;

		// Whether the rest holds what the world looked like.
		bool Compares = false;

		// The epochs last compared: `Tags` writes, then `Hierarchy` writes and
		// rows.
		uint64_t Version = 0;
		uint64_t TreeVersion = 0;
		uint64_t TreeMembership = 0;

		// The table's names when last compared.
		std::vector<core::Name> Names;

		// Every collected instance when last compared.
		HeldTags Held;
	};

	// Where a new reader should start, so it hears only what happens after it
	// starts.
	//
	// @param store The world.
	// @return The place of the next change.
	TagCursor FirstTagChange(ecs::Store &store);

	// The changes since `cursor`, which then moves past the newest.
	//
	// Logged edges come first and in order, then the ones only a comparison
	// finds. An instance that lost a tag by being destroyed is not reported.
	//
	// @param store  The world.
	// @param cursor The reader's position, advanced in place.
	// @return The changes, oldest first.
	std::vector<TagChange> TakeTagChanges(ecs::Store &store, TagCursor &cursor);

	// Whether a mask satisfies a filter.
	//
	// **An empty filter matches everything**, which is what makes tag filtering
	// free for every scene that does not use it: a surface camera with no
	// filter draws the world, and one with a filter draws its group.
	//
	// @param tags   The instance's mask.
	// @param filter The filter's mask.
	// @return `true` when the filter is empty or the two share a bit.
	constexpr bool MatchesTags(TagBits tags, TagBits filter) {
		return filter == 0 || (tags & filter) != 0;
	}

	// Whether a camera draws an instance with these tags. A mirror has its own
	// `SurfaceCamera.TagFilter`, so a tag hidden here still shows in one, and an
	// instance no camera shows still casts its shadow.
	constexpr bool CameraDraws(const Camera &camera, TagBits tags) {
		return (tags & camera.HideTags) == 0 && MatchesTags(tags, camera.ShowTags);
	}
}
