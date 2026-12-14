#pragma once

// Which cells of a streamed world the authority simulates, and which are out of
// it altogether.
//
// Three rings around whoever plays the world. Inside `SimulationRange` a cell
// runs. Further out, one whose `StreamingCell.Simulation` lets it rests: its
// bodies, characters, animations and scripts stop where they are, and stay solid
// and visible. Past `LeaveRange` of everybody, one that may be stored is taken
// out of the world and put back, under the same handles, when somebody comes.
//
// `StepCellSimulation` decides all of it at one point of a tick from the state of
// the world, so a replay rests and wakes the same cells on the same ticks.
//
// What rests is decided for a whole subtree at a time, by the cell its moving
// part is in now, or its home cell when nothing in it moves. Subtrees that
// joints or welds connect rest and wake together.
//
// @tier L7 · server

#include <engine/ecs/Entity.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/world/CellDemand.hpp>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace engine::ecs {
	class Scheduler;
	class Store;
}

namespace engine::scene {

	// On a row that simulates and is in a resting subtree. Physics, characters,
	// animation and scripts leave such a row as it is. Saved, never replicated.
	struct Suspended {};

	// What the authority is doing with one cell.
	enum class CellRing : uint8_t {
		// Simulated.
		Running,
		// In the world and standing still.
		Resting,
		// Out of the world.
		Stored,
	};

	// Returns a stable, human-readable name for a ring.
	const char *Describe(CellRing ring);

	// One cell that does not always run.
	struct CellActivity {
		// Its grid position.
		world::CellCoordinate Coordinate;
		// Where it is.
		CellRing Ring = CellRing::Running;
		// The tick it last stopped or started running.
		uint64_t SinceTick = 0;
		// The last tick anybody was in range of it.
		uint64_t WantedTick = 0;
		// Instances taken out of the world with it.
		uint32_t Instances = 0;
		// Those instances, as `ecs::Store::Shelve` writes them. Empty unless
		// stored.
		std::vector<std::byte> Contents;
	};

	// Resource: every cell that does not always run and is declared or has
	// something in it, by coordinate. Saved, so a restored world goes on the same.
	struct CellActivities {
		// The cells, sorted by coordinate.
		std::vector<CellActivity> Cells;

		// The entry of one cell, or null.
		const CellActivity *Find(const world::CellCoordinate &cell) const;
	};

	// Ticks between two looks at who is near what.
	inline constexpr uint64_t CELL_SIMULATION_INTERVAL = 4;

	// Rests, wakes, stores and restores cells. Does nothing in a replica, and
	// wakes everything when no cell may rest.
	//
	// Runs before physics. A moving body that is about to reach a stored cell has
	// it back first, so it never falls through ground that is not there.
	//
	// @param viewed See `AppendSimulationInterest`.
	void StepCellSimulation(ecs::Store &store, bool viewed);

	// Puts every stored cell back and wakes everything. For a world about to be
	// written out as a whole.
	void WakeEveryCell(ecs::Store &store);

	// Whether anything rests right now, for a caller that would otherwise ask
	// about each of many rows.
	bool AnythingRests(ecs::Store &store);

	// What `cell` does when nobody is near, after the world's own setting.
	//
	// @param declared Its declaration, or null when it has none. Such a cell can
	//                 rest and is never stored.
	world::CellSimulation
	SimulationOf(const StreamingSettings &settings, const StreamingCellDeclaration *declared);

	// Appends everybody a cell can be near to: each player's character, or the
	// spawn of one without a body, every lease, the mouths another world looks in
	// through, and the camera of a world nobody has joined.
	//
	// @param viewed Whether somebody looks through that camera. False on a
	//               dedicated server, where it stands wherever it was authored.
	void AppendSimulationInterest(
		const ecs::Store &store,
		const StreamingSettings &settings,
		bool viewed,
		std::vector<world::InterestSource> &out
	);

	// Adds `StepCellSimulation` ahead of everything that simulates.
	//
	// @param viewed See `AppendSimulationInterest`.
	void RegisterCellSimulationSystem(ecs::Scheduler &scheduler, bool viewed);

	// The components above. Called by `RegisterStreamingComponents`.
	void RegisterCellSimulationComponents();
}
