#include "LayerStream.hpp"

#include "Seeds.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <utility>

namespace engine::vegetation {

	namespace {
		using core::Vector3;

		// How far past its edge a chunk or tile is kept, so standing on a border
		// builds nothing twice.
		constexpr float KEEP = 8.0f;
		constexpr float LEVEL_KEEP = 1.5f;
		// Distances at which a tile takes the next coarser mesh.
		constexpr std::array<float, PLANT_LEVELS - 1> TILE_LEVELS{8.0f, 20.0f, 38.0f};
		// Work only looked at that a layer keeps in flight, so a slow machine does
		// not queue seconds of it.
		constexpr size_t MAXIMUM_LOOSE = 8;

		double MillisecondsSince(std::chrono::steady_clock::time_point start) {
			return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
				.count();
		}

		core::Vector2 CornerOf(ChunkKey key, const world::WorldPoint &zero) {
			return {
				static_cast<float>(static_cast<double>(key.X) * CHUNK_EXTENT - zero.X),
				static_cast<float>(static_cast<double>(key.Z) * CHUNK_EXTENT - zero.Z)
			};
		}

		PlacementArea AreaOf(ChunkKey key, const world::WorldPoint &zero) {
			const core::Vector2 corner = CornerOf(key, zero);
			return {corner, {corner.X + CHUNK_EXTENT, corner.Y + CHUNK_EXTENT}};
		}

		core::Vector2 TileCorner(const core::Vector2 &chunk, size_t tile) {
			return {
				chunk.X + ((tile & 1) != 0 ? TILE_EXTENT : 0.0f),
				chunk.Y + ((tile & 2) != 0 ? TILE_EXTENT : 0.0f)
			};
		}

		// Distance from a point to a square on the ground at `height`.
		float DistanceTo(const Vector3 &from, const core::Vector2 &corner, float extent, float height) {
			const float x = std::max({corner.X - from.X, 0.0f, from.X - (corner.X + extent)});
			const float z = std::max({corner.Y - from.Z, 0.0f, from.Z - (corner.Y + extent)});
			const float y = from.Y - height;
			return std::sqrt(x * x + y * y + z * z);
		}

		uint8_t LevelAt(float distance, float scale, bool stands, uint8_t now) {
			uint8_t level = 0;
			for (size_t next = 0; next < TILE_LEVELS.size(); ++next) {
				const float edge = TILE_LEVELS[next] * scale;
				// A tile already past an edge comes back over it later than it went.
				const bool past = stands && now > next;
				if (distance > edge + (past ? -LEVEL_KEEP : LEVEL_KEEP) * 0.5f)
					level = static_cast<uint8_t>(next + 1);
			}
			return level;
		}

		PlacedPlants Place(
			const Generation &from,
			const PlacementArea &area,
			const GatheredSites &sites,
			bool cover,
			const std::atomic<bool> &cancelled
		) {
			const auto start = std::chrono::steady_clock::now();
			PlacedPlants out;
			out.Sites = HashSites(sites, cover);
			PlacePlants(
				from.Cache->Species(),
				from.Settings,
				{sites[0], sites[1], sites[2]},
				area,
				out.Plants,
				cover,
				&cancelled
			);
			// The trees above shaded the cover, and belong to the chunk's other part.
			if (cover)
				std::erase_if(out.Plants, [](const PlantInstance &plant) {
					return plant.Layer != Stratum::Ground;
				});
			out.Plants.shrink_to_fit();
			out.Milliseconds = MillisecondsSince(start);
			return out;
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
			for (const double value : {settings.Zero.X, settings.Zero.Y, settings.Zero.Z})
				hash = Combine(hash, std::bit_cast<uint64_t>(value));
			return hash;
		}
	}

	void LayerStream::Step(
		ecs::Store &store,
		MeshPool &pool,
		VegetationRole role,
		const VegetationBudget &budget,
		std::span<const Vector3> viewers,
		bool moved,
		uint64_t species
	) {
		Refit(store, role, *store.Get<VegetationLayer>(Layer), species);
		WatchPaint(store);
		WatchClearings(store);
		// Before publishing, which waits for the chunks this finds solid.
		if (moved || Unsurveyed) Survey(store, pool, role, viewers);
		Publish(store, pool);
		if (!Dirty && !Pending) return;
		Dirty = false;
		Work(store, pool, role, budget);
	}

