#include <engine/core/Bytes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/scene/streaming/WorldShard.hpp>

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
				if (!table || shard >= table->ShardCount()) {
					reader.Fail();
					return;
				}
				rows[row] = {std::move(*table), shard, authored};
			}
		}
	}

	void RegisterWorldShardComponent() {
		ecs::Components::Register<WorldShard>("scene.WorldShard", WriteShards, ReadShards);
	}
}
