#pragma once

// What one world has streamed in around whoever looks at it: its cells, its ground
// and its plants. The World Streaming panel shows it for each world of a play.
//
// @tier client

#include <cstddef>
#include <cstdint>

namespace engine::ecs {
	class Store;
}

namespace studio {
	struct WorldActivity {
		// Players and cameras that things are streamed round.
		size_t Viewers = 0;

		// Whether the world is cut into cells, and how far from a viewer one is loaded,
		// kept and simulated, in metres.
		//@{
		bool Partitioned = false;
		float LoadRange = 0.0f;
		float LeaveRange = 0.0f;
		float SimulationRange = 0.0f;
		//@}

		// Cells declared, and those with something in this world now.
		uint32_t Cells = 0;
		uint32_t CellsHere = 0;
		// From `CellResidency`: on their way, and refused.
		uint32_t CellsLoading = 0;
		uint32_t CellsFailed = 0;
		// From `CellActivities`, which only a host whose cells may rest has.
		uint32_t CellsRunning = 0;
		uint32_t CellsResting = 0;
		uint32_t CellsStored = 0;

		// Whether there is generated ground, how far it is drawn in metres, the squares of
		// it that bodies stand on, and the regions somebody edited.
		//@{
		bool Ground = false;
		float GroundRange = 0.0f;
		size_t GroundSquares = 0;
		size_t GroundEdits = 0;
		//@}

		// Of every vegetation layer together, see `vegetation::VegetationStats`.
		//@{
		size_t PlantLayers = 0;
		size_t PlantChunks = 0;
		size_t PlantChunksWaiting = 0;
		size_t Trees = 0;
		size_t GroundPlants = 0;
		uint64_t PlantBytes = 0;
		// The farthest any layer grows, in metres.
		float PlantRange = 0.0f;
		//@}
	};

	// Changes nothing. Walks every chunk of plants, so ask a few times a second and
	// not every frame.
	WorldActivity ReadWorldActivity(engine::ecs::Store &store);
}
