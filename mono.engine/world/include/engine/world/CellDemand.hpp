#pragma once

// Which cells are wanted right now, by whom and in what order.
//
// A product fills in `InterestSource` rows before the streaming barrier and the
// resolver turns them into one sorted demand list. Nothing here knows what a
// camera or a player is, and nothing here calls back into the caller while it
// walks cells. The same rows give the same list whatever order they came in.
//
// A cell's position in the declaration list is its rank by name, so a tie ends
// on the name without comparing text.
//
// @tier L4 · shared

#include <engine/core/Name.hpp>
#include <engine/world/CellGrid.hpp>

#include <cstdint>
#include <limits>
#include <span>
#include <vector>

namespace engine::world {

	// When a declared cell is loaded at all.
	enum class CellPolicy : uint8_t {
		// Loaded while something is interested in it. Simulation sees it only
		// on the authority, which holds every cell.
		Streamed,
		// Loaded from the start and never evicted.
		AlwaysLoaded,
		// Scenery. A client may build it from its own bundle, and nothing the
		// simulation reads may be in it.
		PresentationOnly,
	};

	// Returns a stable, human-readable name for a policy.
	const char *Describe(CellPolicy policy);

	// What the authority does with a cell that nothing is near. Being near is a
	// distance to whoever plays the world, never a frame rate or a clock.
	enum class CellSimulation : uint8_t {
		// Whatever the world says. For a world, the same as `AlwaysSimulate`.
		Automatic,
		// It runs like the rest of the world.
		AlwaysSimulate,
		// It stands still and stays loaded, and goes on from where it stopped.
		SuspendWhenEmpty,
		// As above, and nobody in range at all takes it out of the world until
		// somebody is. It comes back as it left, and is gone when the world ends.
		UnloadWhenEmpty,
		// As above, and `CellResumed` tells the game how long it was away, so it
		// can work out what would have happened.
		OfflineAdvance,
	};

	// Returns a stable, human-readable name for a simulation policy.
	const char *Describe(CellSimulation simulation);

	// Who is asking for a cell. One demand can have several reasons.
	enum class InterestKind : uint8_t {
		AlwaysLoaded,
		Character,
		Travel,
		Portal,
		Script,
		Camera,
		Audio,
		StudioPreview,
	};

	// Returns a stable, human-readable name for a source kind.
	const char *Describe(InterestKind kind);

	// What a source needs a cell for. A camera asks for presentation and never
	// wakes simulation by doing it.
	enum class CellNeed : uint8_t {
		None = 0,
		Simulation = 1u << 0,
		Replication = 1u << 1,
		Collision = 1u << 2,
		Navigation = 1u << 3,
		Audio = 1u << 4,
		Presentation = 1u << 5,
	};

	// Joins two sets of needs.
	constexpr CellNeed operator|(CellNeed left, CellNeed right) {
		return static_cast<CellNeed>(static_cast<uint8_t>(left) | static_cast<uint8_t>(right));
	}

	// Whether `needs` holds any of `wanted`.
	constexpr bool Includes(CellNeed needs, CellNeed wanted) {
		return (static_cast<uint8_t>(needs) & static_cast<uint8_t>(wanted)) != 0;
	}

	// What is served first. A class always outranks the distance inside another.
	enum class CellPriority : uint8_t {
		JoinCritical,
		Gameplay,
		Travel,
		NearSafety,
		PortalView,
		CameraVisible,
		Audible,
		Speculative,
	};

	// Returns a stable, human-readable name for a priority class.
	const char *Describe(CellPriority priority);

	// One named reason to want the cells around a place.
	struct InterestSource {
		// Stable name, for ordering and for a diagnostic.
		core::Name Name;
		// Who is asking.
		InterestKind Kind = InterestKind::Camera;
		// What the cells are wanted for.
		CellNeed Needs = CellNeed::Presentation;
		// The class of a cell in range and not near.
		CellPriority Class = CellPriority::CameraVisible;
		// Middle of the volume distances are measured from.
		core::Vector3 Position;
		// Half the size of that volume. Zero is a point.
		core::Vector3 HalfExtent;
		// Metres a second, for lookahead. The caller bounds it.
		core::Vector3 Velocity;
		// How far ahead `Velocity` is followed, in seconds.
		float HorizonSeconds = 0.0f;
		// Cells this close are wanted at `NearSafety` whatever `Class` says.
		float NearRange = 0.0f;
		// A cell starts being wanted at this distance.
		float EnterRange = 0.0f;
		// A cell already wanted stays wanted to this distance.
		float LeaveRange = 0.0f;
		// Unit view direction. Only read when `ConeCosine` is above minus one.
		core::Vector3 Forward;
		// Cosine of the half angle of the view cone. Cells outside it fall to
		// `Speculative`.
		float ConeCosine = -1.0f;
		// The last tick this source counts on.
		uint64_t ExpiryTick = std::numeric_limits<uint64_t>::max();
	};

