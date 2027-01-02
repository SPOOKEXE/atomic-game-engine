// A whole cell as one shard gives it up and another one takes it in. The bytes are
// those of a stored cell, so all that is new is who has them.

#include "ShardSets.hpp"
#include "ShardTables.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Shelf.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/scene/streaming/ShardGhosts.hpp>
#include <engine/scene/streaming/StreamingRegions.hpp>
#include <engine/scene/streaming/WorldShard.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/world/ShardTransfer.hpp>

#include <algorithm>
#include <cmath>
#include <optional>
#include <span>
#include <utility>

namespace engine::scene {

	namespace {
		using ecs::Entity;
		using ecs::NULL_ENTITY;

		constexpr uint32_t CELL_MAGIC = 0x4C4C4543; // "CELL"
		constexpr uint16_t CELL_VERSION = 2;

		struct SealedCell {
			// Where the world's zero was when it was stored.
			std::array<double, 3> Origin{};
			// `ShelveNamed` bytes. Empty for a cell with nothing in it.
			std::span<const std::byte> Contents;
			std::vector<Entity> Instances;
		};

		std::vector<std::byte>
		WriteCell(const std::array<double, 3> &origin, std::span<const std::byte> contents) {
			core::ByteWriter writer;
			writer.WriteUInt32(CELL_MAGIC);
			writer.WriteUInt16(CELL_VERSION);
			for (const double axis : origin)
				writer.WriteDouble(axis);
			writer.WriteUInt32(static_cast<uint32_t>(contents.size()));
			writer.WriteRaw(contents.data(), contents.size());
			return writer.TakeBytes();
		}

		std::optional<SealedCell> ReadCell(std::span<const std::byte> bytes) {
			core::ByteReader reader(bytes);
			if (reader.ReadUInt32() != CELL_MAGIC || reader.ReadUInt16() != CELL_VERSION) return std::nullopt;
			SealedCell cell;
			for (double &axis : cell.Origin) {
				axis = reader.ReadDouble();
				if (!IsOriginAxis(axis)) return std::nullopt;
			}
			const uint32_t size = reader.ReadUInt32();
			if (reader.Failed() || size != reader.Remaining()) return std::nullopt;
			cell.Contents = bytes.subspan(bytes.size() - size);
			if (size == 0) return cell;
			auto instances = ecs::ShelvedInstances(cell.Contents);
			if (!instances || instances->empty() || instances->size() > world::cell_move_limits::INSTANCES ||
				std::ranges::any_of(*instances, [](Entity instance) {
					return instance == NULL_ENTITY || ecs::Store::IsPredicted(instance);
				}))
				return std::nullopt;
			cell.Instances = std::move(*instances);
			return cell;
		}

		// What is in a cell and in this world, copies of others left out.
		std::vector<Entity> LiveIn(const ecs::Store &store, const world::CellUnit &unit) {
			const world::CellSpace space = StreamingSpaceOf(store);
			std::vector<Entity> roots;
			EachStreamedRoot(store, [&](Entity root) {
				if (IsGhost(store, root)) return;
				const auto *member = store.Get<CellMember>(root);
				if ((member != nullptr && member->Home == unit) ||
					space.OwnerOf(StreamingPivotOf(store, root)) == unit)
					roots.push_back(root);
			});
			return roots;
		}

		CellActivity *EntryOf(ecs::Store &store, const world::CellUnit &unit) {
			if (!store.HasResource<CellActivities>()) return nullptr;
			auto &cells = store.ResourceMutable<CellActivities>()->Cells;
			const auto at = std::ranges::lower_bound(cells, unit, {}, &CellActivity::Coordinate);
			return at != cells.end() && at->Coordinate == unit ? &*at : nullptr;
		}

		// Its handles are given up too, but for those that are named.
		void DropStored(ecs::Store &store, const world::CellUnit &unit) {
			const CellActivity *entry = EntryOf(store, unit);
			if (entry == nullptr) return;
			if (entry->Ring == CellRing::Stored) {
				std::vector<std::byte> read;
				if (entry->Spilled != nullptr) (void)entry->Spilled->Read(read);
				if (const auto held =
						ecs::ShelvedInstances(entry->Spilled != nullptr ? read : entry->Contents))
					ForgetInstances(store, *held);
			}
			auto &activities = *store.ResourceMutable<CellActivities>();
			activities.Edited = true;
			std::erase_if(activities.Cells, [&](const CellActivity &cell) {
				return cell.Coordinate == unit;
			});
		}
	}

