#include "StreamedWorlds.hpp"

#include <engine/delivery/Client.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/CellBake.hpp>
#include <engine/game/CellStreamer.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>

#include <memory>

namespace studio {

	bool BakeStreamedWorlds(
		engine::world::Universe &universe,
		const std::filesystem::path &baked,
		size_t &cells,
		std::string &error
	) {
		cells = 0;
		for (const engine::world::WorldId id : universe.Worlds()) {
			if (universe.IsRemote(id)) continue;
			const std::string name(universe.NameOf(id).Text());
			bool written = true;
			const auto entered = universe.Enter(id, [&](engine::ecs::Store &store) {
				if (!engine::scene::StreamingSettingsOf(store).Enabled) return;
				engine::game::CellBakeReport report;
				written = engine::game::BakeCells(store, name, nullptr, report, error) &&
						  engine::game::WriteBakedCells(baked, name, report, error);
				cells += report.Cells.size();
			});
			if (entered != engine::world::WorldStatus::Ok) {
				error = "the world is busy";
				written = false;
			}
			if (written) continue;
			error = "world '" + name + "': " + error;
			return false;
		}
		return true;
	}

	bool RestoreStreamedWorlds(
		engine::world::Universe &universe,
		std::span<const engine::world::WorldId> worlds,
		const ContentSources &content,
		std::string &error
	) {
		std::unique_ptr<engine::delivery::AssetClient> client;
		for (const engine::world::WorldId id : worlds) {
			if (universe.IsRemote(id)) continue;
			const std::string name(universe.NameOf(id).Text());
			bool whole = true;
			const auto entered = universe.Enter(id, [&](engine::ecs::Store &store) {
				if (store.Resource<engine::game::CellPartition>() == nullptr) return;
				if (const auto settings = content.ToSettings(); client == nullptr && settings.IsValid())
					client = engine::delivery::MakeAssetClient(settings);
				engine::game::CellOpenReport report;
				whole = engine::game::OpenStreamedWorld(store, name, client.get(), false, report, error);
			});
			if (entered != engine::world::WorldStatus::Ok) {
				error = "the world is busy";
				whole = false;
			}
			if (whole) continue;
			error = "world '" + name + "': " + error;
			return false;
		}
		return true;
	}
}
