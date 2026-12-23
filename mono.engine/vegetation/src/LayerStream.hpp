#pragma once

// One layer's chunks near the viewers, and the work on them.
//
// A chunk is placed in two parts. Its woody plants decide where trunks stand,
// which bodies collide with, so they are published at a tick fixed when the work
// was started. Its ground cover and the meshes of grown individuals are only
// looked at, and come when a worker has finished them.
//
// What is drawn of `REGION_CHUNKS` by `REGION_CHUNKS` chunks is one foliage field.
// That bounds what a field holds, and a chunk that changes replaces its own
// region's batches and no others.

#include "PaintWatch.hpp"
#include "PlantGeometry.hpp"
#include "Publisher.hpp"
#include "Sites.hpp"

#include <engine/parallel/Tasks.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/vegetation/Streaming.hpp>

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <vector>

namespace engine::vegetation {

	// A chunk by its place in the world, so moving the origin renames none.
	struct ChunkKey {
		int64_t X = 0;
		int64_t Z = 0;
		auto operator<=>(const ChunkKey &) const = default;
	};

	// Chunks on a side of a region. Small enough that every individual of a full
	// layer has room for a batch in each chunk: `MAXIMUM_LAYER_SPECIES` times
	// `PLANT_VARIANTS` times four is under `scene::MAX_FOLIAGE_BATCHES`.
	inline constexpr int64_t REGION_CHUNKS = 2;
	static_assert(
		MAXIMUM_LAYER_SPECIES * PLANT_VARIANTS * REGION_CHUNKS * REGION_CHUNKS < scene::MAX_FOLIAGE_BATCHES
	);

	// Everything that decides where a layer's plants stand. A layer edited while
	// chunks are in work gets a new one; the old lives until its plants go.
	struct Generation {
		uint64_t Signature = 0;
		PlacementSettings Settings;
		std::vector<SpeciesRecipe> Species;
		// The sites the woody strata need, and those that all three do.
		std::array<StratumDemand, STRATUM_COUNT> WoodyDemands;
		std::array<StratumDemand, STRATUM_COUNT> Demands;
		// The generated ground, when the layer names no mask.
		std::optional<GeneratedGround> Ground;
		// Names each individual by what it is grown from, at
		// `species * PLANT_VARIANTS + variant`. Two generations share those that
		// did not change.
		std::vector<uint64_t> Individuals;
	};

	struct PlacedPlants {
		// The woody plants, whose trunks are read from it. Cover is only counted.
		std::vector<PlantInstance> Woody;
		size_t Count = 0;
		// What is drawn. Empty on a server.
		std::vector<PackedPlants> Packed;
		// Mean height of the roots.
		float Height = 0.0f;
		uint64_t Sites = 0;
		double Milliseconds = 0.0;
	};
	struct PlaceJob {
		ChunkKey Key;
		std::shared_ptr<const Generation> From;
		bool Cover = false;
		parallel::Arrival<PlacedPlants> Result;
	};
	struct GrownIndividual {
		FoliageMeshes Meshes;
		double Milliseconds = 0.0;
	};
	struct IndividualJob {
		uint64_t Key = 0;
		// What its distances are worked out from.
		uint8_t Variant = 0;
		Stratum Layer = Stratum::Ground;
		float Largest = 1.0f;
		parallel::Arrival<GrownIndividual> Result;
	};

	// What one tick started. Its scope is last, so it ends its tasks before
	// anything they use goes.
	struct Batch {
		uint64_t Due = 0;
		std::vector<PlaceJob> Places;
		std::vector<IndividualJob> Individuals;
		parallel::TaskScope Scope{
			"vegetation", parallel::TaskLane::Background, core::ProfileCategory::Terrain
		};

		bool Empty() const {
			return Places.empty() && Individuals.empty();
		}
	};
	using Batches = std::vector<std::unique_ptr<Batch>>;

	// Adds to the log scripts read.
	void NoteEvent(ecs::Store &store, VegetationEvent event);

	class LayerStream {
	  public:
		explicit LayerStream(ecs::Entity layer) : Layer(layer) {}

		// Brings the layer one tick nearer to what it should be.
		//
		// @param viewers Where anybody looks from.
		// @param moved   Whether a viewer moved since the last call.
		// @param species Counts edits of any species in the world.
		void Step(
			ecs::Store &store,
			FieldPool &pool,
			VegetationRole role,
			const VegetationBudget &budget,
			std::span<const core::Vector3> viewers,
			bool moved,
			uint64_t species
		);

		// Takes down everything that stands. The caller drops the stream after.
		void Clear(ecs::Store &store, FieldPool &pool);

		// Batches still running after `Clear` or `Shift`. Destroying one waits for
		// its tasks, so the streamer keeps them until they end.
		void TakeBatches(Batches &out);
		bool TakeAdrift();

		void Refresh();

		// Moves what is kept in the world's coordinates. The scene moves the parts.
		void Shift(const core::Vector3 &delta);

		VegetationStats Stats() const;

		// Painted surfaces whose plants are down because they move.
		std::span<const ecs::Entity> Moving() const {
			return Paint.Moving();
		}

	  private:
		// A mean that needs no history.
		struct Meter {
			double Last = 0.0;
			double Sum = 0.0;
			uint64_t Count = 0;

			void Add(double value) {
				Last = value;
				Sum += value;
				++Count;
			}
			double Mean() const {
				return Count == 0 ? 0.0 : Sum / static_cast<double>(Count);
			}
		};

