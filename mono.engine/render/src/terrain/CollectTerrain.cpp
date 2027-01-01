// See `engine/render/terrain/TerrainView.hpp`.

#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/terrain/TerrainView.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/content/Terrain.hpp>

#include <bit>

namespace engine::render {
	namespace {
		uint64_t
		LayerSignature(uint64_t key, const scene::TerrainLayer &layer, const scene::MaterialMaps &maps) {
			for (const core::Name &name :
				 {maps.Colour,
				  maps.Normal,
				  maps.Roughness,
				  maps.Occlusion,
				  maps.Height,
				  maps.PackedPbr,
				  maps.Scatter})
				key = scene::TerrainMix(key, name.Id());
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
				  layer.From,
				  layer.CrownSize,
				  layer.TileSize,
				  layer.NearWater,
				  layer.TurfHeight,
				  layer.TurfFrom,
				  layer.TurfSize,
				  layer.TurfColour.R,
				  layer.TurfColour.G,
				  layer.TurfColour.B,
				  layer.Cover,
				  layer.PatchSize,
				  layer.UnderTrees,
				  maps.SpecularFactor,
				  layer.MinimumTemperature,
				  layer.MaximumTemperature,
				  layer.TemperatureBlend,
				  layer.MinimumMoisture,
				  layer.MaximumMoisture,
				  layer.MoistureBlend,
				  layer.MinimumRock,
				  layer.MaximumRock,
				  maps.Scattering,
				  maps.Sparkle,
				  maps.SparkleGrains})
				key = scene::TerrainMix(key, std::bit_cast<uint32_t>(value));
			return scene::TerrainMix(
				key,
				uint64_t(layer.Index) | uint64_t(layer.Grows) << 8 | uint64_t(maps.RoughnessChannel) << 16 |
					uint64_t(maps.OcclusionChannel) << 24 | uint64_t(maps.HeightChannel) << 32
			);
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
		view->Ground = scene::TerrainSnapshotOf(store, scene::TerrainWait::Never);
		if (view->EditsKey == 0 || view->Ground.Volume != before) {
			uint64_t key = 1;
			for (const scene::TerrainPlacedBrick &brick : view->Ground.Volume->Bricks())
				key = scene::TerrainMix(key, brick.Signature);
			view->EditsKey = key == 0 ? 1 : key;
		}
		view->Origin = world::WorldOriginOf(store);
		const ecs::Entity terrain = scene::TerrainInstanceOf(store);
		const auto *const tags = store.Get<scene::Tags>(terrain);
		view->Source = terrain.Id;
		view->Tags = tags != nullptr ? tags->Mask : 0;
		view->Horizon = settings.Horizon;
		view->Detail = settings.Detail;
		view->Layers = scene::TerrainLayersOf(store);
		view->Maps.clear();
		uint64_t key = 1;
		for (const scene::TerrainLayer &layer : view->Layers) {
			view->Maps.push_back(
				layer.Material.IsValid() ? scene::ColourMapOf(store, layer.Material) : scene::MaterialMaps{}
			);
			key = LayerSignature(key, layer, view->Maps.back());
		}
		view->LayersKey = key == 0 ? 1 : key;
		const auto *const woods = store.Resource<scene::FarWoodsShown>();
		const bool wooded = woods != nullptr && view->Ground.Round != nullptr;
		view->Woods = wooded ? woods->Woods : nullptr;
		view->Bare = wooded ? woods->Bare : nullptr;
		view->Cleared = wooded ? woods->Cleared : nullptr;
		view->Rivers.reset();
		// Those of a round body are there without anybody who speaks for them.
		if (view->Ground.Round != nullptr) view->Rivers = scene::WaterAppearance{};
		if (view->Ground.Rivers != nullptr || view->Ground.Round != nullptr)
			store.Each<const scene::WaterBody>([&](ecs::Entity entity, const scene::WaterBody &body) {
				if (!body.Enabled || body.Shape != scene::WaterShape::Terrain) return;
				const auto *const look = store.Get<scene::WaterAppearance>(entity);
				view->Rivers = look != nullptr ? *look : scene::WaterAppearance{};
			});
	}
}
