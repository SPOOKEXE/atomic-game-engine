#pragma once

// What the World Streaming panel reads from a world and the edits it makes to
// one. Reading never writes, and every edit is recorded so undo and team edit
// carry it. Only declarations and authored properties are edited: residency,
// rings and demand are what a running world reports, never what is saved.
//
// @tier client

#include <engine/core/Name.hpp>
#include <engine/core/types/AABB.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/scene/streaming/PortalInterest.hpp>
#include <engine/scene/streaming/StreamingRegions.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/world/CellGrid.hpp>
#include <engine/world/Universe.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <span>
#include <string>
#include <vector>

namespace engine::ecs {
	class Store;
}
namespace engine::game {
	struct CellBakeReport;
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
		// What stands in for it: `cell`, `cell, block`, `by hand` or `-`.
		std::string Proxy;
	};

	// One `StreamingRegion`, as the panel lists it.
	struct StreamingRegionRow {
		engine::ecs::Entity Instance;
		std::string Name;
		engine::scene::StreamingRegion Settings;
		engine::world::CellVolume Volume;
		// Whether anything asks for it now, in a running world.
		bool Asked = false;
		// Players in it.
		uint32_t Players = 0;
	};

	// Every region that counts, by number. Those that do not are in
	// `ValidateStreaming`.
	std::vector<StreamingRegionRow> ReadStreamingRegions(const engine::ecs::Store &store);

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
	// twice or past the limit, content with no cell, cells a published world
	// would need baked, wormholes that lead nowhere, regions that do not count, and
	// spawns or content farther apart than one world origin serves.
	//
	// @param worldExists Whether a wormhole may name that world. Empty asks
	//                    nobody.
	// @param contentExists Whether the content store has a file a baked proxy
	//                      needs. Empty asks nobody.
	std::vector<std::string> ValidateStreaming(
		engine::ecs::Store &store,
		const std::function<bool(engine::core::Name)> &worldExists = {},
		const std::function<bool(std::string_view)> &contentExists = {}
	);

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

	// What `ResizeStreamingCells` did.
	struct ResizedCells {
		// Cells declared before and after. Both zero when nothing changed.
		size_t Before = 0;
		size_t After = 0;
		// Whether a cell had a bundle, and whether one had a baked proxy. None has
		// either after, so bake again.
		bool WasBaked = false;
		bool HadProxies = false;
		// Why it was refused, or empty. The world is then as it was.
		std::string Refused;
	};

	// Splits every cell in eight by halving `CellSize`, or merges them eight to
	// one by doubling it: the grid is even, so cells are not cut one at a time.
	//
	// Baked proxies are of the old cells, so they go. Otherwise
	// a cell's policy, simulation, priority and placeholder go to all eight it
	// becomes, so a split and a merge give back what was there. A merge of cells
	// that were set differently is refused. Every change is recorded.
	ResizedCells ResizeStreamingCells(
		engine::ecs::Store &store, engine::world::WorldId world, bool split, CommandLog &commands
	);

	// Points a reference property at `target` as an author would, and records it.
	//
	// @return False when it does already or will not.
	bool PointRecorded(
		engine::ecs::Store &store,
		engine::world::WorldId world,
		engine::ecs::Entity instance,
		std::string_view property,
		engine::ecs::Entity target,
		const char *description,
		CommandLog &commands
	);

	// What of a streamed world an edit viewport draws. Nothing of it is saved.
	enum class StandInPreview : uint8_t {
		// What is in the cells.
		Cells,
		// What stands in for each cell, and nothing that is in it.
		Near,
		// What stands in for each block of cells, or for a cell in none.
		Far,
	};
	void ShowStandIns(engine::ecs::Store &store, StandInPreview preview);

	// What a bake found in a cell, against the bundle its row names.
	enum class CellBakeState : uint8_t {
		// The bundle is what the world holds.
		Same,
		// The world holds something else.
		Edited,
		// There was no bundle.
		New,
		// There is a bundle and nothing in the cell.
		Emptied,
		// No bundle can be made. The last good one stays.
		Refused,
	};
	const char *Describe(CellBakeState state);

	// One cell's answer, and why it was refused.
	struct CellBakeNote {
		CellBakeState State = CellBakeState::Same;
		std::string Why;
	};

	// Compares a bake with the rows it has not been written to yet.
	std::map<engine::world::CellCoordinate, CellBakeNote>
	CompareBake(const engine::ecs::Store &store, const engine::game::CellBakeReport &report);

	// The cells a panel keeps running because somebody is editing what is in
	// them.
	struct EditedCells {
		// The world the leases are in, by `Store::Identity`.
		uint64_t World = 0;
		// The cells, sorted, and the lease of each.
		std::vector<engine::world::CellCoordinate> Cells;
		std::vector<uint32_t> Leases;
		// The tick they are taken again at.
		uint64_t RenewTick = 0;

		// Cells held at once.
		static constexpr size_t MAXIMUM = 16;
	};

	// In a running world whose cells may rest, leases the home cells and groups of
	// what is selected, so none is put to rest or stored under an edit. Gives back the
	// leases of cells nothing selected is in. Does nothing to an edit world,
	// which holds every cell.
	void HoldEditedCells(
		engine::ecs::Store &store, std::span<const engine::ecs::Entity> selection, EditedCells &held
	);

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

	// What the far sides of wormholes add to what a player standing at each of
	// some places wants.
	struct StreamingPortalCost {
		// Places looked at.
		size_t Points = 0;
		// Mouths that lead into this world, and into another, whose cells are
		// that world's to count.
		uint32_t Mouths = 0;
		uint32_t OtherWorlds = 0;
		// The most of each at any one place. `Deepest` is mouths seen through in
		// a row, `Cycles` sights that came back to a mouth already followed, and
		// `Clipped` far sides past `scene::PORTAL_INTEREST_VIEWS`.
		engine::scene::PortalClosure Worst;
		// The most cells wanted, and the most cells and instances that are
		// wanted only because of a wormhole.
		uint32_t PeakCells = 0;
		uint32_t PeakExtraCells = 0;
		uint32_t PeakExtraInstances = 0;
		// Where that was.
		engine::core::Vector3 Where;
	};

	// Who asks for cells, for the overlay: in a running world everybody the host
	// counts (players, leases and windows), and in an edit world a player
	// standing at `eye`, with the far sides of the wormholes each can see.
	std::vector<engine::world::InterestSource>
	StreamingSourcesOf(const engine::ecs::Store &store, bool running, const engine::core::Vector3 &eye);

	// Asks what a client and the host would, without moving anything. A path
	// longer than `PORTAL_POINTS` is looked at evenly.
	StreamingPortalCost
	PreviewPortalCost(const engine::ecs::Store &store, std::span<const engine::core::Vector3> path);
	inline constexpr size_t PORTAL_POINTS = 256;
}