	// A cell wanted for a reason that is not a distance, such as a policy or the
	// far side of a portal.
	struct DirectDemand {
		// Position in the declaration list.
		uint32_t Cell = 0;
		// Who is asking.
		InterestKind Kind = InterestKind::AlwaysLoaded;
		// What it is wanted for.
		CellNeed Needs = CellNeed::Presentation;
		// What it is served with.
		CellPriority Class = CellPriority::JoinCritical;
		// Stands in for a distance when ordering inside the class.
		float Distance = 0.0f;
	};

	// What the resolver reads about one declared cell.
	struct DeclaredCell {
		// Where it is.
		CellCoordinate Coordinate;
		// Whether it is always loaded.
		CellPolicy Policy = CellPolicy::Streamed;
		// Authored nudge inside the class. Larger goes first.
		float PriorityBias = 0.0f;
	};

	// One wanted cell.
	struct CellDemand {
		// Position in the declaration list.
		uint32_t Cell = 0;
		// Everything any source needs it for.
		CellNeed Needs = CellNeed::None;
		// The most urgent class any source gave it.
		CellPriority Class = CellPriority::Speculative;
		// Metres to the nearest source of that class.
		float Distance = 0.0f;
		// Authored nudge, copied from the declaration.
		float PriorityBias = 0.0f;
		// One bit per `InterestKind` that asked.
		uint32_t Reasons = 0;
		// How many sources asked.
		uint16_t Sources = 0;

		// Whether a kind of source asked for this cell.
		constexpr bool HasReason(InterestKind kind) const {
			return (Reasons & (1u << static_cast<uint32_t>(kind))) != 0;
		}
	};

	// What one resolve had to leave out.
	struct DemandReport {
		// Sources over the hard limit, expired or holding a non-finite number.
		uint32_t RefusedSources = 0;
		// Sources whose range was shortened to fit `CELLS_PER_SOURCE`.
		uint32_t ClippedSources = 0;
	};

	// Turns sources into the sorted demand list.
	//
	// Holds only scratch, so one resolver serves any number of worlds in turn.
	class CellDemandResolver {
	  public:
		// Resolves one tick.
		//
		// @param grid     The world's grid.
		// @param index    Built from the same coordinates as `cells`.
		// @param cells    Every declared cell, in name order.
		// @param sources  Who is asking. Order does not matter.
		// @param direct   Cells wanted for a reason that is not a distance.
		// @param wanted   One byte per cell, non-zero when it was wanted last
		//                 tick. This is what makes `LeaveRange` hysteresis.
		// @param tick     The current tick, for expiry.
		// @param out      Cleared, then filled in service order.
		DemandReport Resolve(
			const CellGrid &grid,
			const CellIndex &index,
			std::span<const DeclaredCell> cells,
			std::span<const InterestSource> sources,
			std::span<const DirectDemand> direct,
			std::span<const uint8_t> wanted,
			uint64_t tick,
			std::vector<CellDemand> &out
		);

	  private:
		struct Slot {
			uint32_t Epoch = 0;
			uint32_t Row = 0;
		};
		CellDemand &RowFor(uint32_t cell, std::span<const DeclaredCell> cells, std::vector<CellDemand> &out);

		std::vector<Slot> Slots;
		std::vector<uint32_t> Candidates;
		std::vector<uint32_t> SourceOrder;
		uint32_t Epoch = 0;
	};

	// A cell holding something that reaches into other cells.
	struct CellReach {
		// Position in the declaration list.
		uint32_t Cell = 0;
		// Every cell its contents touch, itself included.
		CellSpan Span;
	};

	// Appends demand for cells whose contents are in range when the cells
	// themselves are not, so a mountain is loaded by whoever can see any of it.
	//
	// @param grid    The world's grid.
	// @param reaches The cells that hold something larger than they are.
	// @param sources Who is asking.
	// @param wanted  As for `CellDemandResolver::Resolve`.
	// @param tick    The current tick, for expiry.
	// @param out     Appended to, for `CellDemandResolver::Resolve`.
	void AppendReachDemand(
		const CellGrid &grid,
		std::span<const CellReach> reaches,
		std::span<const InterestSource> sources,
		std::span<const uint8_t> wanted,
		uint64_t tick,
		std::vector<DirectDemand> &out
	);

	// Why a cell may be let go, cheapest loss first.
	enum class EvictionClass : uint8_t {
		// Failed or superseded staged work.
		Superseded,
		// Never wanted by anything but lookahead.
		Speculative,
		// Scenery whose grace has run out.
		Presentation,
		// Anything else whose grace has run out.
		Cooled,
	};

	// One cell that could be let go.
	struct EvictionCandidate {
		// Position in the declaration list.
		uint32_t Cell = 0;
		// What it would cost to lose it.
		EvictionClass Class = EvictionClass::Cooled;
		// The last tick anything wanted it.
		uint64_t LastDemandedTick = 0;
		// What loading it again would cost, in bundle bytes.
		uint64_t RebuildBytes = 0;
		// What letting it go frees.
		uint64_t Bytes = 0;
	};

	// Sorts candidates into the order they are let go.
	void SortEvictions(std::span<EvictionCandidate> candidates);
}
