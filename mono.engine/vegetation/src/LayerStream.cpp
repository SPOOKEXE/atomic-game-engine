#include "LayerStream.hpp"

#include "FarClearings.hpp"
#include "FarWoodsTable.hpp"
#include "GrownPlants.hpp"
#include "RoundPlacement.hpp"
#include "Seeds.hpp"
#include "StreamState.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <iterator>
#include <limits>
#include <utility>

namespace engine::vegetation {

	namespace {
		using core::Vector3;

		// How far past its edge a chunk is kept, so standing on a border builds
		// nothing twice.
		constexpr float KEEP = 8.0f;
		// Work only looked at that a layer keeps in flight, so a slow machine does
		// not queue seconds of it.
		constexpr size_t MAXIMUM_LOOSE = 8;
		// A viewer moves this far before chunks are looked for that came into reach. Those
		// near it are measured again at each `VIEWER_STEP`.
		constexpr float FAR_STEP = 3.0f;
		// Metres a tick, 120 a second: how fast a body may be and still find the trunks standing.
		constexpr float FASTEST_BODY = 2.0f;

		// Ticks from the start of a chunk until its trunks stand. It follows from the distance
		// alone, so slow workers have the longer the less anybody needs them.
		uint64_t LeadOf(float body) {
			const float away = body < TRUNK_DISTANCE ? body : TRUNK_DISTANCE;
			return PUBLISH_TICKS + static_cast<uint64_t>(away / FASTEST_BODY);
		}

		// Whether each of two lists of places is less than `step` from the other's.
		bool Within(std::span<const Vector3> now, std::span<const Vector3> before, float step) {
			return std::ranges::equal(now, before, [step](const Vector3 &a, const Vector3 &b) {
				return (a - b).MagnitudeSquared() < step * step;
			});
		}

		// Further than anything is looked for.
		constexpr float NOWHERE = 1e9f;

		double MillisecondsSince(std::chrono::steady_clock::time_point start) {
			return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
				.count();
		}

		// Wood that comes into reach or leaves it this far away waits, so that all of it
		// changes together: each change makes the renderer draw its wide shadow maps again.
		constexpr float HOLD_BEYOND = 96.0f;
		constexpr uint64_t HOLD_TICKS = 120;
		// In so many the painted ground gives way to low plants that have come.
		constexpr uint64_t TAKE_OVER_TICKS = 20;

		constexpr int REGION_SHIFT = 1;
		static_assert(REGION_CHUNKS == int64_t{1} << REGION_SHIFT);
		ChunkKey RegionOf(ChunkKey key) {
			return Within(key, REGION_SHIFT);
		}

		// Ticks a grown individual without a plant is kept on a planet, where who travels leaves one
		// biome's behind for the next.
		constexpr uint64_t IDLE_TICKS = 1800;
		// Ticks without work after which what chunks tell each other is let go of.
		constexpr uint64_t STANDS_TICKS = 120;

		uint64_t SignatureOf(const PlacementSettings &settings, uint64_t grown, const core::Name &mask) {
			uint64_t hash = Combine(grown, mask.Id());
			const ClimateSettings &climate = settings.Climate;
			const GroundPalette &palette = settings.Palette;
			for (const float value :
				 {settings.Density,
				  climate.Temperature,
				  climate.TemperatureVariation,
				  climate.Moisture,
				  climate.MoistureVariation,
				  climate.Fertility,
				  climate.FertilityVariation,
				  climate.Scale,
				  climate.LapseRate,
				  climate.WaterLevel,
				  palette.Lush.R,
				  palette.Lush.G,
				  palette.Lush.B,
				  palette.Dry.R,
				  palette.Dry.G,
				  palette.Dry.B,
				  palette.Moss.R,
				  palette.Moss.G,
				  palette.Moss.B,
				  palette.Cold.R,
				  palette.Cold.G,
				  palette.Cold.B})
				hash = Combine(hash, std::bit_cast<uint32_t>(value));
			return hash;
		}
	}

	PlacedPlants PlaceArea(
		const Generation &from,
		const PlacementArea &area,
		const Vector3 &frame,
		const GatheredSites &sites,
		bool cover,
		bool draws,
		const std::atomic<bool> &cancelled,
		std::optional<uint64_t> known
	) {
		const auto start = std::chrono::steady_clock::now();
		PlacedPlants out;
		out.Sites = HashSites(sites, cover);
		out.Same = known == out.Sites;
		if (out.Same) return out;
		std::vector<PlantInstance> plants;
		PlacePlants(
			from.Species, from.Settings, {sites[0], sites[1], sites[2]}, area, plants, cover, &cancelled
		);
		// The trees above shaded the cover, and belong to the chunk's other part.
		if (cover)
			std::erase_if(plants, [](const PlantInstance &plant) { return plant.Layer != Stratum::Ground; });
		out.Count = plants.size();
		double height = 0.0;
		for (const PlantInstance &plant : plants)
			height += plant.Position.Y;
		if (!plants.empty()) out.Height = static_cast<float>(height / static_cast<double>(plants.size()));
		if (draws) out.Packed = PackPlants(plants, frame);
		if (!cover) {
			plants.shrink_to_fit();
			out.Woody = std::move(plants);
		}
		out.Milliseconds = MillisecondsSince(start);
		return out;
	}

	PlacedPlants PlaceSquare(
		const Generation &from,
		const GeneratedGround &ground,
		const std::array<StratumDemand, STRATUM_COUNT> &demands,
		ChunkKey key,
		int shift,
		const Vector3 &frame,
		bool cover,
		bool draws,
		bool coarse,
		const std::atomic<bool> &cancelled,
		std::optional<uint64_t> known
	) {
		const auto start = std::chrono::steady_clock::now();
		RoundSoil soil(ground, *from.Cells, from.Settings.Zero, coarse);
		PlacedPlants out;
		// All else that decides is in the rules.
		out.Sites = soil.EditsIn(key, shift);
		out.Same = known == out.Sites;
		if (out.Same) return out;
		std::vector<PlantInstance> plants;
		if (shift == 0)
			PlaceRoundChunk(
				from.Species,
				from.Biomes,
				from.Settings,
				soil,
				*from.Stands,
				demands,
				key,
				cover,
				plants,
				out.Height,
				&cancelled
			);
		else
			PlaceRoundPlants(
				from.Species,
				from.Biomes,
				from.Settings,
				soil,
				demands,
				key,
				shift,
				plants,
				out.Height,
				cover,
				&cancelled
			);
		out.Count = plants.size();
		if (draws) out.Packed = PackPlants(plants, frame);
		if (!cover) {
			plants.shrink_to_fit();
			out.Woody = std::move(plants);
		}
		out.Milliseconds = MillisecondsSince(start);
		return out;
	}

	bool SameViews(
		std::span<const scene::ViewThrough> now, std::span<const scene::ViewThrough> before, float step
	) {
		return std::ranges::equal(
			now, before, [step](const scene::ViewThrough &a, const scene::ViewThrough &b) {
				return std::abs(a.Gone - b.Gone) < step &&
					   (a.Place - b.Place).MagnitudeSquared() < step * step;
			}
		);
	}

	void LayerStream::Step(
		ecs::Store &store,
		FieldPool &pool,
		VegetationRole role,
		const VegetationBudget &budget,
		std::span<const Vector3> bodies,
		size_t cameras,
		std::span<const Vector3> viewers,
		std::span<const scene::ViewThrough> through,
		std::span<const Vector3> ahead,
		std::span<const Vector3> farAhead,
		bool moved,
		uint64_t species
	) {
		{
			ENGINE_PROFILE_CAT("vegetation.watch", core::ProfileCategory::Terrain);
			if (!Refit(store, pool, role, *store.Get<VegetationLayer>(Layer), species)) return;
			TendWoods(role);
			WatchPaint(store);
			WatchDigging(store);
			WatchClearings(store);
		}
		// Before publishing, which waits for the chunks this finds solid.
		if (Chunks.empty()) Opens = store.Time().Tick + FIRST_TICKS;
		if (Now->Cells != nullptr) {
			Cameras = cameras;
			Ahead.assign(ahead.begin(), ahead.end());
			Lead = 0.0f;
			for (const Vector3 &place : ahead) {
				float nearest = 1e18f;
				for (const Vector3 &viewer : viewers)
					nearest = std::min(nearest, (place - viewer).MagnitudeSquared());
				Lead = std::max(Lead, std::sqrt(nearest));
			}
		}
		Through.assign(through.begin(), through.end());
		if (Unsurveyed || (moved && Outgrown(role, bodies, viewers)))
			Survey(store, role, bodies, viewers, ahead, farAhead);
		else if (moved)
			SurveyNear(store.Time().Tick, role, bodies, viewers);
		Publish(store, pool);
		if (Dirty || Pending) {
			Dirty = false;
			Work(store, pool, role, budget);
			StandsUntil = store.Time().Tick + STANDS_TICKS;
		} else if (store.Time().Tick >= StandsUntil) {
			StandsUntil = NEVER;
			if (Now->Stands != nullptr) Now->Stands->Clear();
		} else if (store.Time().Tick >= IdleUntil) {
			DropUnused(store, pool, budget.IdleBytes);
		}
		// Another layer may have given a field back.
		if (RegionsStale || (RegionsHeld && (store.Time().Tick >= HeldUntil || Pruned != Now)) ||
			(Short && pool.Fields < budget.Fields))
			FillRegions(store, pool, budget.Fields);
		FillGroves(store, pool, budget.Fields);
	}

