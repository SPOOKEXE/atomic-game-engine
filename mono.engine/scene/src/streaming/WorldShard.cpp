#include "ShardSets.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/streaming/StreamingRegions.hpp>
#include <engine/scene/streaming/WorldShard.hpp>
#include <engine/world/ShardTransfer.hpp>

#include <optional>
#include <utility>

namespace engine::scene {

	namespace {
		void WriteShards(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *rows = static_cast<const WorldShard *>(source);
			for (size_t row = 0; row < count; row++) {
				// A row nobody opened has no table to write.
				writer.WriteUInt8(rows[row].Table.Revision() != 0 ? 1 : 0);
				if (rows[row].Table.Revision() == 0) continue;
				rows[row].Table.Write(writer);
				writer.WriteUInt32(rows[row].Shard);
				writer.WriteUInt64(rows[row].Authored);
				writer.WriteRaw(&rows[row].Spawn, sizeof(core::CFrame));
				writer.WriteUInt64(rows[row].SpawnPad.Id);
				writer.WriteUInt64(rows[row].Applied);
				writer.WriteUInt64(rows[row].OpenedAt);
				writer.WriteUInt32(static_cast<uint32_t>(rows[row].Sealed.size()));
				for (const SealedSet &set : rows[row].Sealed) {
					writer.WriteUInt32(static_cast<uint32_t>(set.Handles.size()));
					for (const uint64_t handle : set.Handles)
						writer.WriteUInt64(handle);
					writer.WriteUInt32(static_cast<uint32_t>(set.Bytes.size()));
					writer.WriteRaw(set.Bytes.data(), set.Bytes.size());
				}
			}
		}

		void ReadShards(core::ByteReader &reader, void *destination, size_t count) {
			auto *rows = static_cast<WorldShard *>(destination);
			for (size_t row = 0; row < count; row++) {
				rows[row] = {};
				const uint8_t opened = reader.ReadUInt8();
				if (opened > 1) reader.Fail();
				if (opened != 1) continue;
				std::optional<world::CellTable> table = world::CellTable::Read(reader);
				const uint32_t shard = reader.ReadUInt32();
				const uint64_t authored = reader.ReadUInt64();
				core::CFrame spawn;
				(void)reader.ReadRaw(&spawn, sizeof(core::CFrame));
				const ecs::Entity pad{reader.ReadUInt64()};
				const uint64_t applied = reader.ReadUInt64();
				const uint64_t openedAt = reader.ReadUInt64();
				const uint32_t sets = reader.ReadUInt32();
				if (!table || shard >= table->ShardCount() || !IsSoundFrame(spawn) ||
					sets > world::shard_transfer_limits::OFFERS) {
					reader.Fail();
					return;
				}
				std::vector<SealedSet> sealed(sets);
				for (SealedSet &set : sealed) {
					const uint32_t handles = reader.ReadUInt32();
					if (reader.Failed() || handles > reader.Remaining() / sizeof(uint64_t)) {
						reader.Fail();
						return;
					}
					for (uint32_t at = 0; at < handles; at++)
						set.Handles.push_back(reader.ReadUInt64());
					const uint32_t bytes = reader.ReadUInt32();
					if (reader.Failed() || bytes > reader.Remaining()) {
						reader.Fail();
						return;
					}
					set.Bytes.resize(bytes);
					(void)reader.ReadRaw(set.Bytes.data(), bytes);
				}
				rows[row] = {
					std::move(*table), shard, authored, spawn, pad, applied, std::move(sealed), openedAt
				};
			}
		}
	}

	core::Name SpawnShardOf(const ecs::Store &store, ecs::Entity player) {
		const auto *shard = store.Resource<WorldShard>();
		if (shard == nullptr) return {};
		const world::CellSpace space = StreamingSpaceOf(store);
		const auto cell = space.OwnerOf(FindSpawn(store, player).Position);
		// Off the grid is in no cell, which is the home shard's.
		const uint32_t owner = cell ? shard->Table.OwnerOf(*cell, space).Shard : 0;
		return owner == shard->Shard ? core::Name{} : shard->Table.NameOf(owner);
	}

	void RegisterWorldShardComponent() {
		ecs::Components::Register<WorldShard>("scene.WorldShard", WriteShards, ReadShards);
	}
}
