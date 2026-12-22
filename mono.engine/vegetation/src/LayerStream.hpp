#pragma once

// One layer's chunks near the viewers, and the work on them.
//
// A chunk is placed in two parts. Its woody plants decide where trunks stand,
// which bodies collide with, so they are published at a tick fixed when the work
// was started. Its ground cover, the merged tiles of it and the meshes of grown
// trees are only looked at, and come when a worker has finished them.

#include "ChunkMesh.hpp"
#include "PaintWatch.hpp"
#include "PlantCache.hpp"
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

	// Everything that decides where a layer's plants stand. A layer edited while
	// chunks are in work gets a new one; the old lives until its plants go.
	struct Generation {
		uint64_t Signature = 0;
		PlacementSettings Settings;
		std::shared_ptr<const PlantCache> Cache;
		// The sites the woody strata need, and those that all three do.
		std::array<StratumDemand, STRATUM_COUNT> WoodyDemands;
		std::array<StratumDemand, STRATUM_COUNT> Demands;
		// The generated ground, when the layer names no mask.
		std::optional<scene::Terrain> Ground;
		// Names the individual of each tree and shrub by what it is grown from:
		// `species * PLANT_VARIANTS + variant`. Two generations share those that
		// did not change.
		std::vector<uint64_t> Individuals;

		uint64_t IndividualOf(const PlantInstance &plant) const {
			return Individuals[size_t{plant.Species} * PLANT_VARIANTS + plant.Variant];
		}
	};

	// The plants of one part of a chunk.
	using Plants = std::shared_ptr<const std::vector<PlantInstance>>;

	struct PlacedPlants {
		std::vector<PlantInstance> Plants;
		uint64_t Sites = 0;
		double Milliseconds = 0.0;
	};
	struct PlaceJob {
		ChunkKey Key;
		std::shared_ptr<const Generation> From;
		bool Cover = false;
		parallel::Arrival<PlacedPlants> Result;
	};
	struct MeshedTile {
		FittedMesh Mesh;
		double Milliseconds = 0.0;
	};
	struct TileJob {
		ChunkKey Key;
		size_t Tile = 0;
		uint8_t Level = 0;
		// What it was merged from. A chunk placed again since drops it.
		Plants From;
		parallel::Arrival<MeshedTile> Result;
	};
	struct IndividualJob {
		uint64_t Key = 0;
		parallel::Arrival<std::array<FittedMesh, PLANT_LEVELS>> Result;
	};

	// What one tick started. Its scope is last, so it ends its tasks before
	// anything they use goes.
	struct Batch {
		uint64_t Due = 0;
		std::vector<PlaceJob> Places;
		std::vector<TileJob> Tiles;
		std::vector<IndividualJob> Individuals;
		parallel::TaskScope Scope{
			"vegetation", parallel::TaskLane::Background, core::ProfileCategory::Terrain
		};

		bool Empty() const {
			return Places.empty() && Tiles.empty() && Individuals.empty();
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
			MeshPool &pool,
			VegetationRole role,
			const VegetationBudget &budget,
			std::span<const core::Vector3> viewers,
			bool moved,
			uint64_t species
		);

		// Takes down everything that stands. The caller drops the stream after.
		void Clear(ecs::Store &store, MeshPool &pool);

		// Batches still running after `Clear` or `Shift`. Destroying one waits for
		// its tasks, so the streamer keeps them until they end.
		void TakeBatches(Batches &out);
		bool TakeAdrift();

		void Refresh();

		// Moves what is kept in the world's coordinates. The scene moves the parts.
		void Shift(const core::Vector3 &delta);

		VegetationStats Stats() const;

	  private:
		static constexpr uint8_t NO_LEVEL = 255;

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
			// How many plants draw it.
			size_t Uses = 0;
			bool Ready = false;
		};
		struct StandingTree {
			ecs::Entity Part;
			uint64_t Individual = 0;
		};
		struct Tile {
			ecs::Entity Mesh;
			ecs::Entity Part;
			uint8_t Level = NO_LEVEL;
			bool Stale = false;
			bool Working = false;
			size_t Triangles = 0;
			size_t Bytes = 0;
		};

		// The woody plants or the ground cover of a chunk.
		struct Planting {
			// What was placed last, and by which rules.
			Plants Placed;
			std::shared_ptr<const Generation> From;
			uint64_t Sites = 0;
			// The paint may have changed since.
			bool Recheck = false;
			bool Working = false;

			size_t Count() const {
				return Placed == nullptr ? 0 : Placed->size();
			}
		};
		struct Chunk {
			Planting Woody;
			Planting Cover;
			// Whether the parts stand for the woody plants less what was cleared:
			// the trees to look at, and the trunks to run into.
			bool Dressed = true;
			bool Rooted = true;
			std::map<uint64_t, StandingTree> Trees;
			std::vector<ecs::Entity> Trunks;
			bool Solid = false;
			std::array<Tile, CHUNK_TILES> Tiles;
			// Mean height of what stands on it.
			float Height = 0.0f;
			bool HasHeight = false;
			// To the nearest viewer: over the ground, and through the air. The
			// first does not depend on what has been placed, so it alone decides
			// what is solid and what is started first.
			float Across = 0.0f;
			float Distance = 0.0f;
		};

		float Reach(VegetationRole role) const;
		void Refit(ecs::Store &store, VegetationRole role, const VegetationLayer &wanted, uint64_t species);
		void RecheckIn(const core::AABB &box);
		void WatchPaint(ecs::Store &store);
		void WatchClearings(ecs::Store &store);
		void MarkCleared(const VegetationClearing &clearing);
		void Survey(
			ecs::Store &store, MeshPool &pool, VegetationRole role, std::span<const core::Vector3> viewers
		);

		bool CoverWanted(const Chunk &chunk, VegetationRole role) const;
		bool SolidWanted(const Chunk &chunk) const;
		bool AnySolid(const Batch &batch) const;

		void Work(ecs::Store &store, MeshPool &pool, VegetationRole role, const VegetationBudget &budget);
		void StartPlacing(ecs::Store &store, ChunkKey key, Chunk &chunk, Batch *woody, Batch *cover);
		bool Dress(ecs::Store &store, Batch &batch, Chunk &chunk, size_t &individuals);
		void Root(ecs::Store &store, Chunk &chunk, bool solid);
		bool WorkTiles(Batch &batch, ChunkKey key, Chunk &chunk, size_t &budget);

		void Publish(ecs::Store &store, MeshPool &pool);
		void PublishBatch(ecs::Store &store, MeshPool &pool, Batch &batch);
		void PublishPlaced(PlaceJob &job);
		void PublishMeshed(ecs::Store &store, MeshPool &pool, TileJob &job);

		void FellTrees(ecs::Store &store, Chunk &chunk);
		void DropTile(ecs::Store &store, MeshPool &pool, Tile &tile);
		void DropCover(ecs::Store &store, MeshPool &pool, Chunk &chunk);
		void Undress(ecs::Store &store, MeshPool &pool, Chunk &chunk);
		void DropUnused(ecs::Store &store, MeshPool &pool);

		ecs::Entity Layer;
		VegetationLayer Settings;
		VegetationClearings Clearings;
		uint64_t Species = 0;
		uint64_t GroundSignature = 0;
		uint64_t Grown = 0;
		std::shared_ptr<const Generation> Now;
		// The generation individuals were last pruned for.
		std::shared_ptr<const Generation> Pruned;
		ecs::Entity Material;
		PaintWatch Paint;

		std::map<ChunkKey, Chunk> Chunks;
		// Nearest first, over the ground.
		std::vector<std::pair<float, ChunkKey>> Order;
		std::vector<core::Vector3> Seen;
		std::map<uint64_t, Individual> Individuals;
		std::set<uint64_t> Growing;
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
		Meter Meshing;
	};
}