	void LayerStream::Clear(ecs::Store &store, FieldPool &pool) {
		for (auto &[key, chunk] : Chunks)
			Uproot(store, chunk);
		Order.clear();
		Close = 0;
		Chunks.clear();
		for (auto &[key, region] : Regions)
			ReleaseField(store, pool, region.Field);
		Regions.clear();
		RegionsHeld = false;
		for (auto &[key, individual] : Individuals)
			ReleaseIndividual(store, pool, individual.Mesh);
		Individuals.clear();
		ClearRing(store, pool);
		for (const Batches *batches : {&Timed, &Loose})
			for (const std::unique_ptr<Batch> &batch : *batches)
				batch->Scope.Cancel();
		FarOff.reset();
		if (FarOffComing != nullptr) FarOffComing->Scope.Cancel();
	}

	void LayerStream::TakeBatches(Batches &out) {
		for (Batches *batches : {&Timed, &Loose}) {
			std::ranges::move(*batches, std::back_inserter(out));
			batches->clear();
		}
		// Tiles are kept in their fields' frames, so a moved origin cancels none.
		std::erase_if(Ring, [&](std::unique_ptr<Batch> &batch) {
			if (!batch->Scope.CancelFlag().load(std::memory_order_relaxed)) return false;
			out.push_back(std::move(batch));
			return true;
		});
		if (FarOffComing != nullptr && FarOffComing->Scope.CancelFlag().load(std::memory_order_relaxed))
			out.push_back(std::move(FarOffComing));
	}

	bool LayerStream::TakeAdrift() {
		return std::exchange(Adrift, false);
	}

	void LayerStream::Refresh() {
		for (auto &[key, chunk] : Chunks)
			for (Planting *planting : {&chunk.Woody, &chunk.Cover}) {
				planting->Recheck = planting->Afresh = true;
				planting->Sites = 0;
			}
		for (auto &[key, tile] : Tiles)
			tile.Recheck = true;
		RingDue = true;
		Dirty = true;
	}

	void LayerStream::AppendStanding(
		const Vector3 &centre, float radius, bool ground, std::vector<PlantNear> &out
	) const {
		if (Now == nullptr) return;
		const world::WorldPoint &zero = Now->Settings.Zero;
		const auto add = [&](const SpeciesRecipe &recipe, const PlantInstance &plant) {
			const float distance = (plant.Position - centre).Magnitude();
			if (distance > radius || IsCleared(Clearings, plant.Position)) return;
			const float height = recipe.Height * AgeScale(VariantAge(recipe, plant.Variant)) * plant.Scale;
			out.push_back({Layer, recipe.Name, plant, height, distance});
		};
		const auto visit = [&](ChunkKey key) {
			const auto found = Chunks.find(key);
			if (found == Chunks.end()) return;
			const Chunk &chunk = found->second;
			const Stems &stems = chunk.Coming ? *chunk.Coming : chunk.Roots;
			for (const PlantInstance &plant : stems.Plants)
				add(stems.From->Species[plant.Species], plant);
			if (!ground) return;
			// The cover is kept as it is drawn, in its region's frame.
			const Vector3 from = centre - FrameOf(RegionOf(key), REGION_SHIFT);
			for (const PackedPlants &packed : chunk.Cover.Packed)
				for (const scene::FoliageInstance &instance : packed.Plants) {
					if ((instance.Position - from).MagnitudeSquared() > radius * radius) continue;
					PlantInstance plant;
					plant.Species = static_cast<uint16_t>(packed.Slot / PLANT_VARIANTS);
					plant.Variant = static_cast<uint8_t>(packed.Slot % PLANT_VARIANTS);
					plant.Position = centre + (instance.Position - from);
					plant.Up = scene::FoliageInstanceFrame(instance).UpVector();
					plant.Scale = instance.Scale;
					add(chunk.Cover.From->SpeciesAt(packed), plant);
				}
		};
		if (Now->Cells != nullptr) {
			std::vector<ChunkKey> near;
			AppendNear(centre, radius, 0, near);
			std::ranges::for_each(near, visit);
			return;
		}
		const auto squareAt = [](float at, double origin) {
			return static_cast<int64_t>(std::floor((at + origin) / CHUNK_EXTENT));
		};
		const int64_t lastX = squareAt(centre.X + radius, zero.X),
					  lastZ = squareAt(centre.Z + radius, zero.Z);
		for (int64_t x = squareAt(centre.X - radius, zero.X); x <= lastX; ++x)
			for (int64_t z = squareAt(centre.Z - radius, zero.Z); z <= lastZ; ++z)
				visit({x, z});
	}

	void LayerStream::Shift(const Vector3 &delta) {
		for (auto &[key, chunk] : Chunks) {
			// Whether the workers were done with them must not count, so they are placed again.
			for (Planting *planting : {&chunk.Woody, &chunk.Cover}) {
				if (planting->Job == 0 && !(planting == &chunk.Woody && chunk.Coming)) continue;
				planting->Job = 0;
				planting->Recheck = planting->Afresh = true;
			}
			chunk.Coming.reset();
			chunk.RootAt = 0;
			// What is packed is in its region's frame, which the scene moves.
			for (PlantInstance &plant : chunk.Roots.Plants)
				plant.Position = plant.Position + delta;
			// On round ground it is told from the body.
			if (Now != nullptr && Now->Cells == nullptr) chunk.Height += delta.Y;
		}
		for (VegetationClearing &clearing : Clearings.Spheres)
			clearing.Centre = clearing.Centre + delta;
		ClearedStale = !Clearings.Spheres.empty();
		Paint.Shift(delta);
		for (Vector3 &viewer : RingSeen)
			viewer = viewer + delta;
		for (scene::ViewThrough &view : RingThrough)
			view.Place = view.Place + delta;
		// What is in work was asked for in the old coordinates.
		for (const Batches *batches : {&Timed, &Loose})
			for (const std::unique_ptr<Batch> &batch : *batches)
				batch->Scope.Cancel();
		Adrift = true;
		Growing.clear();
		Dirty = Unsurveyed = true;
	}

	void LayerStream::AppendBare(uint64_t tick, std::vector<scene::BareSquare> &out) const {
		if (FarOff == nullptr || Now->Cells == nullptr) return;
		const auto missing = [tick](const Planting &planting) {
			// Nothing grows there, or all of it was cleared.
			if (planting.Placed && planting.Dressed && planting.Standing.empty()) return 0.0f;
			if (planting.DrawnAt == 0) return 1.0f;
			return std::max(1.0f - float(tick - planting.DrawnAt) / float(TAKE_OVER_TICKS), 0.0f);
		};
		for (const ChunkPlace &place : Order) {
			const Chunk &chunk = *place.Held;
			const float grass = chunk.Distance <= Settings.GroundDistance ? missing(chunk.Cover) : 0.0f;
			const float shrubs = chunk.Distance <= Settings.ViewDistance ? missing(chunk.Woody) : 0.0f;
			if ((grass <= 0.0f && shrubs <= 0.0f) || !chunk.Foot) continue;
			scene::BareSquare square{Now->Cells->BodyOf(place.Key).Middle, 0.0f, grass, shrubs};
			for (size_t axis = 0; axis < 3; ++axis)
				square.Middle[axis] += (*chunk.Foot)[axis];
			square.Half = float(Now->Cells->Extent(place.Key, 0) * 0.5);
			out.push_back(square);
		}
	}

	const std::vector<scene::ClearedPlace> &LayerStream::ClearedPlaces() {
		if (!ClearedStale || FarOff == nullptr || Now->Cells == nullptr) return Cleared;
		ClearedStale = false;
		Cleared.clear();
		const world::WorldPoint &zero = Now->Settings.Zero;
		AppendClearedPlaces(
			Clearings.Spheres,
			[&](const Vector3 &at) {
				const PlanetPlace up = Now->Cells->Ground().UpAt(
					{zero.X + double(at.X), zero.Y + double(at.Y), zero.Z + double(at.Z)}
				);
				return Vector3{float(up[0]), float(up[1]), float(up[2])};
			},
			Cleared
		);
		for (scene::ClearedPlace &place : Cleared)
			place.Middle = {place.Middle[0] + zero.X, place.Middle[1] + zero.Y, place.Middle[2] + zero.Z};
		return Cleared;
	}

	VegetationStats LayerStream::Stats() const {
		VegetationStats stats;
		stats.Chunks = Chunks.size();
		stats.Waiting = Waiting + (RegionsHeld ? 1 : 0);
		stats.Individuals = Individuals.size();
		for (const auto &[key, individual] : Individuals)
			stats.MeshBytes += individual.Mesh.Bytes;
		for (const auto &[key, chunk] : Chunks) {
			stats.Trunks += chunk.Trunks.size();
			stats.PlantBytes += chunk.Roots.Plants.capacity() * sizeof(PlantInstance);
			for (const Planting *planting : {&chunk.Woody, &chunk.Cover}) {
				size_t &count = planting == &chunk.Woody ? stats.Trees : stats.GroundPlants;
				for (const PackedPlants &packed : planting->Packed)
					stats.PlantBytes += packed.Plants.capacity() * sizeof(scene::FoliageInstance);
				for (const StandingBatch &standing : planting->Standing) {
					const size_t plants = standing.Plants.Count();
					count += plants;
					stats.PlantBytes += plants * sizeof(scene::FoliageInstance);
					const Individual &individual = Individuals.at(standing.Individual);
					if (chunk.Distance >= individual.Distances.End * individual.Largest) continue;
					stats.Triangles +=
						plants * individual.Mesh.Triangles[LevelAt(individual, chunk.Distance)];
				}
			}
		}
		for (const auto &[key, region] : Regions) {
			stats.Fields += region.Field != ecs::NULL_ENTITY ? 1 : 0;
			stats.Batches += region.Batches;
			stats.Undrawn += region.Undrawn;
		}
		CountRing(stats);
		stats.LastPlaceMilliseconds = Placing.Last;
		stats.MeanPlaceMilliseconds = Placing.Mean();
		stats.LastGrowMilliseconds = Raising.Last;
		stats.MeanGrowMilliseconds = Raising.Mean();
		return stats;
	}

