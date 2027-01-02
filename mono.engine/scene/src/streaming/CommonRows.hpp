#pragma once

// What `ShardGhosts.cpp` and `ShardCrossing.cpp` ask of the rows every shard has.

#include <engine/ecs/Entity.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace engine::core {
	class ByteReader;
	class ByteWriter;
}

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	struct WorldShard;

	namespace shard_common_limits {
		// Rows in one batch, batches and removals in one answer, and the bytes of one row.
		inline constexpr size_t ROWS = 256;
		inline constexpr size_t BATCHES = 8;
		inline constexpr size_t REMOVED = 4'096;
		inline constexpr size_t BYTES = 256 * 1024;
		// Rows looked at for a change in one tick.
		inline constexpr size_t COMPARES = 1'024;
	}

	// How far one shard has been told.
	struct CommonReader {
		// Everything there was when it began, and how much of that it has.
		std::vector<uint64_t> Backlog;
		size_t Sent = 0;
		// The last change it was told.
		uint64_t Through = 0;
		bool Settled = false;
	};

	// Finds what changed since the last tick. Once a tick, before anybody is served.
	void TrackCommons(ecs::Store &store);

	// Starts one shard from nothing.
	void BeginCommons(const ecs::Store &store, CommonReader &reader);

	// Writes what `other` has not been told, within `room` bytes.
	void ServeCommons(
		const ecs::Store &store,
		const WorldShard &shard,
		uint32_t other,
		CommonReader &reader,
		size_t &room,
		core::ByteWriter &writer
	);

	struct CommonRow {
		ecs::Entity Row;
		ecs::Entity Parent;
		uint32_t Owner = 0;
	};
	struct CommonBatch {
		std::vector<CommonRow> Rows;
		std::span<const std::byte> Bytes;
	};
	struct CommonAnswer {
		// It has all there was when it began.
		bool Settles = false;
		// It starts again from nothing, because it was too far behind.
		bool Begins = false;
		std::vector<ecs::Entity> Removed;
		std::vector<CommonBatch> Batches;
	};

	std::optional<CommonAnswer> ReadCommons(core::ByteReader &reader, std::span<const std::byte> payload);

	// Writes an answer over what is here.
	//
	// @param from  The shard that sent it.
	// @param named Receives every row it named.
	// @return False when a row hangs under something that is not here, so everything has to
	//         be asked for again.
	bool ApplyCommons(
		ecs::Store &store,
		const WorldShard &shard,
		uint32_t from,
		const CommonAnswer &answer,
		std::vector<uint64_t> &named
	);

	// Whether a copy came with the rows every shard has, and not from past a border.
	bool IsCommonCopy(const ecs::Store &store, ecs::Entity row);

	// Whether `from` is who tells this shard about a copy.
	bool HearsCommonFrom(const ecs::Store &store, const WorldShard &shard, ecs::Entity row, uint32_t from);

	// Notes the players among subtrees that are about to change shard.
	void NotePassing(ecs::Store &store, std::span<const ecs::Entity> roots, bool leaving);

	// A player as the shard they leave goes on listing them, until it is told more.
	struct KeptPlayer {
		std::vector<CommonRow> Rows;
		// One for every `shard_common_limits::ROWS` rows.
		std::vector<std::vector<std::byte>> Batches;
	};

	// Copies a player who is about to go to `owner`.
	//
	// @return False for what is not a player.
	bool CopyPlayer(const ecs::Store &store, ecs::Entity root, uint32_t owner, KeptPlayer &out);

	// Puts the copy where the player was. Called once they are out of the store.
	void LeavePlayer(ecs::Store &store, const KeptPlayer &copy);

	// While one of these lives, what leaves the store goes to another shard.
	class HandingOver {
	  public:
		explicit HandingOver(ecs::Store &store);
		~HandingOver();
		HandingOver(const HandingOver &) = delete;
		HandingOver &operator=(const HandingOver &) = delete;

	  private:
		ecs::Store &World;
	};

	// Shared by both kinds of copies. In ShardGhosts.cpp.
	bool IsCopiedComponent(uint32_t component);
	uint64_t PrintOfRows(const ecs::Store &store, const std::vector<ecs::Entity> &rows);
	void WriteOverRow(ecs::Store &store, ecs::Entity row, const ecs::Store &from);
	void TakeAttributes(ecs::Store &store, const std::vector<ecs::Entity> &rows, const ecs::Store &from);
	// Takes one copy out with all under it, as if it was destroyed.
	void DropCopy(ecs::Store &store, ecs::Entity root);
}
