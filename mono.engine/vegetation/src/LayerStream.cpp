#include "LayerStream.hpp"

#include "GrownPlants.hpp"
#include "Seeds.hpp"
#include "StreamState.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <iterator>
#include <tuple>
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

		double MillisecondsSince(std::chrono::steady_clock::time_point start) {
			return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
				.count();
		}

		// Wood that comes into reach or leaves it this far away waits, so that all of it
		// changes together: each change makes the renderer draw its wide shadow maps again.
		constexpr float HOLD_BEYOND = 96.0f;
		constexpr uint64_t HOLD_TICKS = 120;

		constexpr int REGION_SHIFT = 1;
		static_assert(REGION_CHUNKS == int64_t{1} << REGION_SHIFT);
		ChunkKey RegionOf(ChunkKey key) {
			return Within(key, REGION_SHIFT);
		}
		Vector3 RegionFrame(ChunkKey region, const world::WorldPoint &zero) {
			return FieldFrameOf(region, CHUNK_EXTENT * REGION_CHUNKS, zero);
		}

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

	void LayerStream::Step(
		ecs::Store &store,
		FieldPool &pool,
		VegetationRole role,
		const VegetationBudget &budget,
		std::span<const Vector3> bodies,
		std::span<const Vector3> viewers,
		bool moved,
		uint64_t species
	) {
		Refit(store, role, *store.Get<VegetationLayer>(Layer), species);
		WatchPaint(store);
		WatchDigging(store);
		WatchClearings(store);
		// Before publishing, which waits for the chunks this finds solid.
		if (moved || Unsurveyed) Survey(store, role, bodies, viewers);
		Publish(store, pool);
		if (Dirty || Pending) {
			Dirty = false;
			Work(store, pool, role, budget);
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
	}

	bool LayerStream::TakeAdrift() {
		return std::exchange(Adrift, false);
	}

	void LayerStream::Refresh() {
		for (auto &[key, chunk] : Chunks)
			for (Planting *planting : {&chunk.Woody, &chunk.Cover}) {
				planting->Recheck = true;
				planting->Sites = 0;
			}
		for (auto &[key, tile] : Tiles)
			tile.Recheck = true;
		RingDue = true;
		Dirty = true;
	}

	void LayerStream::Shift(const Vector3 &delta) {
		for (auto &[key, chunk] : Chunks) {
			chunk.Woody.Working = chunk.Cover.Working = false;
			// What is packed is in its region's frame, which the scene moves.
			for (PlantInstance &plant : chunk.Woody.Woody)
				plant.Position = plant.Position + delta;
			chunk.Height += delta.Y;
		}
		for (VegetationClearing &clearing : Clearings.Spheres)
			clearing.Centre = clearing.Centre + delta;
		Paint.Shift(delta);
		for (Vector3 &viewer : RingSeen)
			viewer = viewer + delta;
		// What is in work was asked for in the old coordinates.
		for (const Batches *batches : {&Timed, &Loose})
			for (const std::unique_ptr<Batch> &batch : *batches)
				batch->Scope.Cancel();
		Adrift = true;
		Growing.clear();
		Dirty = Unsurveyed = true;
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
			stats.PlantBytes += chunk.Woody.Woody.capacity() * sizeof(PlantInstance);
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
	void LayerStream::Refit(
		ecs::Store &store, VegetationRole role, const VegetationLayer &wanted, uint64_t species
	) {
		// A row with something that is no number never equals itself, and would be an
		// edit every tick.
		if (!(wanted == wanted)) {
			VegetationLayer held = wanted;
			ClampLayer(held);
			return Refit(store, role, held, species);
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
		if (!edited && !shifted && species == Species && groundSignature == GroundSignature) return;
		Dirty = Unsurveyed = true;
		if (wanted.Mask != Settings.Mask) Paint = {};
		RingDue = true;
		if (wanted.ViewDistance != Settings.ViewDistance || FarReachOf(wanted) != FarReachOf(Settings) ||
			wanted.GroundDistance != Settings.GroundDistance || wanted.DetailScale != Settings.DetailScale ||
			wanted.Bend != Settings.Bend || wanted.BendStrength != Settings.BendStrength ||
			wanted.CrownShade != Settings.CrownShade)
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

		std::vector<SpeciesRecipe> recipes = SpeciesOfLayer(store, wanted);
		auto next = std::make_shared<Generation>();
		next->Settings = PlacementOf(wanted);
		next->Settings.Zero = zero;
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
		next->Rules = SignatureOf(next->Settings, Combine(grown, groundSignature), wanted.Mask);
		next->Signature = next->Rules;
		for (const double value : {zero.X, zero.Y, zero.Z})
			next->Signature = Combine(next->Signature, std::bit_cast<uint64_t>(value));
		if (Now != nullptr && Now->Signature == next->Signature) return;
		next->Species = std::move(recipes);
		Now = std::move(next);
	}

	// Marks chunks whose sites a box reaches.
	void LayerStream::RecheckIn(const core::AABB &box) {
		const world::WorldPoint &zero = Now->Settings.Zero;
		float margin = 0.0f;
		for (const StratumDemand &demand : Now->Demands)
			margin = std::max(margin, demand.Margin);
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
		Met = true;
		Dirty = true;
		// It is grown again once the hole is made, however quickly that is.
		Settled = false;
	}

	void LayerStream::MarkCleared(const VegetationClearing &clearing) {
		for (auto &[key, chunk] : Chunks) {
			if (!Touches(clearing, CornerOf(key, CHUNK_EXTENT, Now->Settings.Zero), CHUNK_EXTENT)) continue;
			chunk.Rooted = false;
			for (Planting *planting : {&chunk.Woody, &chunk.Cover})
				if (!planting->Packed.empty()) planting->Dressed = false;
		}
		MarkGroves(clearing);
	}

	// Works out which chunks there should be and how far each is.
	void LayerStream::Survey(
		ecs::Store &store,
		VegetationRole role,
		std::span<const Vector3> bodies,
		std::span<const Vector3> viewers
	) {
		ENGINE_PROFILE("vegetation.survey");
		Unsurveyed = false;
		Dirty = true;
		const world::WorldPoint &zero = Now->Settings.Zero;
		const float reach = Reach(role);
		// A player's own machine grows nothing past its view. In a world watched from outside
		// the trunks are a server's, however little of the wood is drawn.
		const bool apart = bodies.data() != viewers.data();
		const float trunks = apart ? TRUNK_DISTANCE : std::min(reach, TRUNK_DISTANCE);
		// To the nearest viewer and to the nearest body.
		struct Near {
			float Across = 1e9f, Body = 1e9f;
			// Trunks first, whoever looks from closer by.
			std::pair<bool, float> Rank() const {
				return {Body > TRUNK_DISTANCE + KEEP, std::min(Across, Body)};
			}
		};
		std::map<ChunkKey, Near> near;
		const bool grows = Settings.Density > 0.0f && !Now->Species.empty();
		const auto look = [&](const Vector3 &viewer, float reach, float Near::*to) {
			const world::WorldPoint place = PlaceOf(zero, viewer);
			if (!std::isfinite(place.X) || !std::isfinite(place.Z)) return;
			const auto chunkAt = [](double at) {
				return static_cast<int64_t>(std::floor(at / CHUNK_EXTENT));
			};
			for (int64_t z = chunkAt(place.Z - reach); z <= chunkAt(place.Z + reach); ++z)
				for (int64_t x = chunkAt(place.X - reach); x <= chunkAt(place.X + reach); ++x) {
					const ChunkKey key{x, z};
					const float distance =
						DistanceTo(viewer, CornerOf(key, CHUNK_EXTENT, zero), CHUNK_EXTENT, viewer.Y);
					if (distance > reach) continue;
					float &at = near[key].*to;
					at = std::min(at, distance);
				}
		};
		if (grows) {
			for (const Vector3 &viewer : viewers)
				look(viewer, reach, &Near::Across);
			for (const Vector3 &body : bodies)
				look(body, trunks, &Near::Body);
		}
		const bool full = near.size() >= MAXIMUM_LAYER_CHUNKS;
		if (near.size() > MAXIMUM_LAYER_CHUNKS) {
			std::vector<std::pair<std::pair<bool, float>, ChunkKey>> order;
			order.reserve(near.size());
			for (const auto &[key, place] : near)
				order.emplace_back(place.Rank(), key);
			std::ranges::sort(order);
			for (size_t index = MAXIMUM_LAYER_CHUNKS; index < order.size(); ++index)
				near.erase(order[index].second);
		}
		// The rank stands beside its key, or each comparison would look up two chunks.
		std::vector<std::tuple<std::pair<bool, float>, ChunkKey, float>> ranked;
		ranked.reserve(Chunks.size() + near.size());
		for (auto chunk = Chunks.begin(); chunk != Chunks.end();) {
			float across = 1e9f;
			float distance = 1e9f;
			float body = 1e9f;
			const core::Vector2 corner = CornerOf(chunk->first, CHUNK_EXTENT, zero);
			for (const Vector3 &viewer : viewers) {
				across = std::min(across, DistanceTo(viewer, corner, CHUNK_EXTENT, viewer.Y));
				const float height = chunk->second.HasHeight ? chunk->second.Height : viewer.Y;
				distance = std::min(distance, DistanceTo(viewer, corner, CHUNK_EXTENT, height));
			}
			for (const Vector3 &viewer : bodies)
				body = std::min(body, DistanceTo(viewer, corner, CHUNK_EXTENT, viewer.Y));
			const bool keep = near.contains(chunk->first) ||
							  (grows && !full && (across <= reach + KEEP || body <= trunks + KEEP));
			near.erase(chunk->first);
			if (!keep) {
				Fell(chunk->first, chunk->second.Woody);
				Fell(chunk->first, chunk->second.Cover);
				Uproot(store, chunk->second);
				chunk = Chunks.erase(chunk);
				continue;
			}
			chunk->second.Across = across;
			chunk->second.Distance = distance;
			chunk->second.Body = body;
			ranked.emplace_back(Near{across, body}.Rank(), chunk->first, across);
			++chunk;
		}
		for (const auto &[key, place] : near) {
			Chunk &chunk = Chunks[key];
			chunk.Across = chunk.Distance = place.Across;
			chunk.Body = place.Body;
			ranked.emplace_back(place.Rank(), key, place.Across);
		}
		std::ranges::sort(ranked);
		Order.clear();
		for (const auto &[rank, key, across] : ranked)
			Order.emplace_back(across, key);
		Seen.assign(viewers.begin(), viewers.end());
		SurveyRing(role, viewers);
	}

	bool LayerStream::CoverWanted(const Chunk &chunk, VegetationRole role) const {
		if (role == VegetationRole::Colliders || Settings.GroundDistance <= 0.0f) return false;
		return chunk.Distance <= Settings.GroundDistance + (chunk.Cover.From != nullptr ? KEEP : 0.0f);
	}

	bool LayerStream::SolidWanted(const Chunk &chunk) const {
		return Settings.Collide && chunk.Body <= TRUNK_DISTANCE + (chunk.Solid ? KEEP : 0.0f);
	}

	bool LayerStream::AnySolid(const Batch &batch) const {
		return std::ranges::any_of(batch.Places, [&](const PlaceJob &job) {
			const auto chunk = Chunks.find(job.Key);
			return chunk != Chunks.end() && SolidWanted(chunk->second);
		});
	}

	// Starts what is missing, nearest first, and takes down what is not wanted.
	void LayerStream::Work(
		ecs::Store &store, FieldPool &pool, VegetationRole role, const VegetationBudget &budget
	) {
		ENGINE_PROFILE("vegetation.work");
		auto timed = std::make_unique<Batch>(parallel::TaskLane::Frame);
		auto loose = std::make_unique<Batch>();
		timed->Due = store.Time().Tick + PUBLISH_TICKS;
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
		Waiting = 0;
		for (const auto &[across, key] : Order) {
			Chunk &chunk = Chunks.at(key);
			const bool covered = CoverWanted(chunk, role);
			bool waits = chunk.Woody.Working || chunk.Cover.Working;
			const bool woodyStale = !chunk.Woody.Working && (chunk.Woody.From != Now || chunk.Woody.Recheck);
			const bool coverStale =
				covered && !chunk.Cover.Working && (chunk.Cover.From != Now || chunk.Cover.Recheck);
			const bool startWoody = woodyStale && chunks > 0;
			const bool startCover = coverStale && covers > 0;
			if (startWoody || startCover) {
				if (paint == nullptr)
					paint = std::make_shared<const PaintHeld>(
						Now->Ground.has_value()
							? PaintHeld{}
							: PaintHeld{PaintedGround(store, Settings.Mask), Paint.FindMoving(store)}
					);
				if (OnPaint(*paint, key)) {
					chunks -= startWoody ? 1 : 0;
					covers -= startCover ? 1 : 0;
					waits = true;
					StartPlacing(
						key,
						chunk,
						role,
						paint,
						startWoody ? timed.get() : nullptr,
						startCover ? loose.get() : nullptr
					);
				} else {
					if (startWoody) LeaveBare(chunk, chunk.Woody);
					if (startCover) LeaveBare(chunk, chunk.Cover);
				}
			}
			waits |= (woodyStale && !startWoody) || (coverStale && !startCover);
			// Ground cover a viewer has left behind.
			if (!covered && !chunk.Cover.Working && chunk.Cover.From != nullptr) {
				Fell(key, chunk.Cover);
				chunk.Cover = {};
			}

			const bool solid = SolidWanted(chunk);
			if (!chunk.Rooted || solid != chunk.Solid) {
				const bool bare = chunk.Woody.Woody.empty() && chunk.Trunks.empty();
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
		WorkRing(*loose, individuals, plants);
		Waiting += RingWaiting;
		if (!timed->Empty()) Timed.push_back(std::move(timed));
		if (!loose->Empty()) Loose.push_back(std::move(loose));
		if (Waiting == 0 && !Settled && !(Chunks.empty() && Tiles.empty()))
			NoteEvent(store, {0, VegetationEvent::Kind::Grown, Layer, {}, 0.0f});
		Settled = Waiting == 0;
		if (Settled) Shared = {};
		DropUnused(store, pool);
		Pending = Waiting > 0 || !Timed.empty() || !Loose.empty() || !Ring.empty();
	}

	// Whether any ground of the layer may lie under a chunk. A layer often reaches far past
	// what is painted, and those chunks cost no work and hold up none that grow something.
	bool LayerStream::OnPaint(const PaintHeld &paint, ChunkKey key) const {
		if (paint.Ground == nullptr) return true;
		const PlacementArea area = AreaOf(key, CHUNK_EXTENT, Now->Settings.Zero);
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
		const Vector3 frame = RegionFrame(RegionOf(key), Now->Settings.Zero);
		const bool draws = role == VegetationRole::Presented;
		const std::shared_ptr<const Generation> from = Now;
		const std::shared_ptr<SharedSites> shared = SitesFor(paint);
		const auto start = [&](Planting &planting, Batch &batch, bool covers) {
			const auto &demands = covers ? from->Demands : from->WoodyDemands;
			// A stroke marks more than it touches: the same sites under the same
			// rules grow the same plants.
			std::optional<uint64_t> known;
			if (planting.From == Now && planting.Placed) known = planting.Sites;
			planting.Recheck = false;
			std::optional<GeneratedGround> ground = from->Ground;
			if (ground && ground->Smooth) ground->Smooth->Volume = Dug;
			planting.Working = true;
			const std::atomic<bool> &cancelled = batch.Scope.CancelFlag();
			batch.Places.push_back(
				{key,
				 from,
				 covers,
				 batch.Scope.Start(
					 "vegetation.place",
					 [from, area, frame, paint, ground, shared, covers, draws, known, &demands, &cancelled] {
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
		const world::WorldPoint &zero = Now->Settings.Zero;
		const Vector3 frame = RegionFrame(RegionOf(key), zero);
		const core::Vector2 corner = CornerOf(key, CHUNK_EXTENT, zero);
		std::vector<VegetationClearing> cleared;
		for (const VegetationClearing &clearing : Clearings.Spheres)
			if (Touches(clearing, corner, CHUNK_EXTENT))
				cleared.push_back({clearing.Centre - frame, clearing.Radius});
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
		for (const PlantInstance &plant : chunk.Woody.Woody) {
			if (IsCleared(Clearings, plant.Position)) continue;
			const SpeciesRecipe &recipe = chunk.Woody.From->Species[plant.Species];
			const Trunk trunk = TrunkOf(recipe, VariantAge(recipe, plant.Variant), plant.Scale);
			if (trunk.Radius <= 0.0f) continue;
			const ecs::Entity part = PublishTrunk(store, Layer, plant, trunk);
			if (part != ecs::NULL_ENTITY) chunk.Trunks.push_back(part);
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
		ENGINE_PROFILE("vegetation.fields");
		const auto due = [&](const Region &region) {
			return region.Stale || (region.Refused && pool.Fields < room);
		};
		// Those nothing stands in any more give theirs back.
		std::erase_if(Regions, [&](auto &entry) {
			const ChunkKey low{entry.first.X * REGION_CHUNKS, entry.first.Z * REGION_CHUNKS};
			for (int64_t z = 0; z < REGION_CHUNKS; ++z)
				for (int64_t x = 0; x < REGION_CHUNKS; ++x)
					if (Chunks.contains({low.X + x, low.Z + z})) return false;
			// Out of reach of every viewer. Another region may need its field sooner.
			if (entry.second.Field != ecs::NULL_ENTITY && pool.Fields < room &&
				Holds(tick, Reach(VegetationRole::Presented), nullptr)) {
				held = true;
				return false;
			}
			ReleaseField(store, pool, entry.second.Field);
			return true;
		});
		for (const auto &[across, key] : Order)
			if (const auto region = Regions.find(RegionOf(key));
				region != Regions.end() && due(region->second)) {
				// Its nearest chunk comes first in the order.
				if (region->second.Stale && Holds(tick, across, &region->second)) {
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
		std::vector<const Planting *> covers;
		for (int64_t z = 0; z < REGION_CHUNKS; ++z)
			for (int64_t x = 0; x < REGION_CHUNKS; ++x) {
				const auto chunk = Chunks.find({key.X * REGION_CHUNKS + x, key.Z * REGION_CHUNKS + z});
				if (chunk == Chunks.end()) continue;
				covers.push_back(&chunk->second.Cover);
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
		PublishRegion(store, pool, room, RegionFrame(key, Now->Settings.Zero), std::move(batches), region);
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
	// Woody plants of a chunk whose trunks are solid are waited for once they are
	// due, so the tick a body can stand against a tree does not depend on the
	// machine. Everything else changes only the picture and comes when it is done.
	void LayerStream::Publish(ecs::Store &store, FieldPool &pool) {
		PublishRing();
		const uint64_t tick = store.Time().Tick;
		for (Batches *batches : {&Timed, &Loose})
			std::erase_if(*batches, [&](const std::unique_ptr<Batch> &batch) {
				if (batch->Due > tick) return false;
				batch->Scope.Poll();
				if (batch->Scope.Outstanding() > 0) {
					if (batches == &Loose || !AnySolid(*batch)) return false;
					ENGINE_PROFILE("vegetation.wait");
					batch->Scope.Join();
				}
				PublishBatch(store, pool, *batch);
				return true;
			});
	}

	void LayerStream::PublishBatch(ecs::Store &store, FieldPool &pool, Batch &batch) {
		ENGINE_PROFILE("vegetation.publish");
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
		if (!PublishIndividual(store, pool, Layer, *individual.Grown, individual.Mesh)) return;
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
		planting.Working = false;
		if (job.Result.Failed()) return;
		PlacedPlants placed = job.Result.Take();
		if (placed.Same) return;
		Placing.Add(placed.Milliseconds);
		const bool grows = placed.Count > 0;
		Settle(chunk, planting, job.From, std::move(placed));
		if (!grows) return;
		// Now that its height is known. Nothing else a survey finds goes by that.
		chunk.Distance = 1e9f;
		const core::Vector2 corner = CornerOf(job.Key, CHUNK_EXTENT, Now->Settings.Zero);
		for (const Vector3 &viewer : Seen)
			chunk.Distance = std::min(chunk.Distance, DistanceTo(viewer, corner, CHUNK_EXTENT, chunk.Height));
	}

	// Takes over what was placed of a chunk.
	void LayerStream::Settle(
		Chunk &chunk, Planting &planting, const std::shared_ptr<const Generation> &from, PlacedPlants placed
	) {
		planting.From = from;
		planting.Sites = placed.Sites;
		planting.Count = placed.Count;
		planting.Woody = std::move(placed.Woody);
		planting.Packed = std::move(placed.Packed);
		planting.Placed = true;
		// The old plants stand until the new ones are dressed.
		planting.Dressed = planting.Packed.empty() && planting.Standing.empty();
		if (&planting == &chunk.Woody) chunk.Rooted = false;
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

	// Lets go of individuals an edit left without a plant.
	void LayerStream::DropUnused(ecs::Store &store, FieldPool &pool) {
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