	// The mesh an individual of scale one has at a distance.
	size_t LayerStream::LevelAt(const Individual &individual, float distance) {
		size_t level = 0;
		while (level + 1 < PLANT_LEVELS && distance >= individual.Distances.Levels[level])
			++level;
		return level;
	}

	float LayerStream::Reach(VegetationRole role) const {
		return role == VegetationRole::Colliders ? TRUNK_DISTANCE : std::max(Settings.ViewDistance, 0.0f);
	}

	// Follows edits of the layer and its species.
	bool LayerStream::Refit(
		ecs::Store &store,
		FieldPool &pool,
		VegetationRole role,
		const VegetationLayer &wanted,
		uint64_t species
	) {
		// A row with something that is no number never equals itself, and would be an
		// edit every tick.
		if (!(wanted == wanted)) {
			VegetationLayer held = wanted;
			ClampLayer(held);
			return Refit(store, pool, role, held, species);
		}
		const world::WorldPoint zero = world::WorldPointOf(store, {});
		std::optional<GeneratedGround> ground;
		uint64_t groundSignature = 0;
		if (!wanted.Mask.IsValid()) {
			ground = GroundOf(store);
			groundSignature = ground->Signature();
		}
		const bool edited = Now == nullptr || !(wanted == Settings);
		const bool shifted =
			Now != nullptr && (zero.X != Now->Settings.Zero.X || zero.Y != Now->Settings.Zero.Y ||
							   zero.Z != Now->Settings.Zero.Z);
		if (!edited && !shifted && species == Species && groundSignature == GroundSignature) return true;
		Dirty = Unsurveyed = true;
		if (wanted.Mask != Settings.Mask) Paint = {};
		RingDue = true;
		if (wanted.ViewDistance != Settings.ViewDistance || FarReachOf(wanted) != FarReachOf(Settings) ||
			wanted.GroundDistance != Settings.GroundDistance || wanted.DetailScale != Settings.DetailScale ||
			wanted.Bend != Settings.Bend || wanted.BendStrength != Settings.BendStrength ||
			wanted.TrailSeconds != Settings.TrailSeconds || wanted.CrownShade != Settings.CrownShade)
			for (auto &[key, individual] : Individuals) {
				individual.Distances = DistancesOf(
					wanted, individual.Layer, individual.Variant, individual.Mesh.Size, individual.Largest
				);
				PublishDistances(store, individual.Mesh, individual.Distances);
			}
		if (wanted.Wind != Settings.Wind && role == VegetationRole::Presented) {
			for (auto &[key, chunk] : Chunks)
				for (Planting *planting : {&chunk.Woody, &chunk.Cover})
					planting->Dressed = planting->Dressed && planting->Standing.empty();
			for (auto &[key, grove] : Groves)
				grove.Stale = GrovesStale = true;
		}
		Settings = wanted;
		Species = species;
		GroundSignature = groundSignature;

		auto next = std::make_shared<Generation>();
		std::vector<SpeciesRecipe> recipes;
		if (ground && ground->Smooth && ground->Smooth->Round != nullptr) {
			next->Cells = std::make_shared<const RoundCells>(ground->Smooth->Round);
			PlanetSpecies planetSpecies = PlanetSpeciesOf(store, wanted, next->Cells->Seeds());
			recipes = std::move(planetSpecies.Recipes);
			next->Biomes = std::move(planetSpecies.Biomes);
		} else {
			recipes = SpeciesOfLayer(store, wanted);
		}
		next->Settings = PlacementOf(wanted);
		next->Settings.Zero = zero;
		for (SpeciesRecipe &recipe : recipes)
			recipe = InSeason(std::move(recipe), next->Settings.Season);
		next->Ground = ground;
		next->WoodyDemands = DemandOf(recipes, next->Settings.Density, false);
		next->Demands = DemandOf(recipes, next->Settings.Density);
		std::vector<SpeciesRecipe> canopy;
		std::ranges::copy_if(recipes, std::back_inserter(canopy), [](const SpeciesRecipe &recipe) {
			return recipe.Layer == Stratum::Canopy;
		});
		next->CanopyDemands = DemandOf(canopy, next->Settings.Density, false);
		uint64_t grown = Combine(next->Settings.Seed, std::bit_cast<uint32_t>(next->Settings.Season));
		for (const SpeciesRecipe &recipe : recipes) {
			const uint64_t text = SpeciesSignature(recipe);
			grown = Combine(grown, text);
			// Seasons only change a tree through its leaves and flowers.
			uint64_t individual = Combine(next->Settings.Seed, text);
			individual =
				Combine(individual, std::bit_cast<uint32_t>(LeavesInSeason(recipe, next->Settings.Season)));
			individual = Combine(individual, BloomsInSeason(recipe, next->Settings.Season) ? 1 : 0);
			for (uint32_t variant = 0; variant < PLANT_VARIANTS; ++variant)
				next->Individuals.push_back(Combine(individual, variant));
		}
		for (const uint32_t biomes : next->Biomes)
			grown = Combine(grown, biomes);
		next->Rules = SignatureOf(next->Settings, Combine(grown, groundSignature), wanted.Mask);
		next->Signature = next->Rules;
		for (const double value : {zero.X, zero.Y, zero.Z})
			next->Signature = Combine(next->Signature, std::bit_cast<uint64_t>(value));
		if (Now != nullptr && Now->Signature == next->Signature) return true;
		next->Species = std::move(recipes);
		if (next->Cells != nullptr)
			next->Stands = Now != nullptr && Now->Rules == next->Rules && Now->Stands != nullptr
							   ? Now->Stands
							   : std::make_shared<RoundStands>();
		const std::shared_ptr<const Generation> before = std::exchange(Now, std::move(next));
		if (before == nullptr || (before->Cells == nullptr && Now->Cells == nullptr) ||
			(before->Cells != nullptr && Now->Cells != nullptr && before->Cells->SameAs(*Now->Cells))) {
			if (before != nullptr) CarryOver(*before);
			return true;
		}
		// The squares of the old ground name other places.
		Clear(store, pool);
		Growing.clear();
		RingSeen.clear();
		RingReach = 0.0f;
		Shared = {};
		Pruned = nullptr;
		Adrift = true;
		return false;
	}

	void LayerStream::TendWoods(VegetationRole role) {
		const bool far =
			Now->Cells != nullptr && role == VegetationRole::Presented && Settings.Density > 0.0f;
		const float from = far ? FarReachOf(Settings) : 0.0f;
		const PlantReach reach{Settings.GroundDistance, Settings.ViewDistance, from, Settings.CrownShade};
		const bool wanted = from > 0.0f;
		if (FarOffComing != nullptr) {
			const WoodsJob &job = *FarOffComing->Woods;
			const bool right = wanted && job.Rules == Now->Rules && job.Reach == reach;
			if (!right) FarOffComing->Scope.Cancel();
			FarOffComing->Scope.Poll();
			if (FarOffComing->Scope.Outstanding() == 0) {
				if (right && !job.Result.Failed()) {
					FarOff = job.Result.Take();
					FarOffRules = job.Rules;
					FarOffReach = job.Reach;
				}
				FarOffComing.reset();
			}
		}
		if (!wanted) FarOff.reset();
		if (!wanted || FarOffComing != nullptr ||
			(FarOff != nullptr && FarOffRules == Now->Rules && FarOffReach == reach))
			return;
		// For all planets at once, long before anybody comes to the next one.
		auto batch = std::make_unique<Batch>(parallel::TaskLane::Background, "vegetation.far");
		const std::atomic<bool> &cancelled = batch->Scope.CancelFlag();
		batch->Woods = {
			Now->Rules, reach, batch->Scope.Start("vegetation.far-woods", [now = Now, reach, &cancelled] {
				return MakeFarWoods(now->Species, now->Biomes, now->Settings, reach, cancelled);
			})
		};
		FarOffComing = std::move(batch);
	}

	// Keeps what stands on round ground when only the world's origin moved: plants there are told
	// from the body. Placing all of it again at each kilometre of a flight left none for the
	// ground ahead.
	void LayerStream::CarryOver(const Generation &before) {
		if (Now->Cells == nullptr || before.Rules != Now->Rules) return;
		for (auto &[key, chunk] : Chunks) {
			for (Planting *planting : {&chunk.Woody, &chunk.Cover})
				if (planting->From.get() == &before && planting->Placed) planting->From = Now;
			chunk.Carried |= chunk.Woody.From == Now;
		}
	}

	Vector3 LayerStream::FrameOf(ChunkKey key, int shift) const {
		const world::WorldPoint &zero = Now->Settings.Zero;
		if (Now->Cells != nullptr) return Now->Cells->FrameOf(key, shift, zero);
		return FieldFrameOf(key, CHUNK_EXTENT * static_cast<float>(int64_t{1} << shift), zero);
	}

