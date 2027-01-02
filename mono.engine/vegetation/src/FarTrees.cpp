// The far trees of a layer: `LayerStream`'s tiles and groves.
//
// A layer with a `FarDistance` draws every canopy tree from tiles, the near ones
// too. A chunk then keeps their trunks and draws what grows below them. So no tree
// is handed from one to the other as a viewer walks, and each is drawn once
// wherever a camera stands. Until its tile shows, a chunk draws its trees itself.

#include "LayerStream.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <utility>

namespace engine::vegetation {

	namespace {
		using core::Vector3;

		// How far past its edge a tile is kept, and how far a viewer moves before
		// tiles are looked over again.
		constexpr float KEEP_TILE = 64.0f;
		constexpr float TILE_STEP = 32.0f;
		// From here on the ground under a tile is read coarsely, a height to 64 square
		// metres and not to each voxel. A tree is then some decimetres off, under a pixel this
		// far away.
		constexpr float FINE_REACH = 768.0f;
		// The same on round ground, where near and far trees are the same ones and only their roots
		// are set more or less closely on the ground.
		constexpr float FINE_REACH_ROUND = 384.0f;
		// Tiles placed at once.
		constexpr size_t MAXIMUM_RING = 16;
		// On round ground an eye comes down from space at kilometres a second. Its ground is worked out
		// by the same workers, and with a few tiles in their queue the trees come last.
		constexpr size_t MAXIMUM_RING_ROUND = 96;
		// Groves filled in one tick. Each copies a few thousand trees.
		constexpr size_t GROVES_A_TICK = 4;
	}

	bool LayerStream::Current(const Tile &tile) const {
		const std::optional<Stand> &latest = tile.Next ? tile.Next : tile.Standing;
		return latest && !tile.Recheck && latest->From->Rules == Now->Rules &&
			   (latest->Fine || !FineWanted(tile));
	}

	bool LayerStream::FineWanted(const Tile &tile) const {
		// Paint is read one way at any distance.
		const float reach = Now->Cells != nullptr ? FINE_REACH_ROUND : FINE_REACH;
		return !Now->Ground || tile.Across <= std::max(reach, Settings.ViewDistance + KEEP_TILE);
	}

	bool LayerStream::Shown(ChunkKey chunk) const {
		const auto tile = Tiles.find(Within(chunk, TILE_SHIFT));
		return tile != Tiles.end() && tile->second.Shown;
	}

