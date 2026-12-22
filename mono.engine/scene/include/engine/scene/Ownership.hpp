#pragma once

// Who simulates a body.
//
// The server, unless a `NetworkOwner` says otherwise - which is the default a
// world gets by attaching nothing at all, and the reason ownership costs an
// entirely server-owned game one archetype nobody visits.
//
// **A body is owned with everything enabled joints and welds hold it to.** A car
// whose wheels answered to two machines would be pulled apart by them, so
// `SetNetworkOwner` hands over the whole constrained assembly or nothing, and
// the reclaim keeps it whole while joints come and go.
//
// The server goes on simulating an owned body. What ownership grants is that the
// owner may send the body's state, which a host checks with
// `physics::OwnedStateGuard` before it stands.
//
// @tier L7 · shared

#include <engine/ecs/Entity.hpp>

#include <cstddef>
#include <utility>
#include <vector>

namespace engine::ecs {
	class Scheduler;
	class Store;
}

namespace engine::scene {

	// The most bodies one player can be handed with one part. A larger assembly
	// is refused whole.
	inline constexpr size_t MAXIMUM_OWNED_ASSEMBLY = 512;

	// Every simulated part that enabled joints and welds hold to `part`, directly
	// or through others, with `part` itself, in id order. An anchored part holds
	// things up without joining them.
	//
	// @param store The world.
	// @param part  Any part. One that is not simulated is in no assembly.
	// @return The parts, or nothing.
	std::vector<ecs::Entity> ConstrainedAssembly(ecs::Store &store, ecs::Entity part);

	// One owned assembly.
	struct OwnedAssembly {
		// The `Player` instance.
		ecs::Entity Player;
		// Its simulated parts, in id order.
		std::vector<ecs::Entity> Parts;
		// The pairs of those parts a joint or weld holds together.
		std::vector<std::pair<ecs::Entity, ecs::Entity>> Links;
	};

	// Every assembly a player owns, ordered by its first part. Costs nothing
	// while nobody owns anything.
	std::vector<OwnedAssembly> OwnedAssemblies(ecs::Store &store);

	// Hands a body and everything it is held to (`ConstrainedAssembly`) to a
	// player, or back to the server.
	//
	// **Passing a null entity removes the component rather than storing one.**
	// Absent and "owned by nobody" would be two spellings of the same state, and
	// the first thing to go wrong with two spellings is a query that checks one.
	//
	// **An anchored part cannot be handed over, and that is what ownership is
	// for.** Ownership answers who runs the physics; an anchored part carries
	// no `RigidBody` at all - `scene::MakePart` says anchored decides presence
	// rather than setting a flag - so there is no simulation to hand anybody.
	// Accepting it would be a field that reads as live and moves nothing, and
	// the owner would have no way to tell.
	//
	// The test is therefore the presence of a `RigidBody` rather than a class
	// check, which also refuses the other cases with nothing to simulate: a
	// `Folder`, a service, a `Model`.
	//
	// @param store    The world.
	// @param instance What to hand over.
	// @param player   The `Player` instance that will simulate it, or
	//                 `ecs::NULL_ENTITY` to give it back to the server.
	// @return `false` when `player` is neither null nor a live `Player`, when
	//         `instance` has no body to simulate, or when its assembly is larger
	//         than `MAXIMUM_OWNED_ASSEMBLY` - in which case nothing was written. A caller with a script
	//         behind it should raise; a caller without one should not pretend it worked.
	bool SetNetworkOwner(ecs::Store &store, ecs::Entity instance, ecs::Entity player);

	// Who simulates `instance`.
	//
	// @param store    The world.
	// @param instance The thing being asked about.
	// @return The owning `Player`, or `ecs::NULL_ENTITY` for the server - which
	//         is also the answer for an instance that has never been assigned.
	ecs::Entity NetworkOwnerOf(const ecs::Store &store, ecs::Entity instance);

	// Gives back everything nobody can simulate any more.
	//
	// It also keeps assemblies whole. What gets joined to an owned body becomes
	// its owner's, and one that now holds bodies of two players, or has grown past
	// `MAXIMUM_OWNED_ASSEMBLY`, is the server's again.
	//
	// Two cases of the first, and they are the same sentence from either end.
	//
	// **A player leaving must not leave bodies owned by a hole.** An `Entity`
	// carries a generation, so a destroyed player's handle does not silently
	// become whoever is created next - but it does stop being alive, and an
	// owner that is not alive is an entity nothing will ever simulate. Reverting
	// to the server is the only answer that leaves the world running.
	//
	// **And a body that has been anchored is the server's again.** Anchoring
	// removes the `RigidBody`, so the owner has nothing left to run; leaving the
	// component on would keep a client authorised to write the transform of
	// something the world has just declared immovable, which is the one thing
	// anchoring it was for. A script that anchors a part it handed out does not
	// have to remember to take it back.
	//
	// Cheap on the shape every game actually has: it visits `NetworkOwner` rows,
	// and a game that hands nothing to anybody has none.
	//
	// @param store The world.
	void ReclaimAbandonedOwnership(ecs::Store &store);

	// Adds `ReclaimAbandonedOwnership` to a world as `scene.ownership`.
	//
	// `Phase::PreSimulation`, so a body whose owner left this tick is the
	// server's again *before* anything simulates it rather than one tick after.
	// It is also structural - it removes a component - and PreSimulation is
	// where this engine puts structural work.
	//
	// **On the authority, not on a replica.** Who owns what is the host's answer
	// and it crosses the wire like any other `scene.` component, so a client
	// running this would delete a row the next delta puts straight back - a
	// disagreement every tick between two machines that are not disagreeing.
	//
	// @param scheduler The scheduler to add to.
	void RegisterOwnershipSystem(ecs::Scheduler &scheduler);
}