	bool LayerStream::Reaches(const VegetationClearing &clearing, ChunkKey key, int shift) const {
		const world::WorldPoint &zero = Now->Settings.Zero;
		if (Now->Cells == nullptr) {
			const float extent = CHUNK_EXTENT * static_cast<float>(int64_t{1} << shift);
			return Touches(clearing, CornerOf(key, extent, zero), extent);
		}
		const RoundCells &cells = *Now->Cells;
		const world::WorldPoint place = PlaceOf(zero, clearing.Centre);
		const PlanetPlace at{place.X, place.Y, place.Z};
		const scene::RoundGround::Body &body = cells.Ground().Nearest(at);
		if (&body != &cells.BodyOf(key)) return false;
		PlanetPlace foot = cells.Ground().UpAt(at);
		for (double &axis : foot)
			axis *= body.Radius;
		// A sunken root may stand a little outside its square.
		const double least = clearing.Radius + cells.HalfDiagonal(key, shift) + 1.0;
		return SquaredBetween(foot, cells.MiddleOf(key, shift)) <= least * least;
	}

	void LayerStream::LookFrom(std::span<const Vector3> bodies, std::span<const Vector3> viewers) {
		Eyes.clear();
		BodyEyes.clear();
		if (Now->Cells == nullptr) return;
		const auto look = [&](std::span<const Vector3> from, std::vector<RoundEye> &out) {
			for (const Vector3 &one : from)
				out.push_back(Now->Cells->EyeAt(PlaceOf(Now->Settings.Zero, one)));
		};
		look(viewers, Eyes);
		if (bodies.data() == viewers.data() && bodies.size() == viewers.size())
			BodyEyes = Eyes;
		else
			look(bodies, BodyEyes);
		Walkers.assign(
			BodyEyes.begin() + static_cast<ptrdiff_t>(std::min(Cameras, BodyEyes.size())), BodyEyes.end()
		);
		AheadEyes.clear();
		look(Ahead, AheadEyes);
		ThroughEyes.clear();
		for (const scene::ViewThrough &view : Through)
			ThroughEyes.push_back(Now->Cells->EyeAt(PlaceOf(Now->Settings.Zero, view.Place)));
	}

	void
	LayerStream::AppendNear(const Vector3 &place, float reach, int shift, std::vector<ChunkKey> &out) const {
		const world::WorldPoint at = PlaceOf(Now->Settings.Zero, place);
		if (Now->Cells == nullptr)
			return SquaresWithin(at, reach, CHUNK_EXTENT * static_cast<float>(int64_t{1} << shift), out);
		// Who is high above the ground sees less of it from as near.
		const RoundEye eye = Now->Cells->EyeAt(at);
		if (!(eye.Over < reach)) return;
		const double across = std::sqrt(static_cast<double>(reach) * reach - eye.Over * eye.Over);
		Now->Cells->Within(eye.Body, eye.Foot, across, shift, out);
	}

	float LayerStream::AwayFrom(
		std::span<const RoundEye> eyes, ChunkKey key, int shift, const PlanetPlace &foot, const float *height
	) const {
		const double half = Now->Cells->HalfDiagonal(key, shift);
		double nearest = 1e18;
		for (const RoundEye &eye : eyes) {
			if (key.Face / static_cast<int32_t>(scene::PLANET_FACES) != eye.Body) continue;
			const double away = std::max(std::sqrt(SquaredBetween(eye.Foot, foot)) - half, 0.0);
			const double up = height != nullptr ? eye.Altitude - *height : eye.Over;
			nearest = std::min(nearest, away * away + up * up);
		}
		return static_cast<float>(std::sqrt(nearest));
	}

	void LayerStream::AppendThrough(float reach, int shift, std::vector<ChunkKey> &out) const {
		for (const scene::ViewThrough &view : Through)
			if (view.Gone < reach) AppendNear(view.Place, reach - view.Gone, shift, out);
	}

	float
	LayerStream::AwayThrough(ChunkKey key, int shift, const PlanetPlace &foot, const float *height) const {
		float nearest = NOWHERE;
		for (size_t index = 0; index < ThroughEyes.size(); ++index)
			nearest = std::min(
				nearest,
				Through[index].Gone + AwayFrom(std::span(&ThroughEyes[index], 1), key, shift, foot, height)
			);
		return nearest;
	}

	// Marks chunks whose sites a box reaches.
	void LayerStream::RecheckIn(const core::AABB &box) {
		const world::WorldPoint &zero = Now->Settings.Zero;
		float margin = 0.0f;
		for (const StratumDemand &demand : Now->Demands)
			margin = std::max(margin, demand.Margin);
		if (Now->Cells != nullptr) {
			// There digging takes the plants it reaches and no others.
			const VegetationClearing around{
				(box.Minimum + box.Maximum) * 0.5f, (box.Maximum - box.Minimum).Magnitude() * 0.5f + 8.0f
			};
			for (auto &[key, chunk] : Chunks)
				if (Reaches(around, key, 0)) chunk.Woody.Recheck = chunk.Cover.Recheck = Dirty = true;
			for (auto &[key, tile] : Tiles)
				if (Reaches(around, key, TILE_SHIFT)) tile.Recheck = RingDue = Dirty = true;
			return;
		}
		const PlacementArea area =
			PlacementArea{{box.Minimum.X, box.Minimum.Z}, {box.Maximum.X, box.Maximum.Z}}.Grown(margin);
		for (auto &[key, chunk] : Chunks) {
			const PlacementArea own = AreaOf(key, CHUNK_EXTENT, zero);
			if (own.Maximum.X < area.Minimum.X || own.Minimum.X > area.Maximum.X ||
				own.Maximum.Y < area.Minimum.Y || own.Minimum.Y > area.Maximum.Y)
				continue;
			chunk.Woody.Recheck = chunk.Cover.Recheck = true;
			Dirty = true;
		}
		for (auto &[key, tile] : Tiles) {
			const PlacementArea own = AreaOf(key, TILE_EXTENT, zero);
			if (own.Maximum.X < area.Minimum.X || own.Minimum.X > area.Maximum.X ||
				own.Maximum.Y < area.Minimum.Y || own.Minimum.Y > area.Maximum.Y)
				continue;
			tile.Recheck = RingDue = Dirty = true;
		}
	}

	void LayerStream::WatchPaint(ecs::Store &store) {
		if (!Settings.Mask.IsValid()) return;
		for (const core::AABB &box : Paint.Changes(store, Settings.Mask))
			RecheckIn(box);
	}

	// Looks again at the chunks where smooth ground was dug or heaped up.
	void LayerStream::WatchDigging(ecs::Store &store) {
		const bool smooth = Now->Ground && Now->Ground->Smooth;
		const auto before = std::exchange(
			Dug, smooth ? scene::TerrainSnapshotOf(store, scene::TerrainWait::Never).Volume : nullptr
		);
		if (before == Dug) return;
		// Ground that has just become smooth, or no longer is, is a new generation.
		if (before == nullptr || Dug == nullptr) return;
		const float voxel = Now->Ground->Smooth->VoxelSize;
		if (Now->Cells != nullptr) {
			std::array<double, 3> least{}, most{};
			if (!scene::ChangedTerrainBox(*before, *Dug, voxel, least, most)) return;
			const auto local = [&](const std::array<double, 3> &place) {
				const world::WorldPoint &from = Now->Settings.Zero;
				return Vector3{
					static_cast<float>(place[0] - from.X),
					static_cast<float>(place[1] - from.Y),
					static_cast<float>(place[2] - from.Z)
				};
			};
			RecheckIn({local(least), local(most)});
			return;
		}
		std::array<double, 2> low{};
		std::array<double, 2> high{};
		if (!scene::ChangedTerrainArea(*before, *Dug, voxel, low, high)) return;
		const world::WorldPoint &zero = Now->Settings.Zero;
		RecheckIn(
			{{static_cast<float>(low[0] - zero.X), 0.0f, static_cast<float>(low[1] - zero.Z)},
			 {static_cast<float>(high[0] - zero.X), 0.0f, static_cast<float>(high[1] - zero.Z)}}
		);
	}

	void LayerStream::WatchClearings(ecs::Store &store) {
		const VegetationClearings *held = store.Get<VegetationClearings>(Layer);
		static const VegetationClearings NONE;
		const VegetationClearings &now = held != nullptr ? *held : NONE;
		if (now.Spheres == Clearings.Spheres) {
			Met = true;
			return;
		}
		const auto mark = [&](const auto &from, const auto &other, VegetationEvent::Kind what) {
			for (const VegetationClearing &clearing : from) {
				if (std::ranges::find(other, clearing) != other.end()) continue;
				MarkCleared(clearing);
				// Those a layer was loaded or joined with are not news.
				if (Met) NoteEvent(store, {0, what, Layer, clearing.Centre, clearing.Radius});
			}
		};
		mark(Clearings.Spheres, now.Spheres, VegetationEvent::Kind::Restored);
		mark(now.Spheres, Clearings.Spheres, VegetationEvent::Kind::Cleared);
		Clearings = now;
		ClearedStale = Met = true;
		Dirty = true;
		// It is grown again once the hole is made, however quickly that is.
		Settled = false;
	}

	void LayerStream::MarkCleared(const VegetationClearing &clearing) {
		for (auto &[key, chunk] : Chunks) {
			if (!Reaches(clearing, key, 0)) continue;
			chunk.Rooted = false;
			for (Planting *planting : {&chunk.Woody, &chunk.Cover})
				if (!planting->Packed.empty()) planting->Dressed = false;
		}
		MarkGroves(clearing);
	}

