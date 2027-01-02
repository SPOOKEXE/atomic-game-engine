#pragma once

// Tables a world has one of, for the shards of a split one.
//
// `Tags::Mask` holds bits of the world's `TagTable`, and `Collider::Layer` bits of its
// `CollisionGroups`. In another world, or in this one some time later, a bit may have
// another name. So the names go with the bytes of what leaves a store, and the bits are
// numbered again where it arrives.
//
// Any shard may use a new tag, so each has a `TagTable` of its own. Collision groups and
// the other tables belong to the home shard, and the others have what it has.

#include <engine/core/Name.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/scene/Tagging.hpp>
#include <engine/spatial/LayerMask.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace engine::core {
	class ByteReader;
	class ByteWriter;
}

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	// What the bits of some rows stand for.
	struct BitNames {
		struct Group {
			core::Name Name;
			// What it met.
			spatial::LayerMask Mask;
		};
		// By bit. One that is not used has no name.
		std::array<core::Name, TagTable::MAXIMUM> Tags;
		std::array<Group, spatial::LayerMask::LAYER_COUNT> Groups;
		// False for bytes from before the names were written with them.
		bool Known = true;
	};

	// The names of every bit the rows use.
	//
	// @param rows   The store with the rows.
	// @param tables The store that numbered their bits.
	BitNames
	NamesOfBits(const ecs::Store &rows, std::span<const ecs::Entity> which, const ecs::Store &tables);
	void WriteBitNames(core::ByteWriter &writer, const BitNames &names);

	// @return Nothing for damaged ones.
	std::optional<BitNames> ReadBitNames(core::ByteReader &reader);

	// Gives the rows the bits `tables` has for the names. A tag it has no more room for is
	// taken off, and a collision group that is gone becomes `Default`, both as an edit of
	// those tables does it.
	void NumberBits(
		ecs::Store &rows, std::span<const ecs::Entity> which, const BitNames &names, ecs::Store &tables
	);

	// `Store::Shelve` and `Store::Unshelve`, with the names.
	bool ShelveNamed(ecs::Store &store, std::span<const ecs::Entity> roots, core::ByteWriter &writer);
	bool UnshelveNamed(ecs::Store &store, core::ByteReader &reader, std::vector<ecs::Entity> &roots);

	// The tables of the home shard, and what tells whether two shards have the same.
	std::vector<std::byte> WriteHomeTables(const ecs::Store &store);
	uint64_t PrintOfHomeTables(std::span<const std::byte> tables);

	// Makes them this shard's. Damaged ones change nothing.
	bool TakeHomeTables(ecs::Store &store, std::span<const std::byte> bytes);
}