	void LayerStream::Clear(ecs::Store &store, MeshPool &pool) {
		for (auto &[key, chunk] : Chunks)
			Undress(store, pool, chunk);
		Chunks.clear();
		for (auto &[key, individual] : Individuals)
			ReleaseIndividual(store, pool, individual.Mesh);
		Individuals.clear();
		if (Material != ecs::NULL_ENTITY && store.Alive(Material)) store.DestroyInstance(Material);
		Material = ecs::NULL_ENTITY;
		for (const Batches *batches : {&Timed, &Loose})
			for (const std::unique_ptr<Batch> &batch : *batches)
				batch->Scope.Cancel();
	}

	void LayerStream::TakeBatches(Batches &out) {
		for (Batches *batches : {&Timed, &Loose}) {
			std::ranges::move(*batches, std::back_inserter(out));
			batches->clear();
		}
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
		Dirty = true;
	}

	void LayerStream::Shift(const Vector3 &delta) {
		for (auto &[key, chunk] : Chunks) {
			for (Planting *planting : {&chunk.Woody, &chunk.Cover}) {
				planting->Working = false;
				if (planting->Count() == 0) continue;
				auto moved = std::make_shared<std::vector<PlantInstance>>(*planting->Placed);
				for (PlantInstance &plant : *moved)
					plant.Position = plant.Position + delta;
				planting->Placed = std::move(moved);
			}
			chunk.Height += delta.Y;
			for (Tile &tile : chunk.Tiles)
				tile.Working = false;
		}
		for (VegetationClearing &clearing : Clearings.Spheres)
			clearing.Centre = clearing.Centre + delta;
		Paint.Shift(delta);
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
		stats.Waiting = Waiting;
		for (const auto &[key, chunk] : Chunks) {
			stats.Trees += chunk.Trees.size();
			stats.GroundPlants += chunk.Cover.Count();
			stats.Trunks += chunk.Trunks.size();
			stats.MeshBytes += (chunk.Woody.Count() + chunk.Cover.Count()) * sizeof(PlantInstance);
			for (const Tile &tile : chunk.Tiles) {
				if (tile.Part == ecs::NULL_ENTITY) continue;
				++stats.Tiles;
				stats.GroundTriangles += tile.Triangles;
				stats.MeshBytes += tile.Bytes;
			}
		}
		for (const auto &[key, individual] : Individuals)
			stats.MeshBytes += individual.Mesh.Bytes;
		if (Now != nullptr) stats.MeshBytes += Now->Cache->Bytes();
		stats.Individuals = Individuals.size();
		stats.LastPlaceMilliseconds = Placing.Last;
		stats.MeanPlaceMilliseconds = Placing.Mean();
		stats.LastMeshMilliseconds = Meshing.Last;
		stats.MeanMeshMilliseconds = Meshing.Mean();
		return stats;
	}

	float LayerStream::Reach(VegetationRole role) const {
		return role == VegetationRole::Colliders ? TRUNK_DISTANCE : std::max(Settings.ViewDistance, 0.0f);
	}

	// Follows edits of the layer and its species.
	void LayerStream::Refit(
		ecs::Store &store, VegetationRole role, const VegetationLayer &wanted, uint64_t species
	) {
		const world::WorldPoint zero = world::WorldPointOf(store, {});
		std::optional<scene::Terrain> ground;
		uint64_t groundSignature = 0;
		if (!wanted.Mask.IsValid()) {
			ground = scene::TerrainSettings(store);
			groundSignature = scene::TerrainRecipeSignature(*ground);
		}
		const bool edited = Now == nullptr || !(wanted == Settings);
		const bool shifted =
			Now != nullptr && (zero.X != Now->Settings.Zero.X || zero.Y != Now->Settings.Zero.Y ||
							   zero.Z != Now->Settings.Zero.Z);
		if (!edited && !shifted && species == Species && groundSignature == GroundSignature) return;
		Dirty = Unsurveyed = true;
		if (role == VegetationRole::Presented &&
			(Material == ecs::NULL_ENTITY || wanted.Wind != Settings.Wind))
			PublishMaterial(store, Layer, wanted.Wind, Material);
		if (wanted.Mask != Settings.Mask) Paint = {};
		// The parts carry the distance they hide at.
		if (wanted.ViewDistance != Settings.ViewDistance || wanted.GroundDistance != Settings.GroundDistance)
			for (auto &[key, chunk] : Chunks) {
				chunk.Dressed = false;
				for (Tile &tile : chunk.Tiles)
					tile.Stale = tile.Level != NO_LEVEL;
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
		next->Signature = SignatureOf(next->Settings, Combine(grown, groundSignature), wanted.Mask);
		if (Now != nullptr && Now->Signature == next->Signature) return;
		// Every generation keeps its species, so ground cover is grown again only
		// when they or their season changed.
		if (Now != nullptr && Grown == grown)
			next->Cache = Now->Cache;
		else
			next->Cache = std::make_shared<const PlantCache>(
				std::move(recipes), next->Settings.Seed, next->Settings.Season
			);
		Grown = grown;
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
			const PlacementArea own = AreaOf(key, zero);
			if (own.Maximum.X < area.Minimum.X || own.Minimum.X > area.Maximum.X ||
				own.Maximum.Y < area.Minimum.Y || own.Minimum.Y > area.Maximum.Y)
				continue;
			chunk.Woody.Recheck = chunk.Cover.Recheck = true;
			Dirty = true;
		}
	}