	// How far a chunk is from who looks: through the air, or by the way through a mouth.
	float LayerStream::DistanceOf(ChunkKey key, const Chunk &chunk, std::span<const Vector3> viewers) const {
		const float *const height = chunk.HasHeight ? &chunk.Height : nullptr;
		if (Now->Cells != nullptr)
			return std::min(
				AwayFrom(Eyes, key, 0, *chunk.Foot, height), AwayThrough(key, 0, *chunk.Foot, height)
			);
		const core::Vector2 corner = CornerOf(key, CHUNK_EXTENT, Now->Settings.Zero);
		const auto to = [&](const Vector3 &place) {
			return DistanceTo(place, corner, CHUNK_EXTENT, height != nullptr ? *height : place.Y);
		};
		float nearest = NOWHERE;
		for (const Vector3 &viewer : viewers)
			nearest = std::min(nearest, to(viewer));
		for (const scene::ViewThrough &view : Through)
			nearest = std::min(nearest, view.Gone + to(view.Place));
		return nearest;
	}

	// How far a chunk is from whoever counts.
	void LayerStream::Measure(
		ChunkKey key, Chunk &chunk, std::span<const Vector3> bodies, std::span<const Vector3> viewers
	) const {
		if (Now->Cells != nullptr) {
			if (!chunk.Foot) chunk.Foot = Now->Cells->MiddleOf(key, 0);
			chunk.Across = std::min(AwayFrom(Eyes, key, 0, *chunk.Foot), AwayThrough(key, 0, *chunk.Foot));
			chunk.Distance = DistanceOf(key, chunk, viewers);
			chunk.Body = AwayFrom(BodyEyes, key, 0, *chunk.Foot);
			chunk.Walker = AwayFrom(Walkers, key, 0, *chunk.Foot);
			chunk.Soon = AwayFrom(AheadEyes, key, 0, *chunk.Foot);
			return;
		}
		const core::Vector2 corner = CornerOf(key, CHUNK_EXTENT, Now->Settings.Zero);
		float across = NOWHERE * NOWHERE, body = across;
		for (const Vector3 &viewer : viewers)
			across = std::min(across, FlatSquared(viewer, corner, CHUNK_EXTENT));
		if (bodies.data() == viewers.data() && bodies.size() == viewers.size())
			body = across;
		else
			for (const Vector3 &one : bodies)
				body = std::min(body, FlatSquared(one, corner, CHUNK_EXTENT));
		chunk.Across = std::sqrt(across);
		for (const scene::ViewThrough &view : Through)
			chunk.Across =
				std::min(chunk.Across, view.Gone + std::sqrt(FlatSquared(view.Place, corner, CHUNK_EXTENT)));
		chunk.Distance = DistanceOf(key, chunk, viewers);
		chunk.Body = chunk.Walker = std::sqrt(body);
	}

	LayerStream::ChunkPlace LayerStream::PlaceOfChunk(ChunkKey key, Chunk &chunk) {
		// Trunks first, whoever looks from closer by.
		const bool apart = chunk.Body > TRUNK_DISTANCE + KEEP;
		return {apart, apart ? std::min(chunk.Across, chunk.Body) : chunk.Body, key, &chunk};
	}

	bool LayerStream::Sooner(const ChunkPlace &a, const ChunkPlace &b) {
		if (a.Apart != b.Apart) return b.Apart;
		if (a.Near != b.Near) return a.Near < b.Near;
		return a.Key < b.Key;
	}

	// When the first trunks of a chunk stand whose work starts now.
	uint64_t LayerStream::RootsDue(uint64_t tick, float body) const {
		return std::max(tick + LeadOf(body), Opens);
	}

	// Has trunks that are on their way stand sooner for a body that came nearer meanwhile.
	void LayerStream::Hasten(Chunk &chunk, uint64_t tick) const {
		if (chunk.Woody.Job != 0 || chunk.Coming)
			chunk.RootAt = std::min(chunk.RootAt, RootsDue(tick, chunk.Body));
	}

	bool LayerStream::Outgrown(
		VegetationRole role, std::span<const Vector3> bodies, std::span<const Vector3> viewers
	) const {
		if (ReachedAs != role || ReachedBodies.size() != bodies.size() ||
			!Within(viewers, Reached, FAR_STEP) || !SameViews(Through, ReachedThrough, FAR_STEP))
			return true;
		// Where chunks end near the trunks a body needs, each step of it counts.
		const bool apart = bodies.data() != viewers.data() || bodies.size() != viewers.size();
		return (apart || Reach(role) < TRUNK_DISTANCE + KEEP + FAR_STEP + VIEWER_STEP) &&
			   !Within(bodies, ReachedBodies, VIEWER_STEP);
	}

	// Works out which chunks there should be and how far each is.
	void LayerStream::Survey(
		ecs::Store &store,
		VegetationRole role,
		std::span<const Vector3> bodies,
		std::span<const Vector3> viewers,
		std::span<const Vector3> ahead,
		std::span<const Vector3> farAhead
	) {
		ENGINE_PROFILE_CAT("vegetation.survey", core::ProfileCategory::Terrain);
		ENGINE_DELTA("vegetation.chunks.survey");
		Unsurveyed = false;
		Dirty = true;
		LookFrom(bodies, viewers);
		const uint64_t tick = store.Time().Tick;
		const float reach = Reach(role);
		// A player's own machine grows nothing past its view. In a world watched from outside
		// the trunks are a server's, however little of the wood is drawn.
		const bool apart = bodies.data() != viewers.data() || bodies.size() != viewers.size();
		const float trunks = apart ? TRUNK_DISTANCE : std::min(reach, TRUNK_DISTANCE);
		const bool grows = Settings.Density > 0.0f && !Now->Species.empty();
		// By key, so that one walk beside `Chunks` finds what came and what went.
		std::vector<ChunkKey> wanted;
		if (grows) {
			for (const Vector3 &viewer : viewers)
				AppendNear(viewer, reach, 0, wanted);
			AppendThrough(reach, 0, wanted);
			for (const Vector3 &place : ahead)
				AppendNear(place, reach, 0, wanted);
			if (apart)
				for (const Vector3 &body : bodies)
					AppendNear(body, trunks, 0, wanted);
			// One viewer's come in order on flat ground.
			if (Now->Cells != nullptr ||
				viewers.size() + Through.size() + ahead.size() + (apart ? bodies.size() : 0) > 1) {
				std::ranges::sort(wanted);
				wanted.erase(std::unique(wanted.begin(), wanted.end()), wanted.end());
			}
		}
		const bool full = wanted.size() >= MAXIMUM_LAYER_CHUNKS;
		if (wanted.size() > MAXIMUM_LAYER_CHUNKS) {
			std::vector<ChunkPlace> ranked;
			ranked.reserve(wanted.size());
			Chunk measured;
			for (const ChunkKey &key : wanted) {
				measured.Foot.reset();
				Measure(key, measured, bodies, viewers);
				ranked.push_back(PlaceOfChunk(key, measured));
			}
			std::ranges::sort(ranked, Sooner);
			wanted.clear();
			for (size_t index = 0; index < MAXIMUM_LAYER_CHUNKS; ++index)
				wanted.push_back(ranked[index].Key);
			std::ranges::sort(wanted);
		}
		Order.clear();
		Order.reserve(std::max(wanted.size(), Chunks.size()));
		auto chunk = Chunks.begin();
		const auto visit = [&](bool asked) {
			const ChunkKey key = chunk->first;
			Chunk &held = chunk->second;
			Measure(key, held, bodies, viewers);
			if (!asked && (!grows || full || (held.Across > reach + KEEP && held.Body > trunks + KEEP))) {
				Fell(key, held.Woody);
				Fell(key, held.Cover);
				Uproot(store, held);
				chunk = Chunks.erase(chunk);
				return;
			}
			Hasten(held, tick);
			Order.push_back(PlaceOfChunk(key, held));
			++chunk;
		};
		for (const ChunkKey &key : wanted) {
			while (chunk != Chunks.end() && chunk->first < key)
				visit(false);
			if (chunk == Chunks.end() || chunk->first != key) chunk = Chunks.try_emplace(chunk, key);
			visit(true);
		}
		while (chunk != Chunks.end())
			visit(false);
		std::ranges::sort(Order, Sooner);
		// Nothing past these can come to where a trunk or a blade of grass is wanted before a
		// viewer has gone `FAR_STEP`.
		const float close =
			std::max(TRUNK_DISTANCE, Settings.GroundDistance + Lead) + KEEP + FAR_STEP + 2.0f * VIEWER_STEP;
		Close = static_cast<size_t>(
			std::ranges::partition_point(
				Order, [close](const ChunkPlace &place) { return !place.Apart || place.Near <= close; }
			) -
			Order.begin()
		);
		Seen.assign(viewers.begin(), viewers.end());
		Reached = Seen;
		ReachedThrough = Through;
		ReachedBodies.assign(bodies.begin(), bodies.end());
		ReachedAs = role;
		SurveyRing(role, viewers, farAhead);
	}

	// Measures the chunks near the viewers again, where a step decides about trunks and ground
	// cover. No other can come or go before the next whole survey.
	void LayerStream::SurveyNear(
		uint64_t tick, VegetationRole role, std::span<const Vector3> bodies, std::span<const Vector3> viewers
	) {
		ENGINE_PROFILE_CAT("vegetation.survey-near", core::ProfileCategory::Terrain);
		ENGINE_DELTA("vegetation.chunks.near.survey");
		LookFrom(bodies, viewers);
		const std::span<ChunkPlace> near = std::span(Order).first(Close);
		for (ChunkPlace &place : near) {
			Chunk &chunk = *place.Held;
			Measure(place.Key, chunk, bodies, viewers);
			Hasten(chunk, tick);
			place = PlaceOfChunk(place.Key, chunk);
			Dirty |= SolidWanted(chunk) != chunk.Solid ||
					 CoverWanted(chunk, role) != (chunk.Cover.From != nullptr);
		}
		std::ranges::sort(near, Sooner);
		Seen.assign(viewers.begin(), viewers.end());
	}