	// Works out which tiles there should be, and how far each is.
	//
	// @param ahead Where the fast viewers will soon be, on round ground alone.
	void LayerStream::SurveyRing(
		VegetationRole role, std::span<const Vector3> viewers, std::span<const Vector3> ahead
	) {
		const bool grows = role == VegetationRole::Presented && Settings.Density > 0.0f &&
						   std::ranges::any_of(Now->Species, [](const SpeciesRecipe &recipe) {
							   return recipe.Layer == Stratum::Canopy;
						   });
		const float reach = grows ? FarReachOf(Settings) : 0.0f;
		if (reach == RingReach && viewers.size() == RingSeen.size() &&
			std::ranges::equal(
				viewers,
				RingSeen,
				[](const Vector3 &a, const Vector3 &b) {
					return (a - b).MagnitudeSquared() < TILE_STEP * TILE_STEP;
				}
			) &&
			SameViews(Through, RingThrough, TILE_STEP))
			return;
		ENGINE_PROFILE_CAT("vegetation.survey-far", core::ProfileCategory::Terrain);
		ENGINE_DELTA("vegetation.far.tiles.survey");
		RingReach = reach;
		RingSeen.assign(viewers.begin(), viewers.end());
		RingThrough = Through;
		RingDue = true;
		const world::WorldPoint &zero = Now->Settings.Zero;
		const auto across = [&](ChunkKey key, int shift) {
			if (Now->Cells != nullptr) {
				const PlanetPlace foot = Now->Cells->MiddleOf(key, shift);
				return std::min(AwayFrom(Eyes, key, shift, foot), AwayThrough(key, shift, foot));
			}
			const float extent = CHUNK_EXTENT * static_cast<float>(int64_t{1} << shift);
			float nearest = 1e9f;
			for (const Vector3 &viewer : viewers)
				nearest =
					std::min(nearest, DistanceTo(viewer, CornerOf(key, extent, zero), extent, viewer.Y));
			for (const scene::ViewThrough &view : Through)
				nearest = std::min(
					nearest,
					view.Gone + DistanceTo(view.Place, CornerOf(key, extent, zero), extent, view.Place.Y)
				);
			return nearest;
		};
		TileOrder.clear();
		std::vector<ChunkKey> wanted;
		if (reach > 0.0f && Now->Cells != nullptr) {
			// Whole groves. One that waits for a corner still out of reach shows none of its trees.
			std::vector<ChunkKey> groves;
			for (const std::span<const Vector3> places : {viewers, ahead})
				for (const Vector3 &place : places)
					AppendNear(place, reach, TILE_SHIFT + GROVE_SHIFT, groves);
			AppendThrough(reach, TILE_SHIFT + GROVE_SHIFT, groves);
			std::ranges::sort(groves);
			groves.erase(std::unique(groves.begin(), groves.end()), groves.end());
			for (const ChunkKey &grove : groves)
				for (int64_t z = 0; z < GROVE_TILES; ++z)
					for (int64_t x = 0; x < GROVE_TILES; ++x)
						wanted.push_back({grove.X * GROVE_TILES + x, grove.Z * GROVE_TILES + z, grove.Face});
			std::ranges::sort(wanted);
		} else if (reach > 0.0f) {
			for (const Vector3 &viewer : viewers)
				AppendNear(viewer, reach, TILE_SHIFT, wanted);
			AppendThrough(reach, TILE_SHIFT, wanted);
		}
		const auto asked = [&](ChunkKey key) {
			return Now->Cells != nullptr && std::ranges::binary_search(wanted, key);
		};
		for (auto tile = Tiles.begin(); tile != Tiles.end();) {
			tile->second.Across = across(tile->first, TILE_SHIFT);
			// The tiles of a grove go together, or its field is filled for each of them.
			if (reach <= 0.0f ||
				(tile->second.Across > reach + KEEP_TILE && !asked(tile->first) &&
				 across(Within(tile->first, GROVE_SHIFT), TILE_SHIFT + GROVE_SHIFT) > reach + KEEP_TILE)) {
				FellTile(tile->first, tile->second);
				tile = Tiles.erase(tile);
				continue;
			}
			TileOrder.push_back({tile->second.Across, tile->first, &tile->second});
			++tile;
		}
		for (const ChunkKey &key : wanted) {
			const auto [tile, fresh] = Tiles.try_emplace(key);
			if (!fresh) continue;
			tile->second.Across = across(key, TILE_SHIFT);
			TileOrder.push_back({tile->second.Across, key, &tile->second});
		}
		std::ranges::sort(TileOrder, [](const TilePlace &a, const TilePlace &b) {
			return a.Across != b.Across ? a.Across < b.Across : a.Key < b.Key;
		});
		while (TileOrder.size() > MAXIMUM_LAYER_TILES) {
			const TilePlace last = TileOrder.back();
			TileOrder.pop_back();
			FellTile(last.Key, *last.Tile);
			Tiles.erase(last.Key);
		}
	}