	void LayerStream::WatchPaint(ecs::Store &store) {
		if (!Settings.Mask.IsValid()) return;
		for (const core::AABB &box : Paint.Changes(store, Settings.Mask))
			RecheckIn(box);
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
	}

	void LayerStream::MarkCleared(const VegetationClearing &clearing) {
		for (auto &[key, chunk] : Chunks) {
			const core::Vector2 corner = CornerOf(key, Now->Settings.Zero);
			const auto touches = [&](const core::Vector2 &low, float extent) {
				// A sunken root may stand a little outside its square.
				return DistanceTo(clearing.Centre, low, extent, clearing.Centre.Y) <= clearing.Radius + 1.0f;
			};
			if (!touches(corner, CHUNK_EXTENT)) continue;
			chunk.Dressed = chunk.Rooted = false;
			for (size_t tile = 0; tile < CHUNK_TILES; ++tile) {
				const core::Vector2 low = TileCorner(corner, tile);
				if (chunk.Tiles[tile].Level != NO_LEVEL && touches(low, TILE_EXTENT))
					chunk.Tiles[tile].Stale = true;
			}
		}
	}

	// Works out which chunks there should be and how far each is.
	void LayerStream::Survey(
		ecs::Store &store, MeshPool &pool, VegetationRole role, std::span<const Vector3> viewers
	) {
		ENGINE_PROFILE("vegetation.survey");
		Unsurveyed = false;
		Dirty = true;
		const world::WorldPoint &zero = Now->Settings.Zero;
		const float reach = Reach(role);
		std::map<ChunkKey, float> near;
		const bool grows = Settings.Density > 0.0f && !Now->Cache->Species().empty();
		for (const Vector3 &viewer : viewers) {
			if (!grows) break;
			const world::WorldPoint place = PlaceOf(zero, viewer);
			if (!std::isfinite(place.X) || !std::isfinite(place.Z)) continue;
			const auto chunkAt = [](double at) {
				return static_cast<int64_t>(std::floor(at / CHUNK_EXTENT));
			};
			for (int64_t z = chunkAt(place.Z - reach); z <= chunkAt(place.Z + reach); ++z)
				for (int64_t x = chunkAt(place.X - reach); x <= chunkAt(place.X + reach); ++x) {
					const ChunkKey key{x, z};
					const float distance = DistanceTo(viewer, CornerOf(key, zero), CHUNK_EXTENT, viewer.Y);
					if (distance > reach) continue;
					const auto [at, fresh] = near.emplace(key, distance);
					if (!fresh) at->second = std::min(at->second, distance);
				}
		}
		const bool full = near.size() >= MAXIMUM_LAYER_CHUNKS;
		if (near.size() > MAXIMUM_LAYER_CHUNKS) {
			std::vector<std::pair<float, ChunkKey>> order;
			order.reserve(near.size());
			for (const auto &[key, distance] : near)
				order.emplace_back(distance, key);
			std::ranges::sort(order);
			for (size_t index = MAXIMUM_LAYER_CHUNKS; index < order.size(); ++index)
				near.erase(order[index].second);
		}
		Order.clear();
		for (auto chunk = Chunks.begin(); chunk != Chunks.end();) {
			float across = 1e9f;
			float distance = 1e9f;
			for (const Vector3 &viewer : viewers) {
				const core::Vector2 corner = CornerOf(chunk->first, zero);
				across = std::min(across, DistanceTo(viewer, corner, CHUNK_EXTENT, viewer.Y));
				const float height = chunk->second.HasHeight ? chunk->second.Height : viewer.Y;
				distance = std::min(distance, DistanceTo(viewer, corner, CHUNK_EXTENT, height));
			}
			const bool keep = near.contains(chunk->first) || (grows && !full && across <= reach + KEEP);
			near.erase(chunk->first);
			if (!keep) {
				Undress(store, pool, chunk->second);
				chunk = Chunks.erase(chunk);
				continue;
			}
			chunk->second.Across = across;
			chunk->second.Distance = distance;
			Order.emplace_back(across, chunk->first);
			++chunk;
		}
		for (const auto &[key, distance] : near) {
			Chunk &chunk = Chunks[key];
			chunk.Across = chunk.Distance = distance;
			Order.emplace_back(distance, key);
		}
		std::ranges::sort(Order);
		Seen.assign(viewers.begin(), viewers.end());
	}

