#pragma once

// Grows a world's vegetation layers around whoever is looking.
//
// Each layer is divided into square chunks. Those near a viewer are placed on a
// worker and published at a tick fixed when the work was started, so what stands
// after a tick does not depend on how many workers there are. A chunk is placed
// again only when its layer, its species or the paint under it changes.
//
// Trees and shrubs are ordinary mesh parts that share one mesh ladder for each
// grown individual, and the renderer picks the level for each view. Ground cover
// is merged into tiles whose level follows the distance to the nearest viewer.
// A server grows neither: it keeps the trunks near its characters as colliders.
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

	// Side of a chunk, and of a tile of ground cover, in metres.
	inline constexpr float CHUNK_EXTENT = 16.0f;
	inline constexpr float TILE_EXTENT = 8.0f;

	// The most chunks one layer keeps, nearest first.
	inline constexpr size_t MAXIMUM_LAYER_CHUNKS = 2048;

	// How far from a viewer trunks are solid. A body is always well inside it.
	inline constexpr float TRUNK_DISTANCE = 56.0f;

	// Ticks between starting work and publishing it. Fixed, so the tick a chunk
	// appears on is the same however fast the machine is.
	inline constexpr uint64_t PUBLISH_TICKS = 4;

	// What a machine makes of its layers.
	enum class VegetationRole : uint8_t {
		// Plants to look at, and trunks.
		Presented,
		// Trunks only: a server, which draws nothing.
		Colliders,
	};

	// The most work one layer starts in one tick.
	struct VegetationBudget {
		// Chunks whose sites are read from the world, on the owner's thread.
		size_t Chunks = 3;
		// Tiles of ground cover meshed.
		size_t Tiles = 4;
		// Individuals grown and uploaded, at every level.
		size_t Individuals = 2;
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
		// Trees, shrubs and logs standing as parts.
		size_t Trees = 0;
		// Ground plants placed in the streamed chunks.
		size_t GroundPlants = 0;
		size_t Trunks = 0;
		// Merged ground cover in view.
		size_t Tiles = 0;
		size_t GroundTriangles = 0;
		// Host memory of merged and shared meshes.
		size_t MeshBytes = 0;
		// Different individuals grown.
		size_t Individuals = 0;
		// Worker milliseconds of the last chunk placed, and the mean.
		double LastPlaceMilliseconds = 0.0;
		double MeanPlaceMilliseconds = 0.0;
		// Worker milliseconds of the last tile meshed, and the mean.
		double LastMeshMilliseconds = 0.0;
		double MeanMeshMilliseconds = 0.0;
	};

	// Runs one tick of every layer. The systems call it; a test may.
	void StreamVegetation(ecs::Store &store, VegetationRole role, const VegetationBudget &budget = {});

	// Runs `StreamVegetation` in `PreSimulation`, before trunks are read by
	// physics.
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
