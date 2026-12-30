#pragma once

// Grows a world's vegetation layers around whoever is looking.
//
// Each layer is divided into square chunks. Those near a viewer are placed on a
// worker and drawn when it is done. Their trunks stand at a tick that follows from
// where the bodies are, so what one bumps into after a tick does not depend on how
// many workers there are. A chunk is placed
// again only when its layer, its species or the paint under it changes.
//
// What is seen of a layer is `scene::FoliageField`s of batched instances, one
// batch for each individual grown, and the renderer picks the level of each plant
// for each view. A server grows none of it: it keeps the trunks near its
// characters as colliders.
//
// Everything made here is runtime-local: never saved, never replicated.
//
// @tier L8 · shared

#include <engine/core/Name.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/vegetation/Layer.hpp>
#include <engine/vegetation/Placement.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace engine::ecs {
	class Scheduler;
	class Store;
}

namespace engine::vegetation {

	// Side of a chunk, in metres.
	inline constexpr float CHUNK_EXTENT = 16.0f;

	// The most chunks one layer keeps, nearest first.
	inline constexpr size_t MAXIMUM_LAYER_CHUNKS = 2048;

	// The same for the squares of its far trees: a little more than one viewer needs
	// for the furthest `FarDistance`.
	inline constexpr size_t MAXIMUM_LAYER_TILES = 4096;

	// How far from a viewer trunks are solid. A body is always well inside it.
	inline constexpr float TRUNK_DISTANCE = 56.0f;

	// Ticks between starting on a chunk under a body and its trunks. Fixed, so they stand
	// on the same tick however fast the machine is. The first trunks of a chunk further off
	// have half a tick more for each metre.
	inline constexpr uint64_t PUBLISH_TICKS = 4;

	// The same for a layer that had no chunks, whose whole surroundings start at once. It is no
	// later than the trunks at `TRUNK_DISTANCE`, so a body that comes to a layer notices none
	// of it.
	inline constexpr uint64_t FIRST_TICKS = 30;

	// What a machine makes of its layers.
	enum class VegetationRole : uint8_t {
		// Plants to look at, and trunks.
		Presented,
		// Trunks only: a server, which draws nothing.
		Colliders,
	};

	// The most work one layer starts in one tick.
	struct VegetationBudget {
		// Chunks placed anew on the workers, woods and cover counted apart.
		size_t Chunks = 6;
		// Individuals growing at once, each at every level.
		size_t Individuals = 4;
		// Placed plants copied into batches. One chunk is always finished.
		size_t Plants = 16384;
		// The most foliage fields all layers of the world stand. Under what the
		// renderer draws, which leaves room for authored ones.
		size_t Fields = 3072;
		// On a planet, host bytes of the individuals kept for a while after their last plant went.
		// Over it those longest without one go at once.
		size_t IdleBytes = size_t{64} << 20;
	};

	// Which plant a runtime part stands for. On every instance streaming makes.
	struct VegetationRow {
		ecs::Entity Layer;
		// `PlantInstance::Key` for a plant and its trunk, zero for shared rows.
		uint64_t Key = 0;
	};

	// Totals of one layer.
	struct VegetationStats {
		size_t Chunks = 0;
		// Chunks not yet as they should be: unplaced, stale or in work.
		size_t Waiting = 0;
		// Squares of far trees, those still waiting counted above.
		size_t Tiles = 0;
		// How many of them were placed here since the layer came. Worlds of one process that
		// stand the same wood share the rest.
		size_t TilesPlaced = 0;
		// Metres over the ground from a viewer to the nearest of those squares whose trees are not
		// drawn yet. Zero when all are.
		float NearestMissing = 0.0f;
		// Trees, shrubs and logs standing, and ground cover.
		size_t Trees = 0;
		size_t GroundPlants = 0;
		size_t Trunks = 0;
		// Different individuals grown.
		size_t Individuals = 0;
		// Foliage fields and the batches in them.
		size_t Fields = 0;
		size_t Batches = 0;
		// Plants a limit of `FoliageField` or of the budget kept from being drawn.
		size_t Undrawn = 0;
		// Triangles of every plant at the level its chunk's distance asks for,
		// before a view leaves any out.
		size_t Triangles = 0;
		// Host memory of the individuals' meshes, and of placed plants.
		size_t MeshBytes = 0;
		size_t PlantBytes = 0;
		// Worker milliseconds of the last part of a chunk placed, and the mean.
		double LastPlaceMilliseconds = 0.0;
		double MeanPlaceMilliseconds = 0.0;
		// The mean of a square of far trees.
		double MeanTileMilliseconds = 0.0;
		// Worker milliseconds of the last individual grown, and the mean.
		double LastGrowMilliseconds = 0.0;
		double MeanGrowMilliseconds = 0.0;
	};

