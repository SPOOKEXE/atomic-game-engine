#pragma once

// Regions a script asked to keep loaded, and what streaming tells scripts back.
//
// A lease is a row with an owner and an expiry, never an owning pointer: a
// script that dies without releasing one loses it when it runs out.
//
// @tier L7 · shared

#include <engine/core/Name.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/scene/streaming/StreamingEventCursor.hpp>
#include <engine/world/CellDemand.hpp>
#include <engine/world/CellState.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {

	// The longest a lease may ask for, in seconds.
	inline constexpr float MAXIMUM_LEASE_SECONDS = 600.0f;
	// The furthest a leased box may reach from its middle on one axis, in metres.
	inline constexpr float MAXIMUM_LEASE_HALF_EXTENT = 4'096.0f;
	// Leases one owner may hold.
	inline constexpr size_t MAXIMUM_LEASES_PER_OWNER = 32;
	// Leases one world may hold.
	inline constexpr size_t MAXIMUM_LEASES = 512;

	// One region somebody asked to keep loaded.
	struct StreamingLease {
		// Names the lease to whoever took it. Never zero, never used twice.
		uint32_t Id = 0;
		// The player it is for, or null for the world itself.
		ecs::Entity Owner;
		// Middle of the region.
		core::Vector3 Centre;
		// Half its size.
		core::Vector3 HalfExtent;
		// The class its cells are served with.
		world::CellPriority Class = world::CellPriority::Speculative;
		// What it is wanted for.
		world::CellNeed Needs = world::CellNeed::Presentation;
		// The last tick it counts.
		uint64_t ExpiryTick = 0;
		// What the script called it, for a diagnostic.
		core::Name Purpose;
		// The number of a region it keeps loaded whatever that says itself, or
		// zero for none.
		uint32_t Region = 0;
	};

	// Resource: every live lease, by id.
	struct StreamingLeases {
		// The leases, oldest first.
		std::vector<StreamingLease> Leases;
		// The id the next one gets.
		uint32_t Next = 1;
	};

	// Takes a lease.
	//
	// @param seconds How long it lasts, clamped to `MAXIMUM_LEASE_SECONDS`.
	// @return Its id, or zero when the region is not finite or too large, the
	//         time is not positive, or the owner holds as many as it may.
	uint32_t TakeStreamingLease(ecs::Store &store, StreamingLease lease, float seconds);

	// Gives a lease back.
	//
	// @return False when `owner` holds no lease with that id.
	bool ReleaseStreamingLease(ecs::Store &store, uint32_t id, ecs::Entity owner);

	// Drops leases that ran out and those of players who left.
	void ExpireStreamingLeases(ecs::Store &store);

	// Appends the live leases of one owner, or of everybody when `owner` is null
	// and `everybody` is set.
	void AppendLeaseInterest(
		const ecs::Store &store, ecs::Entity owner, bool everybody, std::vector<world::InterestSource> &out
	);

	// What happened to a cell, in the order a script hears about it.
	enum class StreamingEventKind : uint8_t {
		Deactivated,
		Activated,
		Failed,
		// The authority stopped simulating it. See `CellSimulation.hpp`.
		Suspended,
		// The authority simulates it again.
		Resumed,
		// A player's character went into a region, or out of it. See
		// `StreamingRegions.hpp`.
		PlayerEnteredRegion,
		PlayerLeftRegion,
		// A group somebody wants is all here.
		RegionReady,
		// Nobody wants a group any more, so it goes after the grace time.
		RegionLeaving,
	};

	// One thing that happened at a publication barrier.
	struct StreamingEvent {
		// The cell. A region's own for what happened to a region.
		world::CellCoordinate Coordinate;
		// What happened.
		StreamingEventKind Kind = StreamingEventKind::Activated;
		// Why, for a failure.
		world::CellFailure Failure = world::CellFailure::None;
		// The cell's revision after it happened.
		uint64_t Revision = 0;
		// Ticks it stood still, when an `OfflineAdvance` cell resumed. Zero for
		// any other, which is owed nothing.
		uint64_t Away = 0;
		// The `StreamingRegion` it is about, when it is about one. Null once that
		// is gone.
		ecs::Entity Region{};
		// The player, when it is about one.
		ecs::Entity Player{};
	};

	// How long a resumed `OfflineAdvance` cell stood still, in seconds of
	// simulation. Zero for any other cell.
	double SecondsAway(const ecs::Store &store, const StreamingEvent &event);

	// Resource: what the last barriers did, read by each script runtime with a
	// cursor. Never saved.
	struct StreamingEvents {
		// Events kept for a reader that has fallen behind.
		static constexpr size_t MAXIMUM_LOG = 4'096;

		// The kept events, oldest first.
		std::vector<StreamingEvent> Log;
		// How many events came before the first one kept.
		uint64_t Base = 0;
		// Whether the last barrier had to let a wanted cell wait for a budget.
		bool UnderPressure = false;
		// Moves each time `UnderPressure` does.
		uint32_t PressureChanges = 0;
	};

	// Adds one barrier's events, already in cell name order, and drops the oldest
	// past the limit.
	void PublishStreamingEvents(ecs::Store &store, std::vector<StreamingEvent> events, bool underPressure);

	// What one reader had not seen.
	struct StreamingNews {
		// The events, oldest first.
		std::vector<StreamingEvent> Events;
		// Whether a budget keeps wanted cells out, when that has changed.
		std::optional<bool> UnderPressure;
	};

	// Everything since the reader's last look. Moves the cursor.
	StreamingNews TakeStreamingNews(const ecs::Store &store, StreamingEventCursor &cursor);

	// The components above. Called by `RegisterStreamingComponents`.
	void RegisterStreamingLeaseComponents();
}
