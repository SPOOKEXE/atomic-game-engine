#pragma once

// What the World Streaming panel reads from a world and the edits it makes to
// one. Reading never writes, and every edit is recorded so undo and team edit
// carry it. Only declarations and authored properties are edited: residency,
// rings and demand are what a running world reports, never what is saved.
//
// @tier client

#include <engine/core/types/AABB.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/world/CellGrid.hpp>
#include <engine/world/Universe.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace studio {
	class CommandLog;

	// One declared cell, as the panel's table shows it.
	struct StreamingCellRow {
		// Its `StreamingCell` instance.
		engine::ecs::Entity Row;
		// Its canonical name.
		std::string Name;
		engine::scene::StreamingCellDeclaration Declaration;
		// Its box in the world.
		engine::core::AABB Bounds;
		// Subtrees whose home it is, and the instances in them.
		uint32_t Members = 0;
		uint32_t Instances = 0;
		// What a running world says about it. `Live` is false in an edit world.
		bool Live = false;
		engine::scene::CellResidency Residency;
		// `Running`, `Resting` or `Stored`, or empty when it always runs.
		std::string Ring;
	};

	// How many cells are in each state, for the counters line.
	struct StreamingCounters {
		uint32_t Declared = 0;
		uint32_t Baked = 0;
		uint32_t AlwaysLoaded = 0;
		// Subtrees with a home cell, and those that stay with the world.
		uint32_t Members = 0;
		uint32_t Unplaced = 0;
		// From `CellResidency`, when the world runs.
		uint32_t Requested = 0;
		uint32_t Preparing = 0;
		uint32_t Active = 0;
		uint32_t Cooling = 0;
		uint32_t Failed = 0;
		uint32_t Pinned = 0;
		// From `CellActivities`, when cells may rest.
		uint32_t Running = 0;
		uint32_t Resting = 0;
		uint32_t Stored = 0;
		// Bytes of baked or live content the residency rows report.
		uint64_t Bytes = 0;
	};

	// Every declared cell in name order, and the counts over them.
	void ReadStreamingCells(
		const engine::ecs::Store &store, std::vector<StreamingCellRow> &rows, StreamingCounters &counters
	);

	// What is wrong with a world's streaming, one line each. Empty when nothing
	// is. Looks at settings that contradict each other, cells that are declared
	// twice or past the limit, content with no cell, and cells a published
	// world would need baked.
	std::vector<std::string> ValidateStreaming(const engine::ecs::Store &store);

	// Assigns every subtree its cell, declares a `StreamingCell` for each
	// occupied one and removes the empty ones nobody set anything on, as
	// `scene::DeclareCells` does, recording each instance made or removed.
	//
	// @return Cells declared and removed, or zero for both when nothing changed.
	struct DeclaredCells {
		size_t Declared = 0;
		size_t Removed = 0;
	};
	DeclaredCells
	DeclareStreamingCells(engine::ecs::Store &store, engine::world::WorldId world, CommandLog &commands);

	// Sets `StreamingMode` to `AlwaysLoaded` on each instance, recording each
	// write, and assigns the cells again.
	//
	// @return Instances changed.
	size_t MoveToAlwaysLoaded(
		engine::ecs::Store &store,
		engine::world::WorldId world,
		std::span<const engine::ecs::Entity> instances,
		CommandLog &commands
	);

	// The roots of the subtrees whose home is `cell`, for a selection.
	std::vector<engine::ecs::Entity>
	CellMembersOf(const engine::ecs::Store &store, const engine::world::CellCoordinate &cell);

	// What walking a path would ask of the world: at each point, the cells
	// within `StreamingRange` and the instances in them.
	struct StreamingBudget {
		// Points of the path.
		size_t Points = 0;
		// The most cells and instances wanted at one point.
		uint32_t PeakCells = 0;
		uint32_t PeakInstances = 0;
		// Points that wanted more than `MaximumActiveCells`.
		uint32_t OverCells = 0;
		// Distinct cells the whole path touched.
		uint32_t Touched = 0;
		// Cells that would load between two points, at most.
		uint32_t PeakArrivals = 0;
	};
	StreamingBudget
	SimulateStreamingBudget(const engine::ecs::Store &store, std::span<const engine::core::Vector3> path);
}