	bool LayerStream::CoverWanted(const Chunk &chunk, VegetationRole role) const {
		if (role == VegetationRole::Colliders || Settings.GroundDistance <= 0.0f) return false;
		const bool begun = chunk.Cover.From != nullptr || chunk.Cover.Job != 0;
		return std::min(chunk.Distance, chunk.Soon) <= Settings.GroundDistance + (begun ? KEEP : 0.0f);
	}

	bool LayerStream::Walked(const Chunk &chunk) {
		return chunk.Walker <= TRUNK_DISTANCE + KEEP;
	}

	bool LayerStream::SolidWanted(const Chunk &chunk) const {
		return Settings.Collide && chunk.Body <= TRUNK_DISTANCE + (chunk.Solid ? KEEP : 0.0f);
	}

	bool LayerStream::Overdue(const Batch &batch, uint64_t tick) const {
		return std::ranges::any_of(batch.Places, [&](const PlaceJob &job) {
			if (job.Cover) return false;
			const auto chunk = Chunks.find(job.Key);
			return chunk != Chunks.end() && chunk->second.Woody.Job == job.Serial &&
				   chunk->second.RootAt <= tick && SolidWanted(chunk->second) && Walked(chunk->second);
		});
	}

	// Starts what is missing, nearest first, and takes down what is not wanted.
	void LayerStream::Work(
		ecs::Store &store, FieldPool &pool, VegetationRole role, const VegetationBudget &budget
	) {
		ENGINE_PROFILE_CAT("vegetation.work", core::ProfileCategory::Terrain);
		ENGINE_DELTA("vegetation.chunks.work");
		const uint64_t tick = store.Time().Tick;
		// Woody plants by the tick their trunks are due, so none is waited for along with
		// another that has time. Those no body is near share the last.
		constexpr uint64_t LOOKED_AT = std::numeric_limits<uint64_t>::max();
		std::map<uint64_t, std::unique_ptr<Batch>> timed;
		const auto batchFor = [&](const Chunk &chunk) {
			const bool near = Walked(chunk);
			std::unique_ptr<Batch> &batch = timed[near ? chunk.RootAt : LOOKED_AT];
			if (batch == nullptr)
				batch = std::make_unique<Batch>(
					near ? parallel::TaskLane::Frame : parallel::TaskLane::Background
				);
			return batch.get();
		};
		// Apart from the woody plants, whose hundreds of chunks it would else come after.
		auto loose = std::make_unique<Batch>(parallel::TaskLane::Background, "vegetation.cover");
		// Woody plants are started whatever else is in flight, because how much is
		// depends on the machine.
		size_t chunks = budget.Chunks;
		size_t rooted = budget.Chunks * 2;
		const bool open = Loose.size() < MAXIMUM_LOOSE;
		size_t covers = open ? budget.Chunks : 0;
		size_t individuals = budget.Individuals > Growing.size() ? budget.Individuals - Growing.size() : 0;
		// Cover is thousands of plants a chunk to copy, and woods are tens.
		size_t plants = budget.Plants;
		std::shared_ptr<const PaintHeld> paint;
		bool rootsComing = false;
		Waiting = 0;
		for (const ChunkPlace &place : Order) {
			const ChunkKey key = place.Key;
			Chunk &chunk = *place.Held;
			const bool covered = CoverWanted(chunk, role);
			bool waits = chunk.Woody.Job != 0 || chunk.Cover.Job != 0;
			// Who may run into a trunk has it to the bit, however far this machine has travelled.
			if (chunk.Carried && Walked(chunk)) {
				chunk.Woody.Recheck = chunk.Woody.Afresh = true;
				chunk.Carried = false;
			}
			const bool woodyStale = chunk.Woody.Job == 0 && (chunk.Woody.From != Now || chunk.Woody.Recheck);
			const bool coverStale =
				covered && chunk.Cover.Job == 0 && (chunk.Cover.From != Now || chunk.Cover.Recheck);
			// How early the last work was done must not say when the next begins.
			const bool startWoody = woodyStale && chunks > 0 && tick >= chunk.RootAt;
			const bool startCover = coverStale && covers > 0;
			if (startWoody || startCover) {
				HoldPaint(store, paint);
				if (OnPaint(*paint, AreaOf(key, CHUNK_EXTENT, Now->Settings.Zero))) {
					chunks -= startWoody ? 1 : 0;
					covers -= startCover ? 1 : 0;
					waits = true;
					// An edit of trunks that stand shows as soon as a machine can be sure to have it.
					if (startWoody)
						chunk.RootAt = chunk.Woody.Placed ? tick + PUBLISH_TICKS : RootsDue(tick, chunk.Body);
					StartPlacing(
						key,
						chunk,
						role,
						paint,
						startWoody ? batchFor(chunk) : nullptr,
						startCover ? loose.get() : nullptr
					);
				} else {
					if (startWoody) LeaveBare(chunk, chunk.Woody);
					if (startCover) LeaveBare(chunk, chunk.Cover);
				}
			}
			waits |= (woodyStale && !startWoody) || (coverStale && !startCover);
			// Ground cover a viewer has left behind, and that nobody will see any more.
			if (!covered && (chunk.Cover.Job != 0 || chunk.Cover.From != nullptr)) {
				Fell(key, chunk.Cover);
				chunk.Cover = {};
			}

			const bool solid = SolidWanted(chunk);
			if (chunk.Coming && tick >= chunk.RootAt) {
				chunk.Roots = std::move(*chunk.Coming);
				chunk.Coming.reset();
				chunk.Rooted = false;
			}
			rootsComing |= chunk.Coming.has_value();
			waits |= solid && chunk.Coming.has_value();
			if (!chunk.Rooted || solid != chunk.Solid) {
				// Costs nothing, and must not cost a chunk its turn whose trunks a body is near.
				const bool bare = chunk.Trunks.empty() && (!solid || chunk.Roots.Plants.empty());
				if (rooted > 0 || bare) {
					rooted -= bare ? 0 : 1;
					Root(store, chunk, solid);
				} else {
					waits = true;
				}
			}
			for (Planting *planting : {&chunk.Woody, &chunk.Cover}) {
				if (planting->Dressed) continue;
				if (plants > 0 && Dress(*loose, key, *planting, individuals))
					plants -= std::min(plants, planting->Count);
				waits |= !planting->Dressed;
			}
			if (waits) ++Waiting;
		}
		WorkRing(store, paint, *loose, individuals, plants);
		Waiting += RingWaiting;
		for (auto &[due, batch] : timed)
			Timed.push_back(std::move(batch));
		if (!loose->Empty()) Loose.push_back(std::move(loose));
		if (Waiting == 0 && !Settled && !(Chunks.empty() && Tiles.empty()))
			NoteEvent(store, {0, VegetationEvent::Kind::Grown, Layer, {}, 0.0f});
		Settled = Waiting == 0;
		if (Settled) Shared = {};
		DropUnused(store, pool, budget.IdleBytes);
		Pending = Waiting > 0 || rootsComing || !Timed.empty() || !Loose.empty() || !Ring.empty();
	}

	void LayerStream::HoldPaint(ecs::Store &store, std::shared_ptr<const PaintHeld> &held) {
		if (held != nullptr) return;
		held = std::make_shared<const PaintHeld>(
			Now->Ground.has_value() ? PaintHeld{}
									: PaintHeld{PaintedGround(store, Settings.Mask), Paint.FindMoving(store)}
		);
	}

	// Whether any ground of the layer may lie in a place. A layer often reaches far past
	// what is painted, and chunks there cost no work and hold up none that grow something.
	bool LayerStream::OnPaint(const PaintHeld &paint, const PlacementArea &area) {
		if (paint.Ground == nullptr) return true;
		return scene::ScatterReaches(
			*paint.Ground, {{area.Minimum.X, -1e9f, area.Minimum.Y}, {area.Maximum.X, 1e9f, area.Maximum.Y}}
		);
	}

	void LayerStream::LeaveBare(Chunk &chunk, Planting &planting) const {
		const bool cover = &planting == &chunk.Cover;
		PlacedPlants nothing;
		nothing.Sites = HashSites({}, cover);
		planting.Recheck = false;
		if (planting.From == Now && planting.Placed && planting.Sites == nothing.Sites) return;
		Settle(chunk, planting, Now, std::move(nothing));
	}

	const std::shared_ptr<SharedSites> &LayerStream::SitesFor(const std::shared_ptr<const PaintHeld> &paint) {
		// Paint that did not change is held as the same object.
		const bool same = Shared.Sites != nullptr && Shared.From == Now && Shared.Volume == Dug &&
						  Shared.Paint->Ground == paint->Ground && Shared.Paint->Moving == paint->Moving;
		if (!same) Shared = {Now, paint, Dug, std::make_shared<SharedSites>(Now->Settings.Zero)};
		return Shared.Sites;
	}