	// Starts the tiles that are missing or out of date, nearest first, and stands
	// those that were placed and whose individuals are grown.
	//
	// @param paint The ground of this tick, held here if a chunk did not need it.
	// @param loose Takes the individuals a tile still needs.
	void LayerStream::WorkRing(
		ecs::Store &store,
		std::shared_ptr<const PaintHeld> &paint,
		Batch &loose,
		size_t &individuals,
		size_t &plants
	) {
		if (!RingDue) return;
		ENGINE_PROFILE_CAT("vegetation.work-far", core::ProfileCategory::Terrain);
		RingWaiting = 0;
		const size_t atOnce = Now->Cells != nullptr ? MAXIMUM_RING_ROUND : MAXIMUM_RING;
		for (const auto &[across, key, held] : TileOrder) {
			Tile &tile = *held;
			if (!tile.Working && !Current(tile) && Ring.size() < atOnce) {
				HoldPaint(store, paint);
				if (OnPaint(*paint, AreaOf(key, TILE_EXTENT, Now->Settings.Zero))) {
					StartTile(key, tile, paint);
				} else {
					// A layer often reaches kilometres past what is painted.
					static const auto BARE = std::make_shared<const TilePlants>();
					tile.Recheck = false;
					tile.Next = Stand{Now, BARE, true};
				}
			}
			if (tile.Next && plants > 0 &&
				Raise(loose, tile.Next->From, tile.Next->Plants->Packed, individuals)) {
				for (const PackedPlants &packed : tile.Next->Plants->Packed) {
					++Individuals.at(tile.Next->From->Individuals[packed.Slot]).Uses;
					plants -= std::min(plants, packed.Plants.size());
				}
				LetGo(tile);
				tile.Standing = std::exchange(tile.Next, std::nullopt);
				Groves[Within(key, GROVE_SHIFT)].Stale = GrovesStale = true;
			}
			if (tile.Working || tile.Next || !Current(tile)) ++RingWaiting;
		}
		RingDue = RingWaiting > 0;
	}

	// Takes the tile another world of this process has placed, or places it here. One that
	// another is placing now is left for a later tick.
	//
	// Each tile is a batch of its own, so one that is done waits for no other.
	void LayerStream::StartTile(ChunkKey key, Tile &tile, const std::shared_ptr<const PaintHeld> &paint) {
		const std::shared_ptr<const Generation> from = Now;
		const bool fine = FineWanted(tile);
		// Another world may not have heard of what was dug or painted here.
		const bool untouched = from->Ground && (Dug == nullptr || Dug->Empty());
		TileClaim claim =
			untouched ? ClaimTile(from->Rules, key, fine) : TileClaim{std::make_shared<TilePlants>(), true};
		if (!claim.Mine) {
			if (!claim.Plants->Ready.load(std::memory_order_acquire)) return;
			tile.Recheck = false;
			tile.Next = Stand{from, std::move(claim.Plants), fine};
			return;
		}
		auto batch = std::make_unique<Batch>(parallel::TaskLane::Background, "vegetation.far");
		const PlacementArea area = AreaOf(key, TILE_EXTENT, from->Settings.Zero);
		const Vector3 frame = FrameOf(Within(key, GROVE_SHIFT), TILE_SHIFT + GROVE_SHIFT);
		std::optional<GeneratedGround> ground = from->Ground;
		if (ground && ground->Smooth) ground->Smooth->Volume = Dug;
		tile.Recheck = false;
		tile.Working = true;
		const std::atomic<bool> &cancelled = batch->Scope.CancelFlag();
		batch->Tile = {
			key,
			from,
			claim.Plants,
			fine,
			batch->Scope.Start(
				"vegetation.place-far",
				[from, key, area, frame, paint, ground, fine, &cancelled, plants = claim.Plants] {
					const auto start = std::chrono::steady_clock::now();
					const auto finish = [&](PlacedPlants placed) {
						// A cancelled one holds a part of its trees.
						if (cancelled.load(std::memory_order_relaxed)) return;
						plants->Packed = std::move(placed.Packed);
						plants->Milliseconds = std::chrono::duration<double, std::milli>(
												   std::chrono::steady_clock::now() - start
						)
												   .count();
						plants->Ready.store(true, std::memory_order_release);
					};
					if (from->Cells != nullptr)
						return finish(PlaceSquare(
							*from,
							*ground,
							from->CanopyDemands,
							key,
							TILE_SHIFT,
							frame,
							false,
							true,
							!fine,
							cancelled
						));
					// With no site below the canopy, nothing else is placed.
					const GatheredSites sites = paint->Ground != nullptr ? GatherPainted(
																			   *paint->Ground,
																			   area,
																			   from->CanopyDemands,
																			   from->Settings.Seed,
																			   false,
																			   paint->Moving
																		   )
																		 : GatherGenerated(
																			   *ground,
																			   from->Settings.Zero,
																			   area,
																			   from->CanopyDemands,
																			   from->Settings.Seed,
																			   false,
																			   nullptr,
																			   !fine
																		   );
					finish(PlaceArea(*from, area, frame, sites, false, true, cancelled));
				}
			)
		};
		Ring.push_back(std::move(batch));
	}