	bool LayerStream::CoverWanted(const Chunk &chunk, VegetationRole role) const {
		if (role == VegetationRole::Colliders || Settings.GroundDistance <= 0.0f) return false;
		return chunk.Distance <= Settings.GroundDistance + (chunk.Cover.From != nullptr ? KEEP : 0.0f);
	}

	bool LayerStream::SolidWanted(const Chunk &chunk) const {
		return Settings.Collide && chunk.Across <= TRUNK_DISTANCE + (chunk.Solid ? KEEP : 0.0f);
	}

	bool LayerStream::AnySolid(const Batch &batch) const {
		return std::ranges::any_of(batch.Places, [&](const PlaceJob &job) {
			const auto chunk = Chunks.find(job.Key);
			return chunk != Chunks.end() && SolidWanted(chunk->second);
		});
	}

	// Starts what is missing, nearest first, and takes down what is not wanted.
	void LayerStream::Work(
		ecs::Store &store, MeshPool &pool, VegetationRole role, const VegetationBudget &budget
	) {
		ENGINE_PROFILE("vegetation.work");
		auto timed = std::make_unique<Batch>();
		auto loose = std::make_unique<Batch>();
		timed->Due = store.Time().Tick + PUBLISH_TICKS;
		// Woody plants are started whatever else is in flight, because how much is
		// depends on the machine.
		size_t chunks = budget.Chunks;
		size_t rooted = budget.Chunks * 2;
		const bool open = Loose.size() < MAXIMUM_LOOSE;
		size_t covers = open ? budget.Chunks : 0;
		size_t tiles = open ? budget.Tiles : 0;
		size_t individuals = budget.Individuals > Growing.size() ? budget.Individuals - Growing.size() : 0;
		size_t dressings = budget.Chunks;
		Waiting = 0;
		for (const auto &[across, key] : Order) {
			Chunk &chunk = Chunks.at(key);
			const bool covered = CoverWanted(chunk, role);
			bool waits = chunk.Woody.Working || chunk.Cover.Working;
			const bool woodyStale = !chunk.Woody.Working && (chunk.Woody.From != Now || chunk.Woody.Recheck);
			const bool coverStale =
				covered && !chunk.Cover.Working && (chunk.Cover.From != Now || chunk.Cover.Recheck);
			waits |= woodyStale || coverStale;
			const bool startWoody = woodyStale && chunks > 0;
			const bool startCover = coverStale && covers > 0;
			chunks -= startWoody ? 1 : 0;
			covers -= startCover ? 1 : 0;
			if (startWoody || startCover)
				StartPlacing(
					store, key, chunk, startWoody ? timed.get() : nullptr, startCover ? loose.get() : nullptr
				);
			if (!covered && !chunk.Cover.Working && chunk.Cover.From != nullptr)
				DropCover(store, pool, chunk);

			const bool solid = SolidWanted(chunk);
			if (!chunk.Rooted || solid != chunk.Solid) {
				if (rooted > 0) {
					--rooted;
					Root(store, chunk, solid);
				} else {
					waits = true;
				}
			}
			if (role == VegetationRole::Presented && !chunk.Dressed) {
				if (dressings > 0 && Dress(store, *loose, chunk, individuals)) --dressings;
				waits |= !chunk.Dressed;
			}
			if (chunk.Cover.Count() > 0) {
				waits |= WorkTiles(*loose, key, chunk, tiles);
			} else {
				for (Tile &tile : chunk.Tiles)
					if (tile.Level != NO_LEVEL) DropTile(store, pool, tile);
			}
			if (waits) ++Waiting;
		}
		if (!timed->Empty()) Timed.push_back(std::move(timed));
		if (!loose->Empty()) Loose.push_back(std::move(loose));
		if (Waiting == 0 && !Settled && !Chunks.empty())
			NoteEvent(store, {0, VegetationEvent::Kind::Grown, Layer, {}, 0.0f});
		Settled = Waiting == 0;
		DropUnused(store, pool);
		Pending = Waiting > 0 || !Timed.empty() || !Loose.empty();
	}

