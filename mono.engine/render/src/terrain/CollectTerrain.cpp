// See `engine/render/terrain/TerrainView.hpp`.

#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/terrain/TerrainView.hpp>
#include <engine/scene/DrawInstance.hpp>

#include <bit>

namespace engine::render {
	namespace {
		uint64_t LayerSignature(uint64_t key, const scene::TerrainLayer &layer) {
			for (const float value :
				 {layer.Colour.R,
				  layer.Colour.G,
				  layer.Colour.B,
				  layer.Roughness,
				  layer.MinimumSlope,
				  layer.MaximumSlope,
				  layer.MinimumHeight,
				  layer.MaximumHeight,
				  layer.SlopeBlend,
				  layer.HeightBlend,
				  layer.From})
				key = scene::MixSignature(key, std::bit_cast<uint32_t>(value));
			return scene::MixSignature(key, uint64_t(layer.Index) | uint64_t(layer.Grows) << 8);
		}
	}

	void CollectTerrain(ecs::Store &store, std::optional<TerrainView> &view) {
		if (!scene::HasSmoothTerrain(store)) {
			view.reset();
			return;
		}
		ENGINE_PROFILE_CAT("collect terrain", core::ProfileCategory::Render);
		if (!view) view.emplace();
		const scene::SmoothTerrain settings = scene::SmoothTerrainSettings(store);
		// The volume is swapped whole when an edit lands, so an unchanged handle is
		// unchanged ground.
		const std::shared_ptr<const scene::TerrainVolume> before = view->Ground.Volume;
		view->Ground = scene::TerrainSnapshotOf(store);
		if (view->EditsKey == 0 || view->Ground.Volume != before) {
			uint64_t key = 1;
			for (const scene::TerrainPlacedBrick &brick : view->Ground.Volume->Bricks())
				key = scene::MixSignature(key, brick.Signature);
			view->EditsKey = key == 0 ? 1 : key;
		}
		view->Origin = world::WorldOriginOf(store);
		view->Horizon = settings.Horizon;
		view->Detail = settings.Detail;
		view->Layers = scene::TerrainLayersOf(store);
		uint64_t key = 1;
		for (const scene::TerrainLayer &layer : view->Layers)
			key = LayerSignature(key, layer);
		view->LayersKey = key == 0 ? 1 : key;
	}
}