	void LayerStream::PublishRing() {
		std::erase_if(Ring, [&](const std::unique_ptr<Batch> &batch) {
			batch->Scope.Poll();
			if (batch->Scope.Outstanding() > 0) return false;
			TileJob &job = *batch->Tile;
			Dirty = RingDue = true;
			const auto tile = Tiles.find(job.Key);
			if (tile == Tiles.end()) return true;
			tile->second.Working = false;
			if (job.Result.Failed()) return true;
			PlacingFar.Add(job.Plants->Milliseconds);
			tile->second.Next = Stand{job.From, job.Plants, job.Fine};
			return true;
		});
	}

	void LayerStream::LetGo(Tile &tile) {
		if (!tile.Standing) return;
		for (const PackedPlants &packed : tile.Standing->Plants->Packed)
			--Individuals.at(tile.Standing->From->Individuals[packed.Slot]).Uses;
		tile.Standing.reset();
	}

	// Takes a tile's trees out of its grove and gives them back to its chunks.
	void LayerStream::FellTile(ChunkKey key, Tile &tile) {
		// One it was the last to wait for may be filled now, so also when it never stood.
		if (const auto grove = Groves.find(Within(key, GROVE_SHIFT)); grove != Groves.end())
			grove->second.Stale = GrovesStale = true;
		LetGo(tile);
		Show(key, tile, false);
	}

	// Says whether a tile's trees are in the world, which its chunks ask before they
	// draw them.
	void LayerStream::Show(ChunkKey key, Tile &tile, bool shown) {
		if (tile.Shown == shown) return;
		tile.Shown = shown;
		constexpr int64_t SIDE = int64_t{1} << TILE_SHIFT;
		for (int64_t z = 0; z < SIDE; ++z)
			for (int64_t x = 0; x < SIDE; ++x) {
				const auto chunk = Chunks.find({key.X * SIDE + x, key.Z * SIDE + z, key.Face});
				if (chunk == Chunks.end() || chunk->second.Woody.Packed.empty()) continue;
				chunk->second.Woody.Dressed = false;
				Dirty = true;
			}
	}

	// Fills the fields of groves whose tiles changed, nearest first and a few a tick.
	void LayerStream::FillGroves(ecs::Store &store, FieldPool &pool, size_t room) {
		if (!GrovesStale && !(GrovesShort && pool.Fields < room)) return;
		ENGINE_PROFILE_CAT("vegetation.fields-far", core::ProfileCategory::Terrain);
		ENGINE_DELTA("vegetation.far.fields.build");
		std::map<ChunkKey, std::vector<TilePlace>> held;
		std::vector<ChunkKey> order;
		for (const TilePlace &place : TileOrder) {
			const ChunkKey grove = Within(place.Key, GROVE_SHIFT);
			const auto known = Groves.find(grove);
			if (known == Groves.end() ||
				!(known->second.Stale || (known->second.Refused && pool.Fields < room)))
				continue;
			std::vector<TilePlace> &tiles = held[grove];
			if (tiles.empty()) order.push_back(grove);
			tiles.push_back(place);
		}
		// Those nothing stands in any more give theirs back.
		std::erase_if(Groves, [&](auto &entry) {
			if (!entry.second.Stale || held.contains(entry.first)) return false;
			ReleaseField(store, pool, entry.second.Field);
			return true;
		});
		size_t filled = 0;
		GrovesStale = false;
		for (const ChunkKey &key : order) {
			const std::vector<TilePlace> &tiles = held.at(key);
			// One that is still growing is filled once, when its last tile stands. A
			// tile placed again has trees to show meanwhile.
			if (std::ranges::any_of(tiles, [](const TilePlace &place) { return !place.Tile->Standing; }))
				continue;
			// Bare ones, of which paint leaves many, copy nothing.
			const bool grows = std::ranges::any_of(tiles, [](const TilePlace &place) {
				return !place.Tile->Standing->Plants->Packed.empty();
			});
			if (grows && filled == GROVES_A_TICK) {
				GrovesStale = true;
				continue;
			}
			filled += grows ? 1 : 0;
			FillGrove(store, pool, room, key, Groves.at(key), tiles);
		}
		GrovesShort = std::ranges::any_of(Groves, [](const auto &entry) { return entry.second.Refused; });
	}