	// Starts placing a chunk's woody plants, its cover or both, each into its own
	// batch. Null leaves that part alone.
	void LayerStream::StartPlacing(
		ChunkKey key,
		Chunk &chunk,
		VegetationRole role,
		const std::shared_ptr<const PaintHeld> &paint,
		Batch *woody,
		Batch *cover
	) {
		const PlacementArea area = AreaOf(key, CHUNK_EXTENT, Now->Settings.Zero);
		const Vector3 frame = FrameOf(RegionOf(key), REGION_SHIFT);
		const bool draws = role == VegetationRole::Presented;
		const std::shared_ptr<const Generation> from = Now;
		const std::shared_ptr<SharedSites> shared = SitesFor(paint);
		const auto start = [&](Planting &planting, Batch &batch, bool covers) {
			const auto &demands = covers ? from->Demands : from->WoodyDemands;
			// A stroke marks more than it touches: the same sites under the same
			// rules grow the same plants.
			std::optional<uint64_t> known;
			if (planting.From == Now && planting.Placed && !planting.Afresh) known = planting.Sites;
			planting.Recheck = planting.Afresh = false;
			std::optional<GeneratedGround> ground = from->Ground;
			if (ground && ground->Smooth) ground->Smooth->Volume = Dug;
			planting.Job = ++Serials;
			planting.Wanted = std::make_shared<const uint64_t>(planting.Job);
			const std::atomic<bool> &cancelled = batch.Scope.CancelFlag();
			batch.Places.push_back(
				{key,
				 planting.Job,
				 from,
				 covers,
				 batch.Scope.Start(
					 "vegetation.place",
					 [from,
					  key,
					  area,
					  frame,
					  paint,
					  ground,
					  shared,
					  covers,
					  draws,
					  known,
					  &demands,
					  &cancelled,
					  wanted = std::weak_ptr(planting.Wanted)]() -> PlacedPlants {
						 if (wanted.expired()) return {};
						 if (from->Cells != nullptr)
							 return PlaceSquare(
								 *from,
								 *ground,
								 demands,
								 key,
								 0,
								 frame,
								 covers,
								 draws,
								 false,
								 cancelled,
								 known
							 );
						 const uint64_t seed = from->Settings.Seed;
						 const GatheredSites sites =
							 paint->Ground != nullptr
								 ? GatherPainted(
									   *paint->Ground,
									   area,
									   demands,
									   seed,
									   covers,
									   paint->Moving,
									   shared.get()
								   )
								 : GatherGenerated(
									   *ground, from->Settings.Zero, area, demands, seed, covers, shared.get()
								   );
						 return PlaceArea(*from, area, frame, sites, covers, draws, cancelled, known);
					 }
				 )}
			);
		};
		if (woody != nullptr) start(chunk.Woody, *woody, false);
		if (cover != nullptr) start(chunk.Cover, *cover, true);
	}

	// Starts the individuals some plants still need.
	//
	// @param individuals How many may still be started this tick.
	// @param canopy      Whether the canopy trees among them count.
	// @return Whether all of them are grown.
	bool LayerStream::Raise(
		Batch &batch,
		const std::shared_ptr<const Generation> &from,
		std::span<const PackedPlants> plants,
		size_t &individuals,
		bool canopy
	) {
		bool ready = true;
		for (const PackedPlants &packed : plants) {
			const SpeciesRecipe &recipe = from->SpeciesAt(packed);
			if (!canopy && recipe.Layer == Stratum::Canopy) continue;
			const uint64_t name = from->Individuals[packed.Slot];
			if (Individuals.contains(name)) continue;
			ready = false;
			if (Growing.contains(name)) continue;
			if (individuals == 0) break;
			--individuals;
			Growing.insert(name);
			const auto variant = static_cast<uint8_t>(packed.Slot % PLANT_VARIANTS);
			batch.Individuals.push_back(
				{name,
				 variant,
				 recipe.Layer,
				 1.0f + recipe.SizeVariation,
				 batch.Scope.Start("vegetation.grow", [from, &recipe, variant, name] {
					 const auto start = std::chrono::steady_clock::now();
					 GrownIndividual out;
					 out.Meshes = GrowOnce(name, [&] {
						 const GrowthRequest request =
							 VariantRequest(recipe, from->Settings.Seed, variant, from->Settings.Season);
						 return FoliageMeshesOf(recipe, GrowPlant(recipe, request));
					 });
					 out.Milliseconds = MillisecondsSince(start);
					 return out;
				 })}
			);
		}
		return ready;
	}

	// Puts what was placed of a chunk into batches, all at once and only when every
	// individual among them is grown, so an edit swaps one wood for the next.
	//
	// @param individuals How many may still be started this tick.
	// @return Whether it did.
	bool LayerStream::Dress(Batch &batch, ChunkKey key, Planting &planting, size_t &individuals) {
		const std::shared_ptr<const Generation> &from = planting.From;
		const bool canopy = !Shown(key);
		if (!Raise(batch, from, planting.Packed, individuals, canopy)) return false;
		const Vector3 frame = FrameOf(RegionOf(key), REGION_SHIFT);
		std::vector<VegetationClearing> cleared;
		for (const VegetationClearing &clearing : Clearings.Spheres)
			if (Reaches(clearing, key, 0)) cleared.push_back({clearing.Centre - frame, clearing.Radius});
		std::vector<StandingBatch> next;
		std::vector<scene::FoliageBatch> batches;
		for (const PackedPlants &packed : planting.Packed) {
			if (!canopy && from->SpeciesAt(packed).Layer == Stratum::Canopy) continue;
			const uint64_t name = from->Individuals[packed.Slot];
			Individual &individual = Individuals.at(name);
			AppendBatches(individual.Mesh.Name, packed.Plants, cleared, Settings.Wind, batches);
			for (scene::FoliageBatch &made : batches)
				next.push_back({name, std::move(made)});
			individual.Uses += batches.size();
			batches.clear();
		}
		Fell(key, planting);
		planting.Standing = std::move(next);
		if (!planting.Standing.empty()) Regions[RegionOf(key)].Stale = RegionsStale = true;
		if (std::exchange(planting.Stood, true))
			if (const auto region = Regions.find(RegionOf(key)); region != Regions.end())
				region->second.Edited = true;
		planting.Dressed = true;
		return true;
	}

	// Stands the colliders of a chunk's trunks, or takes them down.
	void LayerStream::Root(ecs::Store &store, Chunk &chunk, bool solid) {
		Uproot(store, chunk);
		chunk.Solid = solid;
		chunk.Rooted = true;
		if (!solid) return;
		for (const PlantInstance &plant : chunk.Roots.Plants) {
			if (IsCleared(Clearings, plant.Position)) continue;
			const SpeciesRecipe &recipe = chunk.Roots.From->Species[plant.Species];
			const PlacementSettings &settings = chunk.Roots.From->Settings;
			const GrowthRequest request =
				VariantRequest(recipe, settings.Seed, plant.Variant, settings.Season);
			for (const Trunk &trunk : TrunksOf(recipe, request, plant.Scale))
				if (const ecs::Entity part = PublishTrunk(store, Layer, plant, trunk);
					part != ecs::NULL_ENTITY)
					chunk.Trunks.push_back(part);
		}
	}

	// Whether a region that changed waits for others. Never while a wood is first grown or
	// moves over to new rules, because a field must not outlive its individuals.
	//
	// @param across How far it is from the nearest viewer.
	bool LayerStream::Holds(uint64_t tick, float across, const Region *region) const {
		return Pruned == Now && across > HOLD_BEYOND && (region == nullptr || !region->Edited) &&
			   (!RegionsHeld || tick < HeldUntil);
	}

	// Gives the fields of regions that changed what their chunks stand, nearest
	// first, for when the world has fewer left than there are regions.
	void LayerStream::FillRegions(ecs::Store &store, FieldPool &pool, size_t room) {
		RegionsStale = Short = false;
		const uint64_t tick = store.Time().Tick;
		bool held = false;
		ENGINE_PROFILE_CAT("vegetation.fields", core::ProfileCategory::Terrain);
		ENGINE_DELTA("vegetation.fields.build");
		const auto due = [&](const Region &region) {
			return region.Stale || (region.Refused && pool.Fields < room);
		};
		// Those nothing stands in any more give theirs back.
		std::erase_if(Regions, [&](auto &entry) {
			const ChunkKey low{
				entry.first.X * REGION_CHUNKS, entry.first.Z * REGION_CHUNKS, entry.first.Face
			};
			for (int64_t z = 0; z < REGION_CHUNKS; ++z)
				for (int64_t x = 0; x < REGION_CHUNKS; ++x)
					if (Chunks.contains({low.X + x, low.Z + z, low.Face})) return false;
			// Out of reach of every viewer. Another region may need its field sooner.
			if (entry.second.Field != ecs::NULL_ENTITY && pool.Fields < room &&
				Holds(tick, Reach(VegetationRole::Presented), nullptr)) {
				held = true;
				return false;
			}
			ReleaseField(store, pool, entry.second.Field);
			return true;
		});
		for (const ChunkPlace &place : Order)
			if (const auto region = Regions.find(RegionOf(place.Key));
				region != Regions.end() && due(region->second)) {
				// Its nearest chunk comes first in the order.
				if (region->second.Stale && Holds(tick, place.Held->Across, &region->second)) {
					held = true;
					continue;
				}
				FillRegion(store, pool, room, region->first, region->second);
			}
		Short = std::ranges::any_of(Regions, [](const auto &entry) { return entry.second.Refused; });
		if (held && !RegionsHeld) HeldUntil = tick + HOLD_TICKS;
		RegionsHeld = held;
	}