	world::CellMoveState SealShardCell(
		ecs::Store &store,
		const world::CellMoveCommand &command,
		std::vector<std::byte> &bytes,
		std::string &reason
	) {
		using world::CellMoveState;
		const world::CellUnit &unit = command.Unit;
		auto *shard = store.HasResource<WorldShard>() ? store.ResourceMutable<WorldShard>() : nullptr;
		if (shard == nullptr || !shard->Owns(unit, StreamingSpaceOf(store))) {
			reason = "the shard does not have it";
			return CellMoveState::Refused;
		}
		const std::optional<uint32_t> busy = command.Busy ? std::optional(command.To) : std::nullopt;
		if (!shard->Leaving || shard->Leaving->Unit != unit || shard->Leaving->Busy != busy)
			shard->Leaving = LeavingCell{unit, "", busy};
		const CellActivity *entry = EntryOf(store, unit);
		if (entry == nullptr || entry->Ring != CellRing::Stored) {
			if (LiveIn(store, unit).empty()) {
				bytes = WriteCell({}, {});
				return CellMoveState::Done;
			}
			if (!shard->Leaving->Held.empty())
				reason = shard->Leaving->Held;
			else if (entry == nullptr)
				reason = "it never rests, by the Simulation of its world";
			else
				reason = command.Busy ? "a player in it cannot be handed over" : "somebody is near it";
			return CellMoveState::Waiting;
		}
		ENGINE_PROFILE_CAT("scene.SealShardCell", core::ProfileCategory::ECS);
		std::vector<std::byte> read;
		if (entry->Spilled != nullptr && !entry->Spilled->Read(read)) {
			reason = "it cannot be read from the disk";
			return CellMoveState::Refused;
		}
		bytes = WriteCell(entry->Origin, entry->Spilled != nullptr ? read : entry->Contents);
		return CellMoveState::Done;
	}

	void ReleaseShardCell(ecs::Store &store) {
		if (store.HasResource<WorldShard>()) store.ResourceMutable<WorldShard>()->Leaving.reset();
	}

	bool CheckShardCell(std::span<const std::byte> bytes) {
		const auto cell = ReadCell(bytes);
		if (!cell) return false;
		if (cell->Contents.empty()) return true;
		ENGINE_PROFILE_CAT("scene.CheckShardCell", core::ProfileCategory::ECS);
		// Read into a world of its own, so what is wrong with it shows here.
		ecs::Store scratch("shard-cell");
		(void)scratch.SplitHandles(1);
		scratch.CreateAt(cell->Instances);
		core::ByteReader reader(cell->Contents);
		std::vector<Entity> roots;
		if (!scratch.Unshelve(reader, roots)) return false;
		const auto names = ReadBitNames(reader);
		if (!names || !names->Known || !reader.AtEnd()) return false;
		return std::ranges::all_of(
				   cell->Instances, [&](Entity instance) { return scratch.ClassOf(instance).IsValid(); }
			   ) &&
			   HasSoundBodies(scratch);
	}

	std::optional<std::vector<uint64_t>> ListShardCell(std::span<const std::byte> bytes) {
		const auto cell = ReadCell(bytes);
		if (!cell) return std::nullopt;
		std::vector<uint64_t> handles;
		for (const Entity instance : cell->Instances)
			handles.push_back(instance.Id);
		return handles;
	}

	bool TakeShardCell(ecs::Store &store, const world::ShardTransfer &transfer) {
		ENGINE_PROFILE_CAT("scene.TakeShardCell", core::ProfileCategory::ECS);
		auto *shard = store.ResourceMutable<WorldShard>();
		const world::CellUnit unit = *transfer.Cell;
		if (shard->Leaving && shard->Leaving->Unit == unit) shard->Leaving.reset();
		const bool loaded = transfer.Revision <= shard->OpenedAt;
		DropStored(store, unit);
		if (!transfer.Arriving) {
			std::vector<Entity> handles;
			for (const uint64_t handle : transfer.Handles)
				handles.push_back(Entity{handle});
			// A shard that went back in time may still have them in its world.
			WithdrawInstances(store, handles);
			ForgetInstances(store, handles);
			core::Metrics::Count("shard.cells.out", 1.0);
		} else {
			const auto cell = ReadCell(transfer.Payload);
			if (!cell) return false;
			// Read from the file as its own, and changed since by the shard that had it.
			if (loaded)
				for (const Entity root : LiveIn(store, unit))
					if (store.Alive(root)) store.DestroyInstance(root);
			WithdrawInstances(store, cell->Instances);
			ExpectInstances(store, cell->Instances);
			if (!cell->Instances.empty()) {
				if (!store.HasResource<CellActivities>()) store.SetResource(CellActivities{});
				CellActivity entry;
				entry.Coordinate = unit;
				entry.Ring = CellRing::Stored;
				entry.SinceTick = entry.WantedTick = store.Time().Tick;
				entry.Instances = static_cast<uint32_t>(cell->Instances.size());
				entry.Contents.assign(cell->Contents.begin(), cell->Contents.end());
				entry.Origin = cell->Origin;
				auto &activities = *store.ResourceMutable<CellActivities>();
				activities.Edited = true;
				activities.Cells.insert(
					std::ranges::lower_bound(activities.Cells, unit, {}, &CellActivity::Coordinate),
					std::move(entry)
				);
			}
			core::Metrics::Count("shard.cells.in", 1.0);
		}
		store.ResourceMutable<WorldShard>()->Applied = transfer.Sequence;
		return true;
	}
}
