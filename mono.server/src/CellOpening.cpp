#include "CellOpening.hpp"

#include <engine/core/Log.hpp>
#include <engine/delivery/Client.hpp>
#include <engine/game/CellStreamer.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>

#include <memory>
#include <string>

namespace server {

	bool OpenStreamedCells(
		engine::world::Universe &universe,
		engine::world::WorldId world,
		std::string_view place,
		const engine::delivery::DeliverySettings &settings
	) {
		using namespace engine;
		bool opened = true;
		const auto status = universe.Enter(world, [&](ecs::Store &store) {
			// Also for a world that does not stream yet: a script may turn it on.
			scene::SetStreamedPlace(store, core::Name(place));
			if (!game::IsStreamedWorld(store)) return;
			std::unique_ptr<delivery::AssetClient> client;
			if (settings.IsValid()) client = delivery::MakeAssetClient(settings);
			game::CellOpenReport report;
			std::string error;
			opened = game::OpenStreamedWorld(store, place, client.get(), true, report, error);
			if (!opened) {
				ENGINE_ERROR("world '{}' could not be opened: {}", place, error);
				return;
			}
			ENGINE_INFO(
				"world '{}' streams: {} cell(s) loaded from bundles, {} subtree(s) placed, {} scenery "
				"cell(s) "
				"left to viewers",
				place,
				report.Loaded,
				report.Members,
				report.Scenery
			);
		});
		return opened && status == world::WorldStatus::Ok;
	}
}
