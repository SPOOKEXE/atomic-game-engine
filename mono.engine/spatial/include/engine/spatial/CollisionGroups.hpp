#pragma once

// Names for the thirty-two layers, and which of them meet.
//
// `LayerMask` is thirty-two anonymous bits. This is the table that gives a bit
// a name and says which pairs of bits are considered by the broad phase. It
// lives beside `LayerMask` because a name for a bit is a fact about the bit.
//
// **A value, one per world.** `scene::CollisionGroupsOf` is the world's copy,
// and it is saved beside the collider bits it explains: a snapshot or a client
// that receives the bits receives the names for them in the same message. Two
// worlds may hold the same name at different indexes.
//
// **Names cross, indexes do not.** A world document and a script name a group;
// the index depends on the order the groups were registered in.
//
// @tier L6 · shared

#include <engine/core/Name.hpp>
#include <engine/spatial/LayerMask.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace engine::spatial {

	// The index no group holds.
	inline constexpr uint32_t NO_GROUP = LayerMask::LAYER_COUNT;

	// Named collision layers, and the matrix saying which pairs meet.
	//
	// @since v0.6
	// @threadsafe for concurrent reads. Writes need the world's owning thread.
	class CollisionGroups {
	  public:
		// The group every collider starts in, always at index zero because
		// `Collider::Layer` defaults to `Only(0)`. It cannot be removed.
		static constexpr std::string_view DEFAULT = "Default";

		// Holds `Default` alone, meeting everything.
		CollisionGroups();

		// Rebuilds a table from its slots, for a snapshot or the wire.
		//
		// @param groups One name per index, invalid for a free one.
		// @param matrix One mask per index.
		// @return The table, or nothing when `Default` is not at zero, a name
		//         repeats, the matrix is not symmetric, or a free index does not
		//         meet everything.
		static std::optional<CollisionGroups> Restore(
			std::span<const core::Name, LayerMask::LAYER_COUNT> groups,
			std::span<const LayerMask, LayerMask::LAYER_COUNT> matrix
		);

		// Registers a group, or returns the index it already has.
		//
		// A new group takes the lowest free index and meets every group, so a
		// group nobody has configured behaves like ordinary geometry. Refused
		// rather than wrapped past thirty-two: two groups sharing one bit would
		// collide as one.
		//
		// @param name The group's name.
		// @return Its index, or `NO_GROUP` when the table is full or the name is
		//         invalid.
		uint32_t Register(core::Name name);

		// The index a name holds, or `NO_GROUP`.
		uint32_t IndexOf(core::Name name) const;

		// The name an index holds, or an invalid name for a free index.
		core::Name NameOf(uint32_t index) const;

		// Frees a group's index and resets its row of the matrix.
		//
		// The caller moves the colliders that carry the bit first;
		// `scene::RemoveCollisionGroup` does both.
		//
		// @return `false` for `Default` and for a name nothing registered.
		bool Remove(core::Name name);

		// Gives a group another name at the same index.
		//
		// @return `false` for `Default`, for an unknown group, and for a name
		//         that is invalid or taken.
		bool Rename(core::Name from, core::Name to);

		// Sets whether two groups collide. Symmetric: a pair is considered only
		// when each side's layer is in the other's mask.
		//
		// @param first      One group.
		// @param second     The other. May be the same, for self-collision.
		// @param collidable Whether the pair is considered.
		// @return `false` when either name is not registered.
		bool SetCollidable(core::Name first, core::Name second, bool collidable);

		// Whether two registered groups collide.
		bool Collidable(core::Name first, core::Name second) const;

		// The mask a collider in one group is tested against: every group that
		// one meets. `All()` for a free index, which is what an unconfigured
		// collider holds.
		LayerMask MaskFor(uint32_t index) const;

		// Every registered group in index order. `Default` is first.
		std::vector<core::Name> Names() const;

		// How many groups are registered. At least one.
		uint32_t Count() const;

		bool operator==(const CollisionGroups &) const = default;

	  private:
		// Index to name. An invalid name is a free index.
		std::array<core::Name, LayerMask::LAYER_COUNT> Groups;

		// One mask per index, held from both sides. A free index keeps its bit
		// set in every row, so registering a group changes no other mask.
		std::array<LayerMask, LayerMask::LAYER_COUNT> Matrix;
	};
}