	// Runs one tick of every layer. The systems call it; a test may.
	void StreamVegetation(ecs::Store &store, VegetationRole role, const VegetationBudget &budget = {});

	// Who looks at a world without being in it: the panels of an editor on a server it
	// plays. Resource: local, set by the host.
	//
	// A world that has it draws plants round these eyes and no others, and stands
	// trunks round its viewers alone, so what a body can touch does not depend on who
	// watches. Without an eye it grows what a server does.
	struct VegetationOnlookers {
		std::vector<core::Vector3> Eyes;

		bool operator==(const VegetationOnlookers &) const = default;
	};

	// Sets them, for a world whose layers are `Presented`. Costs nothing when it says
	// what is already so.
	void SetVegetationOnlookers(ecs::Store &store, VegetationOnlookers onlookers);

	// The longest `TrailSeconds` of the layers whose plants give way. A machine that draws none
	// has no species that say so.
	float TrailSecondsOf(ecs::Store &store);

	// Runs `StreamVegetation` in `PreSimulation`, before trunks are read by
	// physics, and `scene::StepTrample` after it.
	void RegisterVegetationSystem(ecs::Scheduler &scheduler, VegetationRole role);

	// What a layer has grown here. Zeros for a layer nothing has streamed.
	VegetationStats StatsOf(const ecs::Store &store, ecs::Entity layer);

	// Places every chunk of a layer again, or of every layer when it is null.
	void RefreshVegetation(ecs::Store &store, ecs::Entity layer = ecs::NULL_ENTITY);

	// Something that happened to a layer.
	struct VegetationEvent {
		enum class Kind : uint8_t {
			// Plants were taken within `Radius` of `Position`.
			Cleared,
			// Plants there may grow back.
			Restored,
			// Everything near the viewers stands as it should.
			Grown,
		};
		uint64_t Sequence = 0;
		Kind What = Kind::Cleared;
		ecs::Entity Layer;
		core::Vector3 Position;
		float Radius = 0.0f;
	};

	// The sequence the next event gets.
	uint64_t NextVegetationEvent(const ecs::Store &store);

	// Events at or after `cursor`, oldest first, moving `cursor` past them. A
	// reader that falls more than 512 behind misses the oldest.
	std::vector<VegetationEvent> TakeVegetationEvents(const ecs::Store &store, uint64_t &cursor);

	// One plant near a point.
	struct PlantNear {
		ecs::Entity Layer;
		std::string Species;
		PlantInstance Plant;
		// Metres, at this plant's age and scale.
		float Height = 0.0f;
		float Distance = 0.0f;
	};

	// The farthest `PlantsNear` looks.
	inline constexpr float MAXIMUM_QUERY_RADIUS = 64.0f;

	// Every plant with its root within `radius` of `centre`, nearest first.
	//
	// Works the plants out from the layers and the paint, so the answer is the
	// same on a server and a client, and does not depend on what is streamed.
	//
	// @param layer  One layer, or null for all.
	// @param ground Whether grass, flowers and other ground cover count.
	std::vector<PlantNear> PlantsNear(
		ecs::Store &store,
		const core::Vector3 &centre,
		float radius,
		ecs::Entity layer = ecs::NULL_ENTITY,
		bool ground = true
	);

	// `PlantsNear` of what this machine has grown round its viewers, for questions asked all
	// the time: nothing is worked out again. What is not placed yet or out of reach is
	// missing, a layer watched by nobody has no ground cover, and the cover has no `Key`.
	std::vector<PlantNear> StandingPlantsNear(
		const ecs::Store &store,
		const core::Vector3 &centre,
		float radius,
		ecs::Entity layer = ecs::NULL_ENTITY,
		bool ground = true
	);

	// The climate a layer has at a place, standing on ground with that normal.
	ClimateSample ClimateAt(
		const ecs::Store &store,
		ecs::Entity layer,
		const core::Vector3 &position,
		const core::Vector3 &normal = {0.0f, 1.0f, 0.0f}
	);

	// The colour of a layer's ground cover there, for ground that should match.
	core::Color3 GroundColourAt(
		const ecs::Store &store,
		ecs::Entity layer,
		const core::Vector3 &position,
		const core::Vector3 &normal = {0.0f, 1.0f, 0.0f}
	);

	// Moves stored positions when the world's origin moves.
	void ShiftVegetation(ecs::Store &store, const core::Vector3 &delta);
}