	// Starts placing a chunk's woody plants, its cover or both, each into its own
	// batch. Null leaves that part alone.
	void
	LayerStream::StartPlacing(ecs::Store &store, ChunkKey key, Chunk &chunk, Batch *woody, Batch *cover) {
		const PlacementArea area = AreaOf(key, Now->Settings.Zero);
		const std::shared_ptr<const Generation> from = Now;
		// Paint is the world's, so it is read here; generated ground is arithmetic.
		const auto start = [&](Planting &planting, Batch &batch, bool covers) {
			const auto &demands = covers ? from->Demands : from->WoodyDemands;
			std::shared_ptr<const GatheredSites> painted;
			if (!from->Ground.has_value())
				painted = std::make_shared<const GatheredSites>(
					GatherPainted(store, Settings.Mask, area, demands, from->Settings.Seed, covers)
				);
			const bool placed = planting.From == Now && planting.Placed != nullptr;
			planting.Recheck = false;
			// A stroke marks more than it touches: the same sites under the same
			// rules grow the same plants.
			if (painted != nullptr && placed && HashSites(*painted, covers) == planting.Sites) return;
			planting.Working = true;
			const std::atomic<bool> &cancelled = batch.Scope.CancelFlag();
			batch.Places.push_back(
				{key,
				 from,
				 covers,
				 batch.Scope.Start("vegetation.place", [from, area, painted, covers, &demands, &cancelled] {
					 if (painted != nullptr) return Place(*from, area, *painted, covers, cancelled);
					 return Place(
						 *from,
						 area,
						 GatherGenerated(*from->Ground, area, demands, from->Settings.Seed, covers),
						 covers,
						 cancelled
					 );
				 })}
			);
		};
		if (woody != nullptr) start(chunk.Woody, *woody, false);
		if (cover != nullptr) start(chunk.Cover, *cover, true);
	}

	// Stands a chunk's trees, all at once and only when every individual among
	// them is grown, so an edit swaps one wood for the next.
	//
	// @param individuals How many may still be started this tick.
	// @return Whether it did.
	bool LayerStream::Dress(ecs::Store &store, Batch &batch, Chunk &chunk, size_t &individuals) {
		if (chunk.Woody.Placed == nullptr) {
			chunk.Dressed = true;
			return false;
		}
		const std::shared_ptr<const Generation> &from = chunk.Woody.From;
		bool ready = true;
		for (const PlantInstance &plant : *chunk.Woody.Placed) {
			if (IsCleared(Clearings, plant.Position)) continue;
			const uint64_t key = from->IndividualOf(plant);
			const auto known = Individuals.find(key);
			if (known != Individuals.end() && known->second.Ready) continue;
			ready = false;
			if (known != Individuals.end() || Growing.contains(key)) continue;
			if (individuals == 0) break;
			--individuals;
			Growing.insert(key);
			batch.Individuals.push_back(
				{key,
				 batch.Scope.Start(
					 "vegetation.grow", [from, species = plant.Species, variant = plant.Variant] {
						 const SpeciesRecipe &recipe = from->Cache->Species()[species];
						 const GrowthRequest request =
							 VariantRequest(recipe, from->Settings.Seed, variant, from->Settings.Season);
						 return MeshesOfPlant(recipe, GrowPlant(recipe, request));
					 }
				 )}
			);
		}
		if (!ready) return false;
		std::map<uint64_t, StandingTree> next;
		for (const PlantInstance &plant : *chunk.Woody.Placed) {
			// Two sites of one key: the first keeps it.
			if (IsCleared(Clearings, plant.Position) || next.contains(plant.Key)) continue;
			StandingTree tree;
			// A plant that keeps its site keeps its part.
			if (const auto old = chunk.Trees.find(plant.Key); old != chunk.Trees.end()) {
				tree = old->second;
				--Individuals.at(tree.Individual).Uses;
				chunk.Trees.erase(old);
			}
			tree.Individual = from->IndividualOf(plant);
			Individual &individual = Individuals.at(tree.Individual);
			PublishPlant(
				store, Layer, Material, plant, individual.Mesh, Settings.ViewDistance + KEEP, tree.Part
			);
			if (tree.Part == ecs::NULL_ENTITY) continue;
			++individual.Uses;
			next.emplace(plant.Key, tree);
		}
		FellTrees(store, chunk);
		chunk.Trees = std::move(next);
		chunk.Dressed = true;
		return true;
	}

