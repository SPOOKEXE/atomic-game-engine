#pragma once

// How a world is cut into streaming cells, as authored and as it runs.
//
// `WorldStreamingService` holds the settings and one `StreamingCell` instance
// for each declared cell. Both are ordinary instances, so a game file, a
// package, replication and a team edit carry them without a path of their own.
// What a cell is doing right now is `CellResidency` on the same row, which never
// leaves the process.
//
// An authored subtree under Workspace has one home cell. It is taken from the
// subtree's pivot by `AssignCells` and is not recomputed as things move.
//
// The grid, the state machine and the demand order are `engine::world`'s. The
// loader that moves a cell through them is `game::CellStreamer`.
//
// @tier L7 · shared

#include <engine/core/Name.hpp>
#include <engine/core/types/AABB.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/ClassId.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/world/CellDemand.hpp>
#include <engine/world/CellGrid.hpp>
#include <engine/world/CellState.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {

	// On `WorldStreamingService`: how this world is streamed.
	struct StreamingSettings {
		// Cell edge on each axis, in metres. Changing it needs a new bake.
		core::Vector3 CellSize{256.0f, 256.0f, 256.0f};
		// Cells this close to a viewer are loaded first, in metres.
		float NearRange = 96.0f;
		// A cell is loaded at this distance, in metres.
		float StreamingRange = 512.0f;
		// A loaded cell is kept to this distance, in metres.
		float LeaveRange = 640.0f;
		// A cell this close to anybody is simulated, in metres. Counts for cells
		// whose simulation policy lets them rest.
		float SimulationRange = 128.0f;
		// How far an audio listener asks for cells, in metres.
		float AudioRange = 128.0f;
		// How far the middle of everybody may get from the world's origin before
		// the origin moves there, in metres. Zero leaves it to
		// `world::WorldOrigin::RebaseDistance`, or to 2,048 m in a world with a round body, and less than one
		// step counts as one. Two parts laid on each other need a gap of about 0.15 mm at 1.3 km from the
		// origin and 0.6 mm at 5 km.
		float OriginDistance = 0.0f;
		// How far ahead a moving viewer is followed, in seconds.
		float LookaheadSeconds = 1.5f;
		// How long a cell nobody wants is kept, in seconds.
		float GraceSeconds = 5.0f;
		// How long a hidden placeholder takes to appear or go, in seconds.
		float PlaceholderFade = 0.5f;
		// Beyond this far a cell's `FarPlaceholder` is shown in place of its
		// `Placeholder`, in metres.
		float FarPlaceholderRange = 2'048.0f;
		// Cells live at once, before the least wanted is let go.
		int32_t MaximumActiveCells = 4'096;
		// Cells published in one tick.
		int32_t ActivationsPerTick = 4;
		// Bytes of live cell content, in mebibytes.
		int32_t MemoryBudgetMegabytes = 1'024;
		// Bytes decoded and waiting to be published, in mebibytes.
		int32_t StagingBudgetMegabytes = 64;
		// Whether the world is streamed. Off is one always-loaded world.
		bool Enabled = false;
		// Whether viewers build `PresentationOnly` cells from their bundles. The
		// host decides it when it starts; nothing authors it.
		bool SceneryFromBundles = false;
		// What a cell that nothing is near does, unless it says so itself.
		world::CellSimulation Simulation = world::CellSimulation::Automatic;
		// Explicit padding, so a snapshot carries no unwritten bytes.
		uint8_t Reserved = 0;
		// The place this world is, which every cell name starts with. The host
		// writes it when it starts; invalid means the world's own name. A
		// client's copy of a world has a name of its own.
		core::Name Place;
	};

	// On a `StreamingCell`: one declared cell.
	struct StreamingCellDeclaration {
		// Grid position.
		world::CellCoordinate Coordinate;
		// The cells its contents touch. Written with the membership.
		world::CellSpan Reach;
		// When it is loaded.
		world::CellPolicy Policy = world::CellPolicy::Streamed;
		// What its contents do while nothing is near.
		world::CellSimulation Simulation = world::CellSimulation::Automatic;
		// Nudges it inside its priority class. Larger goes first.
		float PriorityBias = 0.0f;
		// The published bundle holding its contents, or empty before a bake.
		core::Name Bundle;
		// That bundle's content root. Zero before a bake.
		std::array<uint8_t, 32> Root{};
		// An always-loaded instance shown while the cell is not. Its parts with
		// `Visible` off fade in and out and are drawn nowhere else; the others
		// are switched.
		ecs::Entity Placeholder;
		// One that several cells share, shown instead while a viewer is past
		// `StreamingSettings::FarPlaceholderRange` and none of them is loaded.
		ecs::Entity FarPlaceholder;

		// Whether a bundle has been baked for it.
		bool IsBaked() const {
			return Bundle.IsValid() && Root != std::array<uint8_t, 32>{};
		}
	};

	// On a `StreamingCell`: what the cell is doing in this process. Never saved
	// or replicated.
	struct CellResidency {
		// Where it is in the state machine, and how many steps it has taken.
		world::CellLifecycle Life;
		// Sources wanting it this tick.
		uint32_t Demand = 0;
		// One bit per `world::InterestKind` wanting it.
		uint32_t Reasons = 0;
		// What it is wanted for.
		world::CellNeed Needs = world::CellNeed::None;
		// The class it is served with.
		world::CellPriority Class = world::CellPriority::Speculative;
		// Why the last attempt failed.
		world::CellFailure Failure = world::CellFailure::None;
		// Whether something forbids letting it go.
		bool Pinned = false;
		// Failed attempts since it last loaded.
		uint32_t Attempts = 0;
		// The first tick another attempt is allowed.
		uint64_t RetryTick = 0;
		// The last tick anything wanted it.
		uint64_t DemandedTick = 0;
		// Live instances it published.
		uint32_t Entities = 0;
		// Metres to the nearest source.
		float Distance = 0.0f;
		// Bytes of its bundle.
		uint64_t Bytes = 0;
	};

	// On the root of an authored subtree: its home cell.
	struct CellMember {
		// The cell its pivot was authored in.
		world::CellCoordinate Home;

		bool operator==(const CellMember &) const = default;
	};

	// On a member whose bounds leave its home cell: every cell they touch.
	struct CellCoverage {
		// The cells, home included.
		world::CellSpan Span;

		bool operator==(const CellCoverage &) const = default;
	};

	// What the streamer does with an authored subtree.
	enum class StreamingMode : uint8_t {
		// It belongs to the cell its pivot is in.
		Automatic,
		// It is outside every cell and is never let go.
		AlwaysLoaded,
		// It stays loaded and each child is placed on its own.
		Children,
	};

	// On an instance whose `StreamingMode` is not `Automatic`.
	struct StreamingOverride {
		// The choice.
		StreamingMode Mode = StreamingMode::Automatic;
	};

	// The world's `WorldStreamingService`, or null before `InstallServices`.
	ecs::Entity WorldStreamingServiceOf(const ecs::Store &store);

	// The world's settings with every field inside its limits, whatever wrote
	// them. Defaults, switched off, when the world has no service.
	StreamingSettings StreamingSettingsOf(const ecs::Store &store);

	// What the world's cell names start with: the same on its host and on every
	// client of it.
	std::string_view StreamedPlaceOf(const ecs::Store &store);

	// Tells clients of this world what place it is. Nothing when it has no
	// service.
	void SetStreamedPlace(ecs::Store &store, core::Name place);

	// The grid the settings describe.
	world::CellGrid StreamingGridOf(const ecs::Store &store);

	// Every declared cell of a world in canonical name order.
	//
	// Derived from the `StreamingCell` rows. Rebuild it when
	// `StreamingDeclarationVersion` moves.
	struct StreamingIndex {
		// The grid the rows were read with.
		world::CellGrid Grid;
		// The `StreamingCell` instance of each cell.
		std::vector<ecs::Entity> Rows;
		// The canonical name of each cell.
		std::vector<std::string> Names;
		// What the demand resolver reads.
		std::vector<world::DeclaredCell> Cells;
		// Cells whose contents reach outside them.
		std::vector<world::CellReach> Reaches;
		// Position by coordinate.
		world::CellIndex ByCoordinate;
		// Rows left out: a repeated coordinate, or one past the limit.
		uint32_t Refused = 0;
	};

	// Reads every declared cell.
	//
	// @param out Replaced.
	void BuildStreamingIndex(const ecs::Store &store, StreamingIndex &out);

	// Moves when a declaration or the settings are written, added or removed.
	uint64_t StreamingDeclarationVersion(const ecs::Store &store);

	// What one membership pass did.
	struct CellAssignment {
		// Subtrees with a home cell.
		size_t Members = 0;
		// Members whose bounds leave their home cell.
		size_t Covering = 0;
		// Subtrees left always loaded because they have no cell: outside the
		// grid, or covering more than `world::cell_limits::COVERAGE_CELLS`.
		size_t Unplaced = 0;
		// Cells declared because something is in them.
		size_t Declared = 0;
		// Untouched declarations removed because nothing is in them.
		size_t Removed = 0;
		// Occupied cells past `world::cell_limits::CELLS_PER_WORLD`.
		size_t Refused = 0;
	};

	// Gives every authored subtree under Workspace its home cell and coverage.
	//
	// A subtree root is the first placed instance below Workspace, below any
	// folders and below anything set to `Children`. Characters, cameras, terrain
	// and client-local instances have no home cell, and neither does anything
	// under an `AlwaysLoaded` instance.
	//
	// Runs on authored placements: once after a load, before play, and again on
	// an edit. Never on a running world's moved parts.
	CellAssignment AssignCells(ecs::Store &store);

	// Whether nobody has set anything on a declaration, so `DeclareCells` may
	// remove it while its cell is empty.
	bool IsUntouchedCell(const StreamingCellDeclaration &cell);

	// Makes the `StreamingCell` of one cell, with nothing set on it.
	//
	// @param reach The cells its contents touch, or the cell alone.
	// @return Null when the world has no service.
	ecs::Entity DeclareCell(
		ecs::Store &store,
		const world::CellCoordinate &coordinate,
		std::optional<world::CellSpan> reach = std::nullopt
	);

	// As `AssignCells`, then makes the `StreamingCell` instances match: one for
	// each occupied cell, and none for an empty one nobody has edited.
	CellAssignment DeclareCells(ecs::Store &store);

	// One subtree a client is sent, or not sent, as a whole.
	struct StreamedSubtree {
		// Its root.
		ecs::Entity Root;
		// The part that says where it has got to, or null when nothing in it has
		// a size.
		ecs::Entity Lead;
		// Where it is now.
		core::Vector3 Pivot;
		// Every cell an authored one touches, when that is more than one.
		std::optional<world::CellSpan> Coverage;
		// Whether viewers build it from a bundle, so nobody is sent it.
		bool Withheld = false;
	};

	// Every subtree that comes and goes with distance: what has a home cell,
	// what a script put in the world since, and characters. Anything else is
	// always loaded.
	//
	// @param out Replaced, in tree order.
	void CollectStreamedSubtrees(const ecs::Store &store, std::vector<StreamedSubtree> &out);

	// What an instance under Workspace, or under something that only holds others,
	// is to streaming.
	enum class StreamPlace : uint8_t {
		// Always loaded, with everything in it.
		Outside,
		// Always loaded, and each child is looked at on its own.
		Holder,
		// The root of a subtree that comes and goes.
		Root,
	};

	// What one instance is, by itself. It says nothing about what it is under:
	// Workspace holds others, and nothing inside a root or outside is asked.
	StreamPlace StreamPlaceOf(const ecs::Store &store, ecs::Entity instance);

	// Calls `body` with the root of every subtree that comes and goes, in tree
	// order. Those in a cell that is always loaded are among them.
	void EachStreamedRoot(const ecs::Store &store, const std::function<void(ecs::Entity)> &body);

	// Whether a declared cell's contents are sent otherwise than by distance: to
	// everybody, or to nobody because viewers build them from a bundle.
	bool IsStreamingException(const StreamingSettings &settings, const StreamingCellDeclaration &cell);

	// The policy of every cell that is one.
	using StreamingExceptions = std::map<world::CellCoordinate, world::CellPolicy>;

	// Those of a world, from its declarations.
	StreamingExceptions StreamingExceptionsOf(const ecs::Store &store);

	// What one subtree root is, as `CollectStreamedSubtrees` lists it, or nothing
	// when its cell is always loaded.
	std::optional<StreamedSubtree>
	StreamedSubtreeAt(const ecs::Store &store, ecs::Entity root, const StreamingExceptions &exceptions);

	// The subtree root an instance belongs to a cell through, or null when it is
	// always loaded.
	ecs::Entity CellRootOf(const ecs::Store &store, ecs::Entity instance);

	// The subtree root an instance comes and goes with: the first placed instance
	// below Workspace and its folders. Null when it is always loaded.
	ecs::Entity StreamedRootOf(const ecs::Store &store, ecs::Entity instance);

	// Where an authored subtree is held for choosing its cell: the pivot of a
	// part or a placed model, and the middle of a model still at the origin.
	core::Vector3 StreamingPivotOf(const ecs::Store &store, ecs::Entity root);

	// World bounds of everything placed in a subtree, or nothing when nothing in
	// it has a size.
	std::optional<core::AABB> SubtreeBoundsOf(const ecs::Store &store, ecs::Entity root);

	// Whether a subtree is scenery only: nothing in it collides, moves, runs or
	// is a service's business. Only these may be in a `PresentationOnly` cell.
	bool IsSceneryOnly(const ecs::Store &store, ecs::Entity root);

	struct PortalClosure;

	// Appends what the local viewer asks for: the live camera, its ears, the
	// local character, and what any of them sees or is about to reach through a
	// wormhole.
	//
	// @param preview True for a Studio viewport, whose camera is never urgent.
	// @param portals What following mouths came to, added to.
	void AppendViewerInterest(
		const ecs::Store &store,
		const StreamingSettings &settings,
		bool preview,
		std::vector<world::InterestSource> &out,
		PortalClosure *portals = nullptr
	);

	// Appends what one player's character asks for, and the same through
	// wormholes. Nothing without a body.
	void AppendCharacterInterest(
		const ecs::Store &store,
		const StreamingSettings &settings,
		ecs::Entity player,
		std::vector<world::InterestSource> &out,
		PortalClosure *portals = nullptr
	);

	// Appends the cells around the spawn of a player nobody has seen yet, which is
	// what they will need first.
	void AppendSpawnInterest(
		const ecs::Store &store,
		const StreamingSettings &settings,
		ecs::Entity player,
		std::vector<world::InterestSource> &out
	);

	// The components above. Called by `RegisterSceneComponents`.
	void RegisterStreamingComponents();

	// `StreamingCell` and the properties of both classes, and `StreamingMode` on
	// whatever can be placed. Called while the service classes are registered.
	void RegisterStreamingClasses(ecs::ClassId service);

	// The `StreamingCell` class.
	ecs::ClassId StreamingCellClass();
}
