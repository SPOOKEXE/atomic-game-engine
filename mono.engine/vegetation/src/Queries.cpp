#include "RoundPlacement.hpp"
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
#include <optional>
#include <tuple>
#include <utility>

namespace engine::vegetation {

	namespace {
		using core::Vector3;

		// The ground of a world with planets, for a question from outside.
		struct RoundWorld {
			GeneratedGround Ground;
			RoundCells Cells;
		};
		// None on flat ground, and none for a layer that grows on a painted mask.
		std::optional<RoundWorld> RoundWorldOf(const ecs::Store &store, const VegetationLayer *layer) {
			if (layer != nullptr && layer->Mask.IsValid()) return std::nullopt;
			// To ask for the ground may begin its rivers, which changes nothing that is seen.
			GeneratedGround ground = GroundOf(const_cast<ecs::Store &>(store));
			if (!ground.Smooth || ground.Smooth->Round == nullptr) return std::nullopt;
			RoundCells cells(ground.Smooth->Round);
			return RoundWorld{std::move(ground), std::move(cells)};
		}
		// The ground under a place, whatever its height, as a plant that asks for nothing would find it.
		RoundSite SiteUnder(const RoundWorld &round, const world::WorldPoint &place, const Vector3 &normal) {
			const PlanetPlace at{place.X, place.Y, place.Z};
			RoundSoil soil(round.Ground, round.Cells, {});
			RoundSite site = soil.SiteAt(round.Cells.EyeAt(place).Body, round.Cells.Ground().UpAt(at));
			site.Normal = normal;
			return site;
		}

		void AppendNear(
			ecs::Store &store,
			ecs::Entity entity,
			const VegetationLayer &layer,
			const Vector3 &centre,
			float radius,
			bool ground,
			std::vector<PlantNear> &out
		) {
			PlacementSettings settings = PlacementOf(layer);
			settings.Zero = world::WorldPointOf(store, {});
			std::vector<SpeciesRecipe> species;
			std::vector<PlantInstance> plants;
			const VegetationClearings *clearings = store.Get<VegetationClearings>(entity);
			const auto report = [&] {
				for (const PlantInstance &plant : plants) {
					const float distance = (plant.Position - centre).Magnitude();
					if (distance > radius || (clearings != nullptr && IsCleared(*clearings, plant.Position)))
						continue;
					const SpeciesRecipe &recipe = species[plant.Species];
					const float height =
						recipe.Height * AgeScale(VariantAge(recipe, plant.Variant)) * plant.Scale;
					out.push_back({entity, recipe.Name, plant, height, distance});
				}
			};
			if (const std::optional<RoundWorld> round = RoundWorldOf(store, &layer)) {
				PlanetSpecies held = PlanetSpeciesOf(store, layer, round->Cells.Seeds());
				species = std::move(held.Recipes);
				if (species.empty()) return;
				const auto demands = DemandOf(species, settings.Density, ground);
				const RoundEye eye = round->Cells.EyeAt(PlaceOf(settings.Zero, centre));
				std::vector<ChunkKey> chunks;
				if (eye.Over < radius + 1.0f)
					round->Cells.Within(eye.Body, eye.Foot, radius + 1.0, 0, chunks);
				RoundSoil soil(round->Ground, round->Cells, settings.Zero);
				float altitude = 0.0f;
				for (const ChunkKey &chunk : chunks)
					PlaceRoundPlants(
						species, held.Biomes, settings, soil, demands, chunk, 0, plants, altitude, ground
					);
				return report();
			}
			species = SpeciesOfLayer(store, layer);
			if (species.empty()) return;
			const auto demands = DemandOf(species, settings.Density, ground);
			// A sunken plant's root is a little off its site.
			const PlacementArea area =
				PlacementArea{{centre.X, centre.Z}, {centre.X, centre.Z}}.Grown(radius + 1.0f);
			const GatheredSites sites =
				layer.Mask.IsValid()
					? GatherPainted(
						  *PaintedGround(store, layer.Mask),
						  area,
						  demands,
						  settings.Seed,
						  ground,
						  MovingGround(store, entity)
					  )
					: GatherGenerated(GroundOf(store), settings.Zero, area, demands, settings.Seed, ground);
			PlacePlants(species, settings, {sites[0], sites[1], sites[2]}, area, plants, ground);
			report();
		}