	// Stands the colliders of a chunk's trunks, or takes them down.
	void LayerStream::Root(ecs::Store &store, Chunk &chunk, bool solid) {
		for (const ecs::Entity trunk : chunk.Trunks)
			if (store.Alive(trunk)) store.DestroyInstance(trunk);
		chunk.Trunks.clear();
		chunk.Solid = solid;
		chunk.Rooted = true;
		if (!solid || chunk.Woody.Placed == nullptr) return;
		for (const PlantInstance &plant : *chunk.Woody.Placed) {
			if (IsCleared(Clearings, plant.Position)) continue;
			const SpeciesRecipe &recipe = chunk.Woody.From->Cache->Species()[plant.Species];
			const Trunk trunk = TrunkOf(recipe, VariantAge(recipe, plant.Variant), plant.Scale);
			if (trunk.Radius <= 0.0f) continue;
			const ecs::Entity part = PublishTrunk(store, Layer, plant, trunk);
			if (part != ecs::NULL_ENTITY) chunk.Trunks.push_back(part);
		}
	}

	// Starts tiles whose level or plants are not what they should be.
	//
	// @return Whether any still waits.
	bool LayerStream::WorkTiles(Batch &batch, ChunkKey key, Chunk &chunk, size_t &budget) {
		const core::Vector2 corner = CornerOf(key, Now->Settings.Zero);
		const float scale = std::clamp(Settings.DetailScale, 0.1f, 8.0f);
		bool waits = false;
		for (size_t index = 0; index < CHUNK_TILES; ++index) {
			Tile &tile = chunk.Tiles[index];
			float distance = 1e9f;
			for (const Vector3 &viewer : Seen)
				distance = std::min(
					distance, DistanceTo(viewer, TileCorner(corner, index), TILE_EXTENT, chunk.Height)
				);
			const uint8_t level = LevelAt(distance, scale, tile.Level != NO_LEVEL, tile.Level);
			if (tile.Working || (level == tile.Level && !tile.Stale)) {
				waits |= tile.Working;
				continue;
			}
			waits = true;
			if (budget == 0) continue;
			--budget;
			tile.Working = true;
			tile.Stale = false;
			const std::shared_ptr<const Generation> from = chunk.Cover.From;
			const Plants plants = chunk.Cover.Placed;
			batch.Tiles.push_back(
				{key,
				 index,
				 level,
				 plants,
				 batch.Scope.Start(
					 "vegetation.tile", [from, plants, cleared = Clearings.Spheres, corner, index, level] {
						 const auto start = std::chrono::steady_clock::now();
						 MeshedTile out;
						 out.Mesh = MeshOfGround(*from->Cache, *plants, cleared, corner, index, level);
						 out.Milliseconds = MillisecondsSince(start);
						 return out;
					 }
				 )}
			);
		}
		return waits;
	}

