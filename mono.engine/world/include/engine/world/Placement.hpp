#pragma once

// Which host runs a world, and what happens to the world when that host dies.
//
// The other half of `Lifecycle.hpp`: that decides whether a world ticks, this
// decides where. Both are a policy taken out of the program that applies it, so
// the rule can be tested without starting a process and cannot differ between
// two callers.
//
// **The decision, not the move.** `Driver::PlaceWorlds` gathers the facts,
// asks, and then grants the world to the host that was named. Nothing here
// knows what a process or a socket is.
//
// @tier L4 · shared

#include <engine/core/Name.hpp>
#include <engine/world/Enums.hpp>

#include <cstdint>
#include <span>

namespace engine::world {

	// How long a world must have run on a host before losing that host stops
	// counting against the world.
	//
	// A world that takes its host down does it soon after it starts, because
	// whatever crashed once is still in it. A host lost after a minute is
	// taken as the machine's fault.
	inline constexpr double SETTLED_SECONDS = 60.0;

	// How many hosts in a row a world may lose before it is held down.
	inline constexpr uint32_t DEFAULT_LOSS_LIMIT = 3;

	// What a driver knows about one host when it looks for somewhere to put a
	// world.
	struct PlacementHost {
		// What the host is called. Settles a tie, by its text.
		core::Name Name;

		// How many worlds it offered to hold.
		uint32_t Capacity = 1;

		// How many it holds now.
		uint32_t Worlds = 0;

		// Whether one of them asked to be alone.
		bool Exclusive = false;

		// What its last tick cost, in milliseconds.
		float Milliseconds = 0.0f;
	};

	// What a driver knows about the world it is placing.
	struct PlacementInputs {
		// Whether the world may share an address space.
		Isolation IsolationLevel = Isolation::Shared;

		// Hosts it has lost in a row without settling on one.
		uint32_t Losses = 0;

		// How many of those are allowed.
		uint32_t LossLimit = DEFAULT_LOSS_LIMIT;

		// Whether the driver may start a host on its own machine.
		bool CanSpawn = false;
	};

	// What to do with a world that has no host.
	enum class PlacementAction : uint8_t {
		// Grant it to `Placement::Host`.
		Place,

		// No running host has room. Start one on this machine.
		Spawn,

		// Nothing can take it now. Ask again when a host joins.
		Wait,

		// It has lost too many hosts in a row. Leave it down, because the next
		// one would go the same way and take its neighbours with it.
		HoldDown,
	};

	// The answer, and the host it names.
	struct Placement {
		// What to do.
		PlacementAction Action = PlacementAction::Wait;

		// The host to grant the world to. Set only for `Place`.
		core::Name Host;
	};

	// Returns a stable, human-readable name for a placement action.
	//
	// @param action The action to name.
	// @return A view valid for the lifetime of the process.
	const char *Describe(PlacementAction action);

	// Picks a host for one world.
	//
	// The host with the largest free share of its capacity wins, then the one
	// with the cheapest last tick, then the first by name. A `Dedicated` world
	// takes only an empty host. A world that has just lost a host goes to an
	// empty one when there is one, so that if it is the cause it takes nobody
	// with it the next time.
	//
	// @param world What is known about the world.
	// @param hosts The hosts that are running and have not refused it.
	// @return What to do.
	Placement DecidePlacement(const PlacementInputs &world, std::span<const PlacementHost> hosts);

	// Counts the loss of the host a world was on.
	//
	// @param losses      Hosts it had already lost in a row.
	// @param heldSeconds How long it ran on the one that died.
	// @return The new count, which starts again at one after a settled run.
	uint32_t CountHostLoss(uint32_t losses, double heldSeconds);
}
