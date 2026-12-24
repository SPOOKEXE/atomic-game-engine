#include "Seeds.hpp"
#include "Sites.hpp"
#include "StreamState.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/vegetation/Streaming.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <algorithm>
#include <cmath>
#include <tuple>

namespace engine::vegetation {

	namespace {
		using core::Vector3;

		void AppendNear(
			ecs::Store &store,
			ecs::Entity entity,
			const VegetationLayer &layer,
			const Vector3 &centre,
			float radius,
			bool ground,
			std::vector<PlantNear> &out
		) {
			const std::vector<SpeciesRecipe> species = SpeciesOfLayer(store, layer);
			if (species.empty()) return;
			PlacementSettings settings = PlacementOf(layer);
			settings.Zero = world::WorldPointOf(store, {});
			const auto demands = DemandOf(species, settings.Density);
			// A sunken plant's root is a little off its site.
			const PlacementArea area =
				PlacementArea{{centre.X, centre.Z}, {centre.X, centre.Z}}.Grown(radius + 1.0f);
			const GatheredSites sites =
				layer.Mask.IsValid()
					? GatherPainted(
						  store, layer.Mask, area, demands, settings.Seed, ground, MovingGround(store, entity)
					  )
					: GatherGenerated(GroundOf(store), settings.Zero, area, demands, settings.Seed, ground);
			std::vector<PlantInstance> plants;
			PlacePlants(species, settings, {sites[0], sites[1], sites[2]}, area, plants, ground);
			const VegetationClearings *clearings = store.Get<VegetationClearings>(entity);
			for (const PlantInstance &plant : plants) {
				const float distance = (plant.Position - centre).Magnitude();
				if (distance > radius || (clearings != nullptr && IsCleared(*clearings, plant.Position)))
					continue;
				const SpeciesRecipe &recipe = species[plant.Species];
				const float height =
					recipe.Height * AgeScale(VariantAge(recipe, plant.Variant)) * plant.Scale;
				out.push_back({entity, recipe.Name, plant, height, distance});
			}
		}
	}

	std::vector<PlantNear>
	PlantsNear(ecs::Store &store, const Vector3 &centre, float radius, ecs::Entity layer, bool ground) {
		ENGINE_PROFILE("vegetation.plants-near");
		std::vector<PlantNear> out;
		const bool finite = std::isfinite(centre.X) && std::isfinite(centre.Y) && std::isfinite(centre.Z);
		if (!finite || !(radius > 0.0f)) return out;
		radius = std::min(radius, MAXIMUM_QUERY_RADIUS);
		// The walk hands out const rows only.
		const_cast<ecs::Store &>(store).Each<const VegetationLayer>([&](ecs::Entity entity,
																		const VegetationLayer &held) {
			if (!held.Enabled || (layer != ecs::NULL_ENTITY && layer != entity)) return;
			AppendNear(store, entity, held, centre, radius, ground, out);
		});
		std::ranges::sort(out, [](const PlantNear &a, const PlantNear &b) {
			return std::tie(a.Distance, a.Layer.Id, a.Plant.Key) <
				   std::tie(b.Distance, b.Layer.Id, b.Plant.Key);
		});
		return out;
	}

	namespace {
		// The same for a place of the world, for a question from outside.
		float WaterNear(const ecs::Store &store, const world::WorldPoint &place) {
			if (!scene::HasSmoothTerrain(store)) return NO_WATER;
			// To ask for the ground may begin its rivers, which changes nothing that is seen.
			const scene::TerrainSnapshot ground =
				scene::TerrainSnapshotOf(const_cast<ecs::Store &>(store), scene::TerrainWait::Never);
			return WaterBeside(ground, place.X, place.Z);
		}
	}

	ClimateSample
	ClimateAt(const ecs::Store &store, ecs::Entity layer, const Vector3 &position, const Vector3 &normal) {
		const VegetationLayer *held = store.Get<VegetationLayer>(layer);
		const world::WorldPoint place = world::WorldPointOf(store, position);
		return SampleClimate(
			PlacementOf(held != nullptr ? *held : VegetationLayer{}).Climate,
			place,
			normal,
			WaterNear(store, place)
		);
	}

	core::Color3 GroundColourAt(
		const ecs::Store &store, ecs::Entity layer, const Vector3 &position, const Vector3 &normal
	) {
		const VegetationLayer *held = store.Get<VegetationLayer>(layer);
		const PlacementSettings settings = PlacementOf(held != nullptr ? *held : VegetationLayer{});
		const world::WorldPoint place = world::WorldPointOf(store, position);
		return GroundColour(
			settings.Palette,
			SampleClimate(settings.Climate, place, normal, WaterNear(store, place)),
			1.0f,
			place,
			settings.Seed
		);
	}
}