		// Whether the question is one, its radius cut to what may be asked.
		bool Askable(const Vector3 &centre, float &radius) {
			const bool finite = std::isfinite(centre.X) && std::isfinite(centre.Y) && std::isfinite(centre.Z);
			if (!finite || !(radius > 0.0f)) return false;
			radius = std::min(radius, MAXIMUM_QUERY_RADIUS);
			return true;
		}

		void SortNear(std::vector<PlantNear> &plants) {
			std::ranges::sort(plants, [](const PlantNear &a, const PlantNear &b) {
				return std::tie(a.Distance, a.Layer.Id, a.Plant.Key) <
					   std::tie(b.Distance, b.Layer.Id, b.Plant.Key);
			});
		}
	}

	std::vector<PlantNear>
	PlantsNear(ecs::Store &store, const Vector3 &centre, float radius, ecs::Entity layer, bool ground) {
		ENGINE_PROFILE_CAT("vegetation.plants-near", core::ProfileCategory::Terrain);
		std::vector<PlantNear> out;
		if (!Askable(centre, radius)) return out;
		// The walk hands out const rows only.
		const_cast<ecs::Store &>(store).Each<const VegetationLayer>([&](ecs::Entity entity,
																		const VegetationLayer &held) {
			if (!held.Enabled || (layer != ecs::NULL_ENTITY && layer != entity)) return;
			AppendNear(store, entity, held, centre, radius, ground, out);
		});
		SortNear(out);
		return out;
	}

	std::vector<PlantNear> StandingPlantsNear(
		const ecs::Store &store, const Vector3 &centre, float radius, ecs::Entity layer, bool ground
	) {
		ENGINE_PROFILE_CAT("vegetation.standing-near", core::ProfileCategory::Terrain);
		std::vector<PlantNear> out;
		if (!Askable(centre, radius)) return out;
		AppendStanding(store, centre, radius, layer, ground, out);
		SortNear(out);
		return out;
	}

	namespace {
		// The climate a plant of the layer would have there, for a question from outside.
		ClimateSample SampleNear(
			const ecs::Store &store,
			const VegetationLayer *layer,
			const ClimateSettings &climate,
			const world::WorldPoint &place,
			const Vector3 &normal
		) {
			// To ask for the ground may begin its rivers, which changes nothing that is seen.
			const GeneratedGround ground = GroundOf(const_cast<ecs::Store &>(store));
			const float water = ground.Smooth ? WaterBeside(*ground.Smooth, place.X, place.Z) : NO_WATER;
			// A painted mask need not lie on the generated ground, so its plants ignore it.
			const bool generated = layer == nullptr || !layer->Mask.IsValid();
			const float hollow = generated ? HollowAt(ground, place.X, place.Z) : 0.0f;
			return SampleClimate(climate, place, normal, water, hollow);
		}
	}

	ClimateSample
	ClimateAt(const ecs::Store &store, ecs::Entity layer, const Vector3 &position, const Vector3 &normal) {
		const VegetationLayer *held = store.Get<VegetationLayer>(layer);
		const world::WorldPoint place = world::WorldPointOf(store, position);
		if (const std::optional<RoundWorld> round = RoundWorldOf(store, held))
			return ClimateOf(
				PlacementOf(held != nullptr ? *held : VegetationLayer{}), SiteUnder(*round, place, normal)
			);
		return SampleNear(
			store, held, PlacementOf(held != nullptr ? *held : VegetationLayer{}).Climate, place, normal
		);
	}

	core::Color3 GroundColourAt(
		const ecs::Store &store, ecs::Entity layer, const Vector3 &position, const Vector3 &normal
	) {
		const VegetationLayer *held = store.Get<VegetationLayer>(layer);
		const PlacementSettings settings = PlacementOf(held != nullptr ? *held : VegetationLayer{});
		const world::WorldPoint place = world::WorldPointOf(store, position);
		if (const std::optional<RoundWorld> round = RoundWorldOf(store, held))
			return GroundColourOf(settings, SiteUnder(*round, place, normal));
		return GroundColour(
			settings.Palette,
			SampleNear(store, held, settings.Climate, place, normal),
			1.0f,
			place,
			settings.Seed
		);
	}
}