	void
	LayerStream::FillRegion(ecs::Store &store, FieldPool &pool, size_t room, ChunkKey key, Region &region) {
		std::vector<scene::FoliageBatch> batches;
		// A wood has a few of each individual in a chunk, so its chunks share
		// batches. Ground cover fills them alone and stays apart, so a chunk that
		// changes sends only its own again.
		std::map<uint64_t, std::vector<scene::FoliageInstance>> woody;
		std::vector<Planting *> held;
		std::vector<const Planting *> covers;
		for (int64_t z = 0; z < REGION_CHUNKS; ++z)
			for (int64_t x = 0; x < REGION_CHUNKS; ++x) {
				const auto chunk =
					Chunks.find({key.X * REGION_CHUNKS + x, key.Z * REGION_CHUNKS + z, key.Face});
				if (chunk == Chunks.end()) continue;
				covers.push_back(&chunk->second.Cover);
				held.insert(held.end(), {&chunk->second.Woody, &chunk->second.Cover});
				for (const StandingBatch &standing : chunk->second.Woody.Standing) {
					std::vector<scene::FoliageInstance> &plants = woody[standing.Individual];
					plants.insert(
						plants.end(), standing.Plants.Instances->begin(), standing.Plants.Instances->end()
					);
				}
			}
		for (const auto &[name, plants] : woody)
			AppendBatches(Individuals.at(name).Mesh.Name, plants, {}, Settings.Wind, batches);
		for (const Planting *cover : covers)
			for (const StandingBatch &standing : cover->Standing)
				batches.push_back(standing.Plants);
		PublishRegion(store, pool, room, FrameOf(key, REGION_SHIFT), std::move(batches), region);
		for (Planting *planting : held) {
			if (region.Refused || planting->Standing.empty())
				planting->DrawnAt = 0;
			else if (planting->DrawnAt == 0)
				planting->DrawnAt = std::max<uint64_t>(store.Time().Tick, 1);
		}
	}

	// Stands what a region holds as one field, and counts it.
	void LayerStream::PublishRegion(
		ecs::Store &store,
		FieldPool &pool,
		size_t room,
		const Vector3 &frame,
		std::vector<scene::FoliageBatch> batches,
		Region &region
	) {
		region.Undrawn = FitField(batches);
		region.Batches = batches.size();
		region.Plants = 0;
		for (const scene::FoliageBatch &batch : batches)
			region.Plants += batch.Count();
		region.Refused = !PublishField(store, pool, Layer, frame, std::move(batches), room, region.Field);
		if (region.Refused) {
			region.Undrawn += region.Plants;
			region.Plants = region.Batches = 0;
		}
		region.Stale = region.Edited = false;
	}

	// Publishes finished work.
	//
	// What is seen of a chunk comes when it is done. Its trunks are kept until they are due,
	// and only when they are and a body is near is the work waited for, so the tick a body
	// can stand against a tree does not depend on the machine.
	void LayerStream::Publish(ecs::Store &store, FieldPool &pool) {
		PublishRing();
		if (Timed.empty() && Loose.empty()) return;
		const uint64_t tick = store.Time().Tick;
		const auto late = [&](const std::unique_ptr<Batch> &batch) {
			return batch->Scope.Outstanding() > 0 && Overdue(*batch, tick);
		};
		if (std::ranges::any_of(Timed, late)) {
			ENGINE_PROFILE_CAT("vegetation.wait", core::ProfileCategory::Terrain);
			ENGINE_DELTA("vegetation.chunks.wait");
			for (const std::unique_ptr<Batch> &batch : Timed)
				if (late(batch)) batch->Scope.Join();
		}
		ENGINE_PROFILE_CAT("vegetation.publish", core::ProfileCategory::Terrain);
		// Without workers a poll does a share of the work, and one a tick is enough.
		bool polled = false;
		for (Batches *batches : {&Timed, &Loose})
			std::erase_if(*batches, [&](const std::unique_ptr<Batch> &batch) {
				if (polled && batch->Scope.Outstanding() > 0) return false;
				batch->Scope.Poll();
				if (batch->Scope.Outstanding() > 0) {
					polled = true;
					return false;
				}
				PublishBatch(store, pool, *batch);
				return true;
			});
	}

	void LayerStream::PublishBatch(ecs::Store &store, FieldPool &pool, Batch &batch) {
		ENGINE_DELTA("vegetation.chunks.publish");
		Dirty = true;
		for (PlaceJob &job : batch.Places)
			PublishPlaced(job);
		for (IndividualJob &job : batch.Individuals)
			PublishGrown(store, pool, job);
	}

	void LayerStream::PublishGrown(ecs::Store &store, FieldPool &pool, IndividualJob &job) {
		Growing.erase(job.Key);
		if (job.Result.Failed()) return;
		GrownIndividual grown = job.Result.Take();
		Raising.Add(grown.Milliseconds);
		Individual individual;
		individual.Grown = std::move(grown.Meshes);
		individual.Variant = job.Variant;
		individual.Layer = job.Layer;
		individual.Largest = job.Largest;
		if (!PublishIndividual(store, pool, Layer, job.Key, *individual.Grown, individual.Mesh)) return;
		individual.Distances =
			DistancesOf(Settings, job.Layer, job.Variant, individual.Mesh.Size, job.Largest);
		PublishDistances(store, individual.Mesh, individual.Distances);
		Individuals.emplace(job.Key, std::move(individual));
	}

	void LayerStream::PublishPlaced(PlaceJob &job) {
		const auto found = Chunks.find(job.Key);
		if (found == Chunks.end()) return;
		Chunk &chunk = found->second;
		Planting &planting = job.Cover ? chunk.Cover : chunk.Woody;
		// The chunk may have gone and come back since.
		if (planting.Job != job.Serial) return;
		planting.Job = 0;
		if (job.Result.Failed()) return;
		PlacedPlants placed = job.Result.Take();
		if (placed.Same) return;
		Placing.Add(placed.Milliseconds);
		const bool grows = placed.Count > 0;
		Settle(chunk, planting, job.From, std::move(placed));
		if (!grows) return;
		// Now that its height is known. Nothing else a survey finds goes by that.
		if (Now->Cells == nullptr || chunk.Foot) chunk.Distance = DistanceOf(job.Key, chunk, Seen);
	}

	// Takes over what was placed of a chunk.
	void LayerStream::Settle(
		Chunk &chunk, Planting &planting, const std::shared_ptr<const Generation> &from, PlacedPlants placed
	) {
		planting.From = from;
		planting.Sites = placed.Sites;
		planting.Count = placed.Count;
		planting.Packed = std::move(placed.Packed);
		planting.Placed = true;
		// The old plants stand until the new ones are dressed.
		planting.Dressed = planting.Packed.empty() && planting.Standing.empty();
		if (&planting == &chunk.Woody) chunk.Coming = Stems{from, std::move(placed.Woody)};
		if (placed.Count > 0) {
			chunk.Height = placed.Height;
			chunk.HasHeight = true;
		}
	}

	// Takes a planting's batches out of its region.
	void LayerStream::Fell(ChunkKey key, Planting &planting) {
		if (planting.Standing.empty()) return;
		for (const StandingBatch &standing : planting.Standing)
			--Individuals.at(standing.Individual).Uses;
		planting.Standing.clear();
		Regions[RegionOf(key)].Stale = RegionsStale = true;
	}

	void LayerStream::Uproot(ecs::Store &store, Chunk &chunk) {
		for (const ecs::Entity trunk : chunk.Trunks)
			if (store.Alive(trunk)) store.DestroyInstance(trunk);
		chunk.Trunks.clear();
	}

	// Lets go of individuals an edit left without a plant, and on a planet of those left behind.
	//
	// @param idleBytes `VegetationBudget::IdleBytes`.
	void LayerStream::DropUnused(ecs::Store &store, FieldPool &pool, size_t idleBytes) {
		if (Now->Cells != nullptr) {
			const uint64_t tick = store.Time().Tick;
			size_t idle = 0;
			IdleUntil = NEVER;
			std::erase_if(Individuals, [&](auto &entry) {
				Individual &individual = entry.second;
				if (individual.Uses > 0) {
					individual.Idle = 0;
					individual.Stood = true;
				} else if (individual.Idle == 0)
					individual.Idle = tick;
				if (individual.Idle == 0) return false;
				if (tick < individual.Idle + IDLE_TICKS) {
					IdleUntil = std::min(IdleUntil, individual.Idle + IDLE_TICKS);
					if (individual.Stood) idle += individual.Mesh.Bytes;
					return false;
				}
				ReleaseIndividual(store, pool, individual.Mesh);
				return true;
			});
			while (idle > idleBytes) {
				auto oldest = Individuals.end();
				for (auto at = Individuals.begin(); at != Individuals.end(); ++at)
					if (at->second.Idle != 0 && at->second.Stood &&
						(oldest == Individuals.end() || at->second.Idle < oldest->second.Idle))
						oldest = at;
				if (oldest == Individuals.end()) break;
				idle -= oldest->second.Mesh.Bytes;
				ReleaseIndividual(store, pool, oldest->second.Mesh);
				Individuals.erase(oldest);
			}
		}
		// Not before the last chunk has moved over.
		if (Pruned == Now || Waiting > 0) return;
		const std::set<uint64_t> grown(Now->Individuals.begin(), Now->Individuals.end());
		std::erase_if(Individuals, [&](auto &entry) {
			if (entry.second.Uses > 0 || grown.contains(entry.first)) return false;
			ReleaseIndividual(store, pool, entry.second.Mesh);
			return true;
		});
		Pruned = Now;
	}
}