	// Publishes finished work.
	//
	// Woody plants of a chunk whose trunks are solid are waited for once they are
	// due, so the tick a body can stand against a tree does not depend on the
	// machine. Everything else changes only the picture and comes when it is done.
	void LayerStream::Publish(ecs::Store &store, MeshPool &pool) {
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

	void LayerStream::PublishBatch(ecs::Store &store, MeshPool &pool, Batch &batch) {
		ENGINE_PROFILE("vegetation.publish");
		Dirty = true;
		for (PlaceJob &job : batch.Places)
			PublishPlaced(job);
		for (TileJob &job : batch.Tiles)
			PublishMeshed(store, pool, job);
		for (IndividualJob &job : batch.Individuals) {
			Growing.erase(job.Key);
			if (job.Result.Failed()) continue;
			Individual individual;
			individual.Ready = PublishIndividual(store, pool, Layer, job.Result.Take(), individual.Mesh);
			if (individual.Ready) Individuals.emplace(job.Key, std::move(individual));
		}
	}

	void LayerStream::PublishPlaced(PlaceJob &job) {
		const auto found = Chunks.find(job.Key);
		if (found == Chunks.end()) return;
		Chunk &chunk = found->second;
		Planting &planting = job.Cover ? chunk.Cover : chunk.Woody;
		planting.Working = false;
		if (job.Result.Failed()) return;
		PlacedPlants placed = job.Result.Take();
		Placing.Add(placed.Milliseconds);
		planting.From = job.From;
		planting.Sites = placed.Sites;
		if (!placed.Plants.empty()) {
			double height = 0.0;
			for (const PlantInstance &plant : placed.Plants)
				height += plant.Position.Y;
			chunk.Height = static_cast<float>(height / static_cast<double>(placed.Plants.size()));
			chunk.HasHeight = true;
			Unsurveyed = true;
		}
		planting.Placed = std::make_shared<const std::vector<PlantInstance>>(std::move(placed.Plants));
		if (job.Cover) {
			// The old tiles stand until the new ones are merged.
			for (Tile &tile : chunk.Tiles)
				tile.Stale = true;
		} else {
			chunk.Dressed = chunk.Rooted = false;
		}
	}

	void LayerStream::PublishMeshed(ecs::Store &store, MeshPool &pool, TileJob &job) {
		const auto found = Chunks.find(job.Key);
		if (found == Chunks.end()) return;
		Chunk &chunk = found->second;
		Tile &tile = chunk.Tiles[job.Tile];
		tile.Working = false;
		if (job.Result.Failed()) return;
		if (chunk.Cover.Placed != job.From) {
			tile.Stale = true;
			return;
		}
		MeshedTile meshed = job.Result.Take();
		Meshing.Add(meshed.Milliseconds);
		const scene::EditableMeshGeometry &geometry = meshed.Mesh.Prepared.Geometry;
		const size_t triangles = geometry.Indices.size() / 3;
		const size_t bytes = BytesOf(geometry);
		if (triangles == 0) {
			DropTile(store, pool, tile);
			tile.Level = job.Level;
			return;
		}
		const Vector3 centre = meshed.Mesh.Centre;
		const Vector3 half = meshed.Mesh.HalfExtent;
		if (tile.Mesh == ecs::NULL_ENTITY || !store.Alive(tile.Mesh))
			tile.Mesh = TakeMesh(store, pool, Layer, std::move(meshed.Mesh));
		else
			RefillMesh(store, tile.Mesh, std::move(meshed.Mesh));
		if (tile.Mesh == ecs::NULL_ENTITY) return;
		PublishTile(
			store,
			Layer,
			Material,
			tile.Mesh,
			centre,
			half,
			Settings.GroundDistance + KEEP + CHUNK_EXTENT,
			tile.Part
		);
		tile.Level = job.Level;
		tile.Triangles = triangles;
		tile.Bytes = bytes;
	}

	void LayerStream::FellTrees(ecs::Store &store, Chunk &chunk) {
		for (const auto &[key, tree] : chunk.Trees) {
			--Individuals.at(tree.Individual).Uses;
			if (store.Alive(tree.Part)) store.DestroyInstance(tree.Part);
		}
		chunk.Trees.clear();
	}

	void LayerStream::DropTile(ecs::Store &store, MeshPool &pool, Tile &tile) {
		if (tile.Part != ecs::NULL_ENTITY && store.Alive(tile.Part)) store.DestroyInstance(tile.Part);
		ReleaseMesh(store, pool, tile.Mesh);
		const bool working = tile.Working;
		tile = {};
		tile.Working = working;
	}

	// Forgets ground cover a viewer has left behind.
	void LayerStream::DropCover(ecs::Store &store, MeshPool &pool, Chunk &chunk) {
		for (Tile &tile : chunk.Tiles)
			DropTile(store, pool, tile);
		chunk.Cover = {};
	}

	void LayerStream::Undress(ecs::Store &store, MeshPool &pool, Chunk &chunk) {
		FellTrees(store, chunk);
		for (const ecs::Entity trunk : chunk.Trunks)
			if (store.Alive(trunk)) store.DestroyInstance(trunk);
		chunk.Trunks.clear();
		for (Tile &tile : chunk.Tiles)
			DropTile(store, pool, tile);
	}

	// Lets go of individuals an edit left without a plant.
	void LayerStream::DropUnused(ecs::Store &store, MeshPool &pool) {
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