		struct Individual {
			IndividualMesh Mesh;
			DrawDistances Distances;
			uint8_t Variant = 0;
			Stratum Layer = Stratum::Ground;
			float Largest = 1.0f;
			// How many standing batches name it.
			size_t Uses = 0;
		};
		struct StandingBatch {
			uint64_t Individual = 0;
			scene::FoliageBatch Plants;
		};

		// The woody plants or the ground cover of a chunk.
		struct Planting {
			// What was placed last, and by which rules.
			std::shared_ptr<const Generation> From;
			std::vector<PlantInstance> Woody;
			std::vector<PackedPlants> Packed;
			size_t Count = 0;
			uint64_t Sites = 0;
			bool Placed = false;
			// The paint may have changed since.
			bool Recheck = false;
			bool Working = false;
			// Whether `Standing` is `Packed` less what was cleared.
			bool Dressed = true;
			// What its region's field holds of it.
			std::vector<StandingBatch> Standing;
		};
		struct Chunk {
			Planting Woody;
			Planting Cover;
			// Whether the trunks are those of the woody plants less what was cleared.
			bool Rooted = true;
			std::vector<ecs::Entity> Trunks;
			bool Solid = false;
			// Mean height of what stands on it.
			float Height = 0.0f;
			bool HasHeight = false;
			// To the nearest viewer: over the ground, and through the air. The
			// first does not depend on what has been placed, so it alone decides
			// what is solid and what is started first.
			float Across = 0.0f;
			float Distance = 0.0f;
		};
		struct Region {
			ecs::Entity Field;
			// Whether the field holds what its chunks stand.
			bool Stale = false;
			// Plants a limit kept out of the picture.
			size_t Undrawn = 0;
			size_t Batches = 0;
			// Whether the world had no field left for it.
			bool Refused = false;
		};

		float Reach(VegetationRole role) const;
		void Refit(ecs::Store &store, VegetationRole role, const VegetationLayer &wanted, uint64_t species);
		void RecheckIn(const core::AABB &box);
		void WatchPaint(ecs::Store &store);
		void WatchDigging(ecs::Store &store);
		void WatchClearings(ecs::Store &store);
		void MarkCleared(const VegetationClearing &clearing);
		void Survey(ecs::Store &store, VegetationRole role, std::span<const core::Vector3> viewers);

		bool CoverWanted(const Chunk &chunk, VegetationRole role) const;
		bool SolidWanted(const Chunk &chunk) const;
		bool AnySolid(const Batch &batch) const;

		void Work(ecs::Store &store, FieldPool &pool, VegetationRole role, const VegetationBudget &budget);
		void StartPlacing(
			ecs::Store &store, ChunkKey key, Chunk &chunk, VegetationRole role, Batch *woody, Batch *cover
		);
		bool Dress(Batch &batch, ChunkKey key, Planting &planting, size_t &individuals);
		void Root(ecs::Store &store, Chunk &chunk, bool solid);
		void FillRegions(ecs::Store &store, FieldPool &pool, size_t room);
		void FillRegion(ecs::Store &store, FieldPool &pool, size_t room, ChunkKey key, Region &region);

		void Publish(ecs::Store &store, FieldPool &pool);
		void PublishBatch(ecs::Store &store, FieldPool &pool, Batch &batch);
		void PublishPlaced(PlaceJob &job);
		void PublishGrown(ecs::Store &store, FieldPool &pool, IndividualJob &job);

		void Fell(ChunkKey key, Planting &planting);
		void Uproot(ecs::Store &store, Chunk &chunk);
		void DropUnused(ecs::Store &store, FieldPool &pool);

		ecs::Entity Layer;
		// arch-waiver ecs-copy: what the standing chunks were grown from. Comparing it
		// with the row tells which of them a change reaches.
		VegetationLayer Settings;
		// arch-waiver ecs-copy: the clearings standing chunks already obey, compared
		// the same way.
		VegetationClearings Clearings;
		uint64_t Species = 0;
		uint64_t GroundSignature = 0;
		std::shared_ptr<const Generation> Now;
		// The generation individuals were last pruned for.
		std::shared_ptr<const Generation> Pruned;
		PaintWatch Paint;
		// What was dug from and heaped on smooth ground, as chunks last heard of it.
		std::shared_ptr<const scene::TerrainVolume> Dug;

		std::map<ChunkKey, Chunk> Chunks;
		// Nearest first, over the ground.
		std::vector<std::pair<float, ChunkKey>> Order;
		std::vector<core::Vector3> Seen;
		std::map<uint64_t, Individual> Individuals;
		std::set<uint64_t> Growing;
		// By `RegionOf` a chunk.
		std::map<ChunkKey, Region> Regions;
		bool RegionsStale = false;
		// Whether some region found no field left.
		bool Short = false;
		// Woody placements, by the tick they are due, and everything else.
		Batches Timed;
		Batches Loose;

		size_t Waiting = 0;
		// Whether chunks must be looked over again: what they hold, or where they
		// are from the viewers.
		bool Dirty = true;
		bool Unsurveyed = true;
		bool Pending = true;
		bool Adrift = false;
		// Whether its clearings were read once.
		bool Met = false;
		// Whether nothing waited after the last pass.
		bool Settled = false;
		Meter Placing;
		Meter Raising;
	};
}
