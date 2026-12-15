// What the streaming cells of the worlds this process runs keep between runs:
// read at start, written when a cell leaves the world and when the server stops.

#include <engine/core/Log.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/CellRecord.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/world/Universe.hpp>

#include <algorithm>
#include <server/Server.hpp>
#include <string>
#include <vector>

namespace server {

	bool Server::OpenCellRecords() {
		using namespace engine;
		CellRecordImage.clear();
		CellRecordsReady = false;
		if (!DataStoreReady || DataStorePersistence == nullptr || Replayer_ || IsHost()) return true;
		const core::Name storeName(CELL_RECORDS_STORE);
		std::string error;
		const world::DataStoreStatus loaded = DataStorePersistence->Load(storeName, CellRecordImage, error);
		if (loaded != world::DataStoreStatus::Ok && loaded != world::DataStoreStatus::NotFound) {
			ENGINE_ERROR(
				"could not read what the streaming cells kept: {}",
				error.empty() ? world::Describe(loaded) : error
			);
			return false;
		}
		std::sort(CellRecordImage.begin(), CellRecordImage.end(), [](const auto &left, const auto &right) {
			return left.Key.Text() < right.Key.Text();
		});
		std::vector<game::CellRecordBytes> saved;
		saved.reserve(CellRecordImage.size());
		for (const world::SharedStoreEntry &entry : CellRecordImage)
			saved.push_back({std::string(entry.Key.Text()), entry.Value});

		bool opened = true;
		for (const world::WorldId id : Worlds().Worlds()) {
			if (Worlds().IsRemote(id)) continue;
			const std::string name(Worlds().NameOf(id).Text());
			(void)Worlds().Enter(id, [&](ecs::Store &store) {
				game::CellRecordReport report;
				if (!game::OpenCellRecords(store, name, saved, report, error)) {
					ENGINE_ERROR("world '{}' could not take back its streaming cells: {}", name, error);
					opened = false;
					return;
				}
				if (report.Records + report.Unreadable != 0)
					ENGINE_INFO(
						"world '{}': {} cell record(s), {} subtree(s) put back, {} removed, {} no longer in "
						"the world file, {} record(s) unreadable",
						name,
						report.Records,
						report.Restored,
						report.Removed,
						report.Orphaned,
						report.Unreadable
					);
			});
		}
		CellRecordsReady = opened;
		return opened;
	}

	bool Server::FlushCellRecords(bool stopping) {
		using namespace engine;
		if (!CellRecordsReady || DataStorePersistence == nullptr) return true;
		bool written = true;
		for (const world::WorldId id : Worlds().Worlds()) {
			if (Worlds().IsRemote(id)) continue;
			(void)Worlds().Enter(id, [&](ecs::Store &store) {
				if (stopping) written = scene::RecordEveryCell(store, game::RecordCell) && written;
				for (game::CellRecordBytes &record : game::TakeCellRecords(store)) {
					const core::Name key(record.Key);
					const auto at = std::lower_bound(
						CellRecordImage.begin(),
						CellRecordImage.end(),
						record.Key,
						[](const world::SharedStoreEntry &entry, const std::string &wanted) {
							return entry.Key.Text() < wanted;
						}
					);
					if (at != CellRecordImage.end() && at->Key == key) {
						if (at->Value == record.Bytes) continue;
						at->Value = std::move(record.Bytes);
						at->Version++;
					} else {
						CellRecordImage.insert(
							at, {world::BusKind::DataStore, key, std::move(record.Bytes), 1}
						);
					}
					CellRecordsChanged = true;
				}
			});
		}
		if (!CellRecordsChanged) return written;
		std::string error;
		const world::DataStoreStatus status =
			DataStorePersistence->Save(core::Name(CELL_RECORDS_STORE), CellRecordImage, error);
		if (status != world::DataStoreStatus::Ok) {
			// Kept, and tried again on the next flush. The cells are still in
			// memory, so nothing is lost while the server runs.
			ENGINE_ERROR(
				"could not save the streaming cells: {}", error.empty() ? world::Describe(status) : error
			);
			return false;
		}
		CellRecordsChanged = false;
		return written;
	}
}
