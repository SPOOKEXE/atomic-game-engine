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
		void WritePads(core::ByteWriter &writer, const std::vector<ShardSpawn> &pads) {
			writer.WriteUInt32(static_cast<uint32_t>(pads.size()));
			for (const ShardSpawn &pad : pads) {
				writer.WriteUInt64(pad.Pad.Id);
				writer.WriteRaw(&pad.Top, sizeof(core::CFrame));
				for (const float part : {pad.TeamColour.R, pad.TeamColour.G, pad.TeamColour.B})
					writer.WriteFloat(part);
				writer.WriteUInt8(
					static_cast<uint8_t>(int(pad.Neutral) | pad.Forced << 1 | pad.Cell.has_value() << 2)
				);
				const world::CellUnit cell = pad.Cell.value_or(world::CellUnit{});
				for (const int32_t axis : {cell.X, cell.Y, cell.Z})
					writer.WriteInt32(axis);
			}
		}

		std::vector<ShardSpawn> ReadPads(core::ByteReader &reader) {
			const uint32_t count = reader.ReadUInt32();
			if (count > MAXIMUM_SHARD_SPAWNS) reader.Fail();
			std::vector<ShardSpawn> pads;
			for (uint32_t at = 0; at < count && !reader.Failed(); at++) {
				ShardSpawn pad;
				pad.Pad = ecs::Entity{reader.ReadUInt64()};
				(void)reader.ReadRaw(&pad.Top, sizeof(core::CFrame));
				for (float *part : {&pad.TeamColour.R, &pad.TeamColour.G, &pad.TeamColour.B})
					*part = reader.ReadFloat();
				const uint8_t flags = reader.ReadUInt8();
				world::CellUnit cell;
				for (int32_t *axis : {&cell.X, &cell.Y, &cell.Z})
					*axis = reader.ReadInt32();
				if (!IsSoundFrame(pad.Top) ||
					!IsFiniteVector({pad.TeamColour.R, pad.TeamColour.G, pad.TeamColour.B}) || flags > 7) {
					reader.Fail();
					break;
				}
				pad.Neutral = (flags & 1) != 0;
				pad.Forced = (flags & 2) != 0;
				if ((flags & 4) != 0) pad.Cell = cell;
				pads.push_back(pad);
			}
			return pads;
		}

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
				WritePads(writer, rows[row].Pads);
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
				std::vector<ShardSpawn> pads = ReadPads(reader);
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
					std::move(*table),
					shard,
					authored,
					spawn,
					std::move(pads),
					applied,
					std::move(sealed),
					openedAt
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