	void LayerStream::FillGrove(
		ecs::Store &store,
		FieldPool &pool,
		size_t room,
		ChunkKey key,
		Region &grove,
		std::span<const TilePlace> tiles
	) {
		const Vector3 frame = FrameOf(key, TILE_SHIFT + GROVE_SHIFT);
		std::vector<VegetationClearing> cleared;
		for (const VegetationClearing &clearing : Clearings.Spheres)
			if (Reaches(clearing, key, TILE_SHIFT + GROVE_SHIFT))
				cleared.push_back({clearing.Centre - frame, clearing.Radius});
		std::map<uint64_t, std::vector<scene::FoliageInstance>> trees;
		for (const TilePlace &place : tiles) {
			const Stand &stand = *place.Tile->Standing;
			for (const PackedPlants &packed : stand.Plants->Packed) {
				std::vector<scene::FoliageInstance> &into = trees[stand.From->Individuals[packed.Slot]];
				into.insert(into.end(), packed.Plants.begin(), packed.Plants.end());
			}
		}
		std::vector<scene::FoliageBatch> batches;
		for (const auto &[name, plants] : trees)
			AppendBatches(Individuals.at(name).Mesh.Name, plants, cleared, Settings.Wind, batches);
		PublishRegion(store, pool, room, frame, std::move(batches), grove);
		for (const TilePlace &place : tiles)
			Show(place.Key, *place.Tile, !grove.Refused);
	}

	// Has the groves a clearing reaches filled again.
	void LayerStream::MarkGroves(const VegetationClearing &clearing) {
		for (auto &[key, grove] : Groves)
			if (Reaches(clearing, key, TILE_SHIFT + GROVE_SHIFT)) grove.Stale = GrovesStale = true;
	}

	void LayerStream::ClearRing(ecs::Store &store, FieldPool &pool) {
		for (auto &[key, grove] : Groves)
			ReleaseField(store, pool, grove.Field);
		Groves.clear();
		Tiles.clear();
		TileOrder.clear();
		for (const std::unique_ptr<Batch> &batch : Ring)
			batch->Scope.Cancel();
	}

	void LayerStream::CountRing(VegetationStats &stats) const {
		stats.Tiles = Tiles.size();
		stats.TilesPlaced = PlacingFar.Count;
		stats.MeanTileMilliseconds = PlacingFar.Mean();
		const auto missing =
			std::ranges::find_if(TileOrder, [](const TilePlace &place) { return !place.Tile->Shown; });
		// Under a metre is still a gap.
		if (missing != TileOrder.end()) stats.NearestMissing = std::max(missing->Across, 1.0f);
		for (const auto &[key, tile] : Tiles) {
			if (!tile.Standing || !tile.Shown) continue;
			for (const PackedPlants &packed : tile.Standing->Plants->Packed) {
				stats.PlantBytes += packed.Plants.capacity() * sizeof(scene::FoliageInstance);
				const Individual &individual = Individuals.at(tile.Standing->From->Individuals[packed.Slot]);
				if (tile.Across < individual.Distances.End * individual.Largest)
					stats.Triangles +=
						packed.Plants.size() * individual.Mesh.Triangles[LevelAt(individual, tile.Across)];
			}
		}
		for (const auto &[key, grove] : Groves) {
			stats.Trees += grove.Plants;
			stats.PlantBytes += grove.Plants * sizeof(scene::FoliageInstance);
			stats.Fields += grove.Field != ecs::NULL_ENTITY ? 1 : 0;
			stats.Batches += grove.Batches;
			stats.Undrawn += grove.Undrawn;
		}
	}
}
