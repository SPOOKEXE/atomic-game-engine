#pragma once

// One layer's chunks near the viewers, and the work on them.
//
// A chunk is placed in two parts, its woody plants and its ground cover. What is
// seen of either comes when a worker has finished it, and so do the meshes of grown
// individuals. Bodies collide with trunks, so those of a chunk stand up at a tick that
// follows from where the bodies are: at once under one, and later the longer one needs
// to get there. Only a trunk that is due is ever waited for.
//
// What is drawn of `REGION_CHUNKS` by `REGION_CHUNKS` chunks is one foliage field.
// That bounds what a field holds, and a chunk that changes replaces its own
// region's batches and no others.
//
// The canopy trees of a layer that reaches far come in tiles instead, which
// `FarTrees.cpp` keeps.

#include "FarWoodsTable.hpp"
#include "PaintWatch.hpp"
#include "PlantGeometry.hpp"
#include "Publisher.hpp"
#include "RoundCells.hpp"
#include "SharedTiles.hpp"
#include "Sites.hpp"
#include "Squares.hpp"

#include <engine/parallel/Tasks.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/planets/FarWoods.hpp>
#include <engine/scene/streaming/Viewers.hpp>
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

	// Chunks on a side of a region. Small enough that every individual of a full
	// layer has room for a batch in each chunk: `MAXIMUM_LAYER_SPECIES` times
	// `PLANT_VARIANTS` times four is under `scene::MAX_FOLIAGE_BATCHES`.
	inline constexpr int64_t REGION_CHUNKS = 2;
	static_assert(
		MAXIMUM_LAYER_SPECIES * PLANT_VARIANTS * REGION_CHUNKS * REGION_CHUNKS < scene::MAX_FOLIAGE_BATCHES
	);

	// Metres on a side of a tile of far trees, which holds `1 << TILE_SHIFT` chunks a
	// side. Smaller ones cost more to place for each tree, and larger ones hold a
	// tree that was dug out in the picture for longer.
	inline constexpr float TILE_EXTENT = 128.0f;
	inline constexpr int TILE_SHIFT = 3;
	static_assert(TILE_EXTENT == CHUNK_EXTENT * float(1 << TILE_SHIFT));
	// Tiles on a side of a grove, which is one foliage field.
	inline constexpr int GROVE_SHIFT = 2;
	inline constexpr int64_t GROVE_TILES = int64_t{1} << GROVE_SHIFT;
	static_assert(TILE_SHIFT + GROVE_SHIFT == ROUND_WIDEST_SHIFT);

	class RoundStands;

	// Everything that decides where a layer's plants stand. A layer edited while
	// chunks are in work gets a new one; the old lives until its plants go.
	struct Generation {
		uint64_t Signature = 0;
		// The same less the world's zero, which what is kept in a field's frame does
		// not depend on.
		uint64_t Rules = 0;
		PlacementSettings Settings;
		std::vector<SpeciesRecipe> Species;
		// The sites the woody strata need, and those that all three do.
		std::array<StratumDemand, STRATUM_COUNT> WoodyDemands;
		std::array<StratumDemand, STRATUM_COUNT> Demands;
		// Those of the canopy alone.
		std::array<StratumDemand, STRATUM_COUNT> CanopyDemands;
		// The generated ground, when the layer names no mask.
		std::optional<GeneratedGround> Ground;
		// How round ground is cut into squares, or null on flat ground. Then `Biomes` has what
		// `PlanetSpecies` does.
		std::shared_ptr<const RoundCells> Cells;
		std::vector<uint32_t> Biomes;
		// What jobs on round ground share. The next generation has the same if its rules are.
		std::shared_ptr<RoundStands> Stands;
		// Names each individual by what it is grown from, at
		// `species * PLANT_VARIANTS + variant`. Two generations share those that
		// did not change.
		std::vector<uint64_t> Individuals;

		const SpeciesRecipe &SpeciesAt(const PackedPlants &packed) const {
			return Species[packed.Slot / PLANT_VARIANTS];
		}
	};

	struct PlacedPlants {
		// The woody plants, whose trunks are read from it. Cover is only counted.
		std::vector<PlantInstance> Woody;
		size_t Count = 0;
		// What is drawn. Empty on a server.
		std::vector<PackedPlants> Packed;
		// Mean height of the roots, on round ground over the zero height of the body.
		float Height = 0.0f;
		uint64_t Sites = 0;
		// Whether they are the sites the caller had, so nothing else is filled in.
		bool Same = false;
		double Milliseconds = 0.0;
	};
	// Runs on a worker.
	//
	// @param frame Where the field the plants go to stands.
	// @param cover Whether it is the ground cover that is placed, or what is above it.
	// @param draws Whether anything here is drawn.
	// @param known The hash of the sites these plants stand on now, if they do.
	PlacedPlants PlaceArea(
		const Generation &from,
		const PlacementArea &area,
		const core::Vector3 &frame,
		const GatheredSites &sites,
		bool cover,
		bool draws,
		const std::atomic<bool> &cancelled,
		std::optional<uint64_t> known = std::nullopt
	);

	// The same on round ground, whose sites are gathered here as well. A single chunk takes what others
	// have worked out already from `Generation::Stands`.
	//
	// @param ground What it is grown on, with what was dug.
	// @param coarse Whether nobody is near enough to see how a trunk meets the ground.
	PlacedPlants PlaceSquare(
		const Generation &from,
		const GeneratedGround &ground,
		const std::array<StratumDemand, STRATUM_COUNT> &demands,
		ChunkKey key,
		int shift,
		const core::Vector3 &frame,
		bool cover,
		bool draws,
		bool coarse,
		const std::atomic<bool> &cancelled,
		std::optional<uint64_t> known = std::nullopt
	);

	struct PlaceJob {
		ChunkKey Key;
		// Which start it was, as `Planting::Job` has it.
		uint64_t Serial = 0;
		std::shared_ptr<const Generation> From;
		bool Cover = false;
		parallel::Arrival<PlacedPlants> Result;
	};
	struct TileJob {
		ChunkKey Key;
		std::shared_ptr<const Generation> From;
		std::shared_ptr<const TilePlants> Plants;
		bool Fine = true;
		parallel::Arrival<void> Result;
	};
	struct WoodsJob {
		uint64_t Rules = 0;
		PlantReach Reach;
		parallel::Arrival<std::shared_ptr<const scene::FarWoods>> Result;
	};
	struct GrownIndividual {
		std::shared_ptr<const FoliageMeshes> Meshes;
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
		std::vector<PlaceJob> Places;
		std::vector<IndividualJob> Individuals;
		std::optional<TileJob> Tile;
		std::optional<WoodsJob> Woods;
		parallel::TaskScope Scope;

		// @param lane `Frame` for the trunks a body may soon touch. The tick may have to wait
		//             for them, so they go before all that is only looked at.
		// @param name What takes turns with the other work. Far trees have turns of their own, for
		//             an eye that flies low asks for more near plants than it has time to see.
		explicit Batch(
			parallel::TaskLane lane = parallel::TaskLane::Background, std::string_view name = "vegetation"
		)
			: Scope(name, lane, core::ProfileCategory::Terrain) {}

		bool Empty() const {
			return Places.empty() && Individuals.empty();
		}
	};
	using Batches = std::vector<std::unique_ptr<Batch>>;

	// Adds to the log scripts read.
	void NoteEvent(ecs::Store &store, VegetationEvent event);

	// A viewer moves this far before what is wanted near it is worked out again.
	inline constexpr float VIEWER_STEP = 1.0f;

	// Whether two lists of views are the same but for less than `step` metres in each.
	bool SameViews(
		std::span<const scene::ViewThrough> now, std::span<const scene::ViewThrough> before, float step
	);

	class LayerStream {
	  public:
		explicit LayerStream(ecs::Entity layer) : Layer(layer) {}

		// Brings the layer one tick nearer to what it should be.
		//
		// @param bodies  Who is in the world and needs trunks.
		// @param cameras How many of the bodies, from the first, are an eye with nothing that could
		//                run into a trunk. Round ground alone looks at it.
		// @param viewers Where anybody looks from. The same, but for a world watched
		//                from outside.
		// @param through What those see through mouths of wormholes. Plants there are as far off as the
		//                way through the mouth is long, and stand before anybody comes out of it.
		//                Trunks are for bodies alone, which ask for none there.
		// @param ahead   Where fast ones will soon be, for growing early what they come to.
		// @param farAhead The same for far trees, some seconds off and up or down as well. Round ground
		//                 alone looks at it.
		// @param moved   Whether a viewer moved since the last call.
		// @param species Counts edits of any species in the world.
		void Step(
			ecs::Store &store,
			FieldPool &pool,
			VegetationRole role,
			const VegetationBudget &budget,
			std::span<const core::Vector3> bodies,
			size_t cameras,
			std::span<const core::Vector3> viewers,
			std::span<const scene::ViewThrough> through,
			std::span<const core::Vector3> ahead,
			std::span<const core::Vector3> farAhead,
			bool moved,
			uint64_t species
		);

		// Takes down everything that stands. The caller drops the stream after.
		void Clear(ecs::Store &store, FieldPool &pool);

		// Batches `Clear` or `Shift` cancelled. Destroying one waits for its tasks, so
		// the streamer keeps them until they end.
		void TakeBatches(Batches &out);
		bool TakeAdrift();

		void Refresh();

		// Moves what is kept in the world's coordinates. The scene moves the parts.
		void Shift(const core::Vector3 &delta);

		VegetationStats Stats() const;

		// Adds what is placed within `radius` of `centre` and not cleared.
		void AppendStanding(
			const core::Vector3 &centre, float radius, bool ground, std::vector<PlantNear> &out
		) const;

		// How its woods go on past the last tree. Null on flat ground, for a layer that ends near by, and
		// until a worker has told it for all planets.
		const std::shared_ptr<const scene::FarWoods> &Woods() const {
			return FarOff;
		}

		// Adds the squares of round ground that wait for plants which `Woods` leaves to this layer.
		void AppendBare(uint64_t tick, std::vector<scene::BareSquare> &out) const;

		// What was cleared on round ground, as `AppendClearedPlaces` has it.
		const std::vector<scene::ClearedPlace> &ClearedPlaces();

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
			// Kept so that another world that stands it takes this one.
			std::shared_ptr<const FoliageMeshes> Grown;
			IndividualMesh Mesh;
			DrawDistances Distances;
			uint8_t Variant = 0;
			Stratum Layer = Stratum::Ground;
			float Largest = 1.0f;
			// How many standing batches name it.
			size_t Uses = 0;
			// The tick it was found without any, or zero.
			uint64_t Idle = 0;
			// Whether a batch ever did. One that is grown but not yet stood is what a chunk waits for.
			bool Stood = false;
		};
		struct StandingBatch {
			uint64_t Individual = 0;
			scene::FoliageBatch Plants;
		};

		// The woody plants or the ground cover of a chunk.
		struct Planting {
			// What was placed last, and by which rules.
			std::shared_ptr<const Generation> From;
			std::vector<PackedPlants> Packed;
			size_t Count = 0;
			uint64_t Sites = 0;
			bool Placed = false;
			// The paint may have changed since.
			bool Recheck = false;
			// The start of the work on it, or zero.
			uint64_t Job = 0;
			// Whether it is placed again although the same sites may lie there.
			bool Afresh = false;
			// Goes with the chunk. Work that starts after that has nobody left to do it for.
			std::shared_ptr<const uint64_t> Wanted;
			// Whether `Standing` is `Packed` less what was cleared.
			bool Dressed = true;
			// Whether it was dressed before, so that doing it again is an edit.
			bool Stood = false;
			// The first tick its region's field held it, or zero.
			uint64_t DrawnAt = 0;
			// What its region's field holds of it.
			std::vector<StandingBatch> Standing;
		};
		// What a chunk's trunks are made from.
		struct Stems {
			std::shared_ptr<const Generation> From;
			std::vector<PlantInstance> Plants;
		};
		struct Chunk {
			Planting Woody;
			Planting Cover;
			Stems Roots;
			// Those placed since, which take over at `RootAt` however early they came. Nothing
			// starts on the woody plants again before then.
			std::optional<Stems> Coming;
			uint64_t RootAt = 0;
			// Whether `Roots` went along with the world's origin and is off by what that rounded.
			bool Carried = false;
			// Whether the trunks are those of `Roots` less what was cleared.
			bool Rooted = true;
			std::vector<ecs::Entity> Trunks;
			bool Solid = false;
			// Of its middle, once somebody asked how far it is on round ground.
			std::optional<PlanetPlace> Foot;
			// Mean height of what stands on it, as `PlacedPlants` has it.
			float Height = 0.0f;
			bool HasHeight = false;
			// To the nearest viewer, or by the way through a mouth: over the ground, and through the air. The
			// first does not depend on what has been placed, so it decides what is
			// started first.
			float Across = 0.0f;
			float Distance = 0.0f;
			// `Across` to the nearest body, and to the nearest that can run into a trunk. No tick
			// waits for trunks that only a camera is near.
			//@{
			float Body = 0.0f;
			float Walker = 0.0f;
			//@}
			// `Across` to where a fast viewer will soon be, on round ground.
			float Soon = 1e9f;
		};
		// A chunk in the order they are worked on.
		struct ChunkPlace {
			// Whether no body is near its trunks. Those come after all that one is near.
			bool Apart = false;
			// Over the ground: to the nearest viewer, and where a body is near to that.
			float Near = 0.0f;
			ChunkKey Key;
			// In `Chunks`, which moves none of its own.
			Chunk *Held = nullptr;
		};
		struct Region {
			ecs::Entity Field;
			// Whether the field holds what its chunks stand.
			bool Stale = false;
			// Whether what changed stood there before, which shows at once wherever it is.
			bool Edited = false;
			// Plants a limit kept out of the picture, and those in it.
			size_t Undrawn = 0;
			size_t Plants = 0;
			size_t Batches = 0;
			// Whether the world had no field left for it.
			bool Refused = false;
		};
		// The trees of a tile, by the generation they were placed for.
		struct Stand {
			std::shared_ptr<const Generation> From;
			std::shared_ptr<const TilePlants> Plants;
			// Whether they stand where the chunks' trunks do, to the bit.
			bool Fine = true;
		};
		struct Tile {
			std::optional<Stand> Standing;
			// Placed, and waiting for its individuals. The old trees stand until then.
			std::optional<Stand> Next;
			// The ground may have changed since.
			bool Recheck = false;
			bool Working = false;
			// Whether its grove's field holds its trees.
			bool Shown = false;
			// To the nearest viewer, over the ground.
			float Across = 0.0f;
		};
		struct TilePlace {
			float Across = 0.0f;
			ChunkKey Key;
			// In `Tiles`, which moves none of its own.
			LayerStream::Tile *Tile = nullptr;
		};

		float Reach(VegetationRole role) const;
		// Brings `FarOff` up to the rules of now.
		void TendWoods(VegetationRole role);
		// @return False when the ground is cut another way than before, so that all was taken down
		//         and nothing more is to be done in this tick.
		bool Refit(
			ecs::Store &store,
			FieldPool &pool,
			VegetationRole role,
			const VegetationLayer &wanted,
			uint64_t species
		);
		// Where the field of a square of `1 << shift` chunks stands.
		core::Vector3 FrameOf(ChunkKey key, int shift) const;
		// Whether a clearing may reach into such a square.
		bool Reaches(const VegetationClearing &clearing, ChunkKey key, int shift) const;
		// Finds where on round ground everybody is.
		void LookFrom(std::span<const core::Vector3> bodies, std::span<const core::Vector3> viewers);
		// Appends the squares within `reach` of a place, in no order that is told.
		void AppendNear(const core::Vector3 &place, float reach, int shift, std::vector<ChunkKey> &out) const;
		// Metres from the nearest of some eyes to a square of `1 << shift` chunks on round ground.
		//
		// @param foot   Of its middle.
		// @param height Of what stands there over the zero height, or null while nobody knows.
		float AwayFrom(
			std::span<const RoundEye> eyes,
			ChunkKey key,
			int shift,
			const PlanetPlace &foot,
			const float *height = nullptr
		) const;
		// The same by the ways through mouths, and far more than any reach where there is none.
		float
		AwayThrough(ChunkKey key, int shift, const PlanetPlace &foot, const float *height = nullptr) const;
		// Appends the squares within `reach` of way through mouths.
		void AppendThrough(float reach, int shift, std::vector<ChunkKey> &out) const;
		void RecheckIn(const core::AABB &box);
		void CarryOver(const Generation &before);
		void WatchPaint(ecs::Store &store);
		void WatchDigging(ecs::Store &store);
		void WatchClearings(ecs::Store &store);
		void MarkCleared(const VegetationClearing &clearing);
		// Whether a viewer went so far that chunks may have come into reach, and not only
		// changed their distance.
		bool Outgrown(
			VegetationRole role, std::span<const core::Vector3> bodies, std::span<const core::Vector3> viewers
		) const;
		void Survey(
			ecs::Store &store,
			VegetationRole role,
			std::span<const core::Vector3> bodies,
			std::span<const core::Vector3> viewers,
			std::span<const core::Vector3> ahead,
			std::span<const core::Vector3> farAhead
		);
		void SurveyNear(
			uint64_t tick,
			VegetationRole role,
			std::span<const core::Vector3> bodies,
			std::span<const core::Vector3> viewers
		);
		void Measure(
			ChunkKey key,
			Chunk &chunk,
			std::span<const core::Vector3> bodies,
			std::span<const core::Vector3> viewers
		) const;
		// Of `Measure`, which also looks again once the height of a chunk is known.
		float DistanceOf(ChunkKey key, const Chunk &chunk, std::span<const core::Vector3> viewers) const;
		static ChunkPlace PlaceOfChunk(ChunkKey key, Chunk &chunk);
		static bool Sooner(const ChunkPlace &a, const ChunkPlace &b);
		void Hasten(Chunk &chunk, uint64_t tick) const;

		bool CoverWanted(const Chunk &chunk, VegetationRole role) const;
		bool SolidWanted(const Chunk &chunk) const;
		uint64_t RootsDue(uint64_t tick, float body) const;
		// Whether somebody may run into the trunks of a chunk, so that a tick waits for them.
		static bool Walked(const Chunk &chunk);
		// Whether a trunk is due that waits for some of the batch.
		bool Overdue(const Batch &batch, uint64_t tick) const;

		void Work(ecs::Store &store, FieldPool &pool, VegetationRole role, const VegetationBudget &budget);
		// The paint as it was when a tick began its work, whichever tick a worker reads
		// it in. No ground for a layer that names no mask.
		struct PaintHeld {
			std::shared_ptr<const scene::ScatterGround> Ground;
			std::vector<ecs::Entity> Moving;
		};
		// The sites chunks share while they are placed, and what they were gathered from.
		struct SitesHeld {
			std::shared_ptr<const Generation> From;
			std::shared_ptr<const PaintHeld> Paint;
			std::shared_ptr<const scene::TerrainVolume> Volume;
			std::shared_ptr<SharedSites> Sites;
		};
		// Those for the ground and the rules as they are now.
		const std::shared_ptr<SharedSites> &SitesFor(const std::shared_ptr<const PaintHeld> &paint);
		// The ground as it is now, unless `held` has it already.
		void HoldPaint(ecs::Store &store, std::shared_ptr<const PaintHeld> &held);
		static bool OnPaint(const PaintHeld &paint, const PlacementArea &area);
		// Settles a part of a chunk no ground of the layer lies under.
		void LeaveBare(Chunk &chunk, Planting &planting) const;
		static void Settle(
			Chunk &chunk,
			Planting &planting,
			const std::shared_ptr<const Generation> &from,
			PlacedPlants placed
		);
		void StartPlacing(
			ChunkKey key,
			Chunk &chunk,
			VegetationRole role,
			const std::shared_ptr<const PaintHeld> &paint,
			Batch *woody,
			Batch *cover
		);
		bool Dress(Batch &batch, ChunkKey key, Planting &planting, size_t &individuals);
		bool Raise(
			Batch &batch,
			const std::shared_ptr<const Generation> &from,
			std::span<const PackedPlants> plants,
			size_t &individuals,
			bool canopy = true
		);
		void Root(ecs::Store &store, Chunk &chunk, bool solid);
		bool Holds(uint64_t tick, float across, const Region *region) const;
		void FillRegions(ecs::Store &store, FieldPool &pool, size_t room);
		void FillRegion(ecs::Store &store, FieldPool &pool, size_t room, ChunkKey key, Region &region);
		void PublishRegion(
			ecs::Store &store,
			FieldPool &pool,
			size_t room,
			const core::Vector3 &frame,
			std::vector<scene::FoliageBatch> batches,
			Region &region
		);

		void Publish(ecs::Store &store, FieldPool &pool);
		void PublishBatch(ecs::Store &store, FieldPool &pool, Batch &batch);
		void PublishPlaced(PlaceJob &job);
		void PublishGrown(ecs::Store &store, FieldPool &pool, IndividualJob &job);

		void Fell(ChunkKey key, Planting &planting);
		void Uproot(ecs::Store &store, Chunk &chunk);
		void DropUnused(ecs::Store &store, FieldPool &pool, size_t idleBytes);
		static size_t LevelAt(const Individual &individual, float distance);

		// The far trees, in `FarTrees.cpp`.
		//@{
		bool Current(const Tile &tile) const;
		// Whether a tile is so near that its trees must be the chunks'.
		bool FineWanted(const Tile &tile) const;
		// Whether the canopy trees of a chunk are drawn by its tile.
		bool Shown(ChunkKey chunk) const;
		void SurveyRing(
			VegetationRole role, std::span<const core::Vector3> viewers, std::span<const core::Vector3> ahead
		);
		void WorkRing(
			ecs::Store &store,
			std::shared_ptr<const PaintHeld> &paint,
			Batch &loose,
			size_t &individuals,
			size_t &plants
		);
		void StartTile(ChunkKey key, Tile &tile, const std::shared_ptr<const PaintHeld> &paint);
		void PublishRing();
		void LetGo(Tile &tile);
		void FellTile(ChunkKey key, Tile &tile);
		void Show(ChunkKey key, Tile &tile, bool shown);
		void FillGroves(ecs::Store &store, FieldPool &pool, size_t room);
		void FillGrove(
			ecs::Store &store,
			FieldPool &pool,
			size_t room,
			ChunkKey key,
			Region &grove,
			std::span<const TilePlace> tiles
		);
		void MarkGroves(const VegetationClearing &clearing);
		void ClearRing(ecs::Store &store, FieldPool &pool);
		void CountRing(VegetationStats &stats) const;
		//@}

		ecs::Entity Layer;
		// arch-waiver ecs-copy: what the standing chunks were grown from. Comparing it
		// with the row tells which of them a change reaches.
		VegetationLayer Settings;
		// arch-waiver ecs-copy: the clearings standing chunks already obey, compared
		// the same way.
		VegetationClearings Clearings;
		// What `ClearedPlaces` made of them last, and whether they changed since.
		std::vector<scene::ClearedPlace> Cleared;
		bool ClearedStale = false;
		uint64_t Species = 0;
		uint64_t GroundSignature = 0;
		std::shared_ptr<const Generation> Now;
		// The generation individuals were last pruned for.
		std::shared_ptr<const Generation> Pruned;
		PaintWatch Paint;
		// What was dug from and heaped on smooth ground, as chunks last heard of it.
		std::shared_ptr<const scene::TerrainVolume> Dug;
		// Empty once nothing waits.
		SitesHeld Shared;

		std::map<ChunkKey, Chunk> Chunks;
		// Nearest first, over the ground, and those whose trunks a body can reach before
		// the ones that are only looked at.
		std::vector<ChunkPlace> Order;
		// How many of them, from the first, a viewer may be near before the next whole survey.
		size_t Close = 0;
		std::vector<core::Vector3> Seen;
		// The viewers and the bodies on round ground.
		std::vector<RoundEye> Eyes;
		std::vector<RoundEye> BodyEyes;
		// Those of the bodies that can run into a trunk, and where the fast viewers will soon be.
		//@{
		std::vector<RoundEye> Walkers;
		std::vector<RoundEye> AheadEyes;
		// The places of `Through`.
		std::vector<RoundEye> ThroughEyes;
		//@}
		// As the last step was told, for the surveys. How far `Ahead` is from who looks.
		//@{
		size_t Cameras = 0;
		std::vector<core::Vector3> Ahead;
		float Lead = 0.0f;
		std::vector<scene::ViewThrough> Through;
		//@}
		// Who and what the last whole survey was for.
		std::vector<core::Vector3> Reached;
		std::vector<core::Vector3> ReachedBodies;
		std::vector<scene::ViewThrough> ReachedThrough;
		std::optional<VegetationRole> ReachedAs;
		uint64_t Serials = 0;
		// No first trunks stand before this tick.
		uint64_t Opens = 0;
		std::map<uint64_t, Individual> Individuals;
		// The tick the next of them has been without a plant for long enough.
		static constexpr uint64_t NEVER = ~uint64_t{0};
		uint64_t IdleUntil = NEVER;
		// When `Generation::Stands` is let go of.
		uint64_t StandsUntil = NEVER;
		std::set<uint64_t> Growing;
		// By the region of a chunk.
		std::map<ChunkKey, Region> Regions;
		bool RegionsStale = false;
		// As `Woods` gives it, and the rules and the distance it was made for.
		//@{
		std::shared_ptr<const scene::FarWoods> FarOff;
		uint64_t FarOffRules = 0;
		PlantReach FarOffReach;
		//@}
		// Makes the next of them.
		std::unique_ptr<Batch> FarOffComing;
		// Whether regions far away wait whose chunks came or went, and until which tick.
		bool RegionsHeld = false;
		uint64_t HeldUntil = 0;
		// Whether some region found no field left.
		bool Short = false;
		// Woody placements, and everything else.
		Batches Timed;
		Batches Loose;

		// The far trees. Empty unless the layer has a `FarDistance`.
		//@{
		std::map<ChunkKey, Tile> Tiles;
		// Nearest first.
		std::vector<TilePlace> TileOrder;
		// By the grove of a tile.
		std::map<ChunkKey, Region> Groves;
		bool GrovesStale = false;
		// Whether some grove found no field left.
		bool GrovesShort = false;
		// Tiles in work, one a batch.
		Batches Ring;
		// What the tiles were last looked over for.
		std::vector<core::Vector3> RingSeen;
		std::vector<scene::ViewThrough> RingThrough;
		float RingReach = 0.0f;
		size_t RingWaiting = 0;
		// Whether some tile may have to be started or stood.
		bool RingDue = false;
		Meter PlacingFar;
		//@}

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
