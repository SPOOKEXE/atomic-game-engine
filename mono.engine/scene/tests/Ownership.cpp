// Who simulates a body, and the one case that has a correct answer today.
//
// **Nothing reads ownership yet, so most of what could be asserted here would
// be asserting a plan.** What is real is the shape - absent means the server, a
// null hands it back, a non-`Player` is refused - and the reclaim, which is the
// half that would be a bug rather than a gap the day the rest lands: a body
// owned by a player who left is owned by a dead entity, and an owner nothing can
// resolve is a body nothing will ever simulate.
//
// The reclaim is therefore tested against a *destroyed* player rather than a
// stale handle. Those are different failures - `Entity` carries a generation, so
// a stale handle is already safe - and it is the first one that happens when
// somebody disconnects.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Ownership.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.scene.ownership")
TEST_DEPENDS("engine.scene.services")
TEST_DEPENDS("engine.scene.part")

using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;
using engine::scene::AddPlayer;
using engine::scene::InstallServices;
using engine::scene::MakePart;
using engine::scene::NetworkOwner;
using engine::scene::NetworkOwnerOf;
using engine::scene::PartDesc;
using engine::scene::ReclaimAbandonedOwnership;
using engine::scene::SetNetworkOwner;

namespace ownership_test {
	void Ready() {
		engine::scene::RegisterSceneClasses();
		engine::scene::RegisterSceneComponents();
	}

	// A simulated part. A default `PartDesc` is static, and `SetNetworkOwner`
	// refuses a static part on purpose: there is nothing to simulate.
	engine::scene::PartDesc Dynamic() {
		engine::scene::PartDesc desc;
		desc.Simulated = true;
		return desc;
	}
}

TEST_CASE(
	"a moving body is the server's until handed to a player, and handing back clears it", "[scene][ownership]"
) {
	ownership_test::Ready();

	Store store("ownership.assign");
	InstallServices(store);
	const Entity part = MakePart(store, ownership_test::Dynamic());
	const Entity player = AddPlayer(store, "Ada");
	REQUIRE(player != NULL_ENTITY);

	// Absent is the server, which keeps ownership free for a game that never
	// uses it.
	CHECK_FALSE(store.Has<NetworkOwner>(part));
	CHECK(NetworkOwnerOf(store, part) == NULL_ENTITY);

	REQUIRE(SetNetworkOwner(store, part, player));
	CHECK(NetworkOwnerOf(store, part) == player);

	// A null owner removes the component rather than storing a hole, so absent
	// and "owned by nobody" are one state a query need not check twice.
	REQUIRE(SetNetworkOwner(store, part, NULL_ENTITY));
	CHECK_FALSE(store.Has<NetworkOwner>(part));
	CHECK(NetworkOwnerOf(store, part) == NULL_ENTITY);

	// Something that is not a player is refused and nothing is written: the
	// reclaim only fires for an owner that was alive, so this one would never
	// be cleared.
	const Entity other = MakePart(store, ownership_test::Dynamic());
	CHECK_FALSE(SetNetworkOwner(store, part, other));
	CHECK_FALSE(store.Has<NetworkOwner>(part));
}

TEST_CASE(
	"an anchored part cannot be handed over, and anchoring takes an owned one back", "[scene][ownership]"
) {
	// Ownership is about who simulates a body, so a part the world will not
	// move has nothing to hand over.
	ownership_test::Ready();

	Store store("ownership.anchored");
	InstallServices(store);
	const Entity player = AddPlayer(store, "Ada");

	const Entity fixed = MakePart(store, PartDesc{});
	REQUIRE_FALSE(store.Has<engine::scene::Simulated>(fixed));
	REQUIRE(store.Get<engine::scene::RigidBody>(fixed) != nullptr);
	CHECK_FALSE(SetNetworkOwner(store, fixed, player));
	CHECK(NetworkOwnerOf(store, fixed) == NULL_ENTITY);
	// Giving it back is always legal, whatever order a script tidied up in.
	CHECK(SetNetworkOwner(store, fixed, NULL_ENTITY));

	// Anchoring an owned body, as the property does it: leaving the owner on
	// would keep a client authorised to write the transform of something the
	// world has just declared immovable.
	const Entity part = MakePart(store, ownership_test::Dynamic());
	REQUIRE(SetNetworkOwner(store, part, player));
	store.Remove<engine::scene::Simulated>(part);
	store.Remove<engine::scene::Motion>(part);
	ReclaimAbandonedOwnership(store);
	CHECK(NetworkOwnerOf(store, part) == NULL_ENTITY);
}

TEST_CASE(
	"a body comes back to the server when its owner leaves, before anything simulates", "[scene][ownership]"
) {
	ownership_test::Ready();

	engine::ecs::Scheduler scheduler;
	engine::scene::RegisterOwnershipSystem(scheduler);

	Store store("ownership.reclaim");
	InstallServices(store);
	const Entity part = MakePart(store, ownership_test::Dynamic());
	const Entity player = AddPlayer(store, "Ada");
	REQUIRE(SetNetworkOwner(store, part, player));

	// Nothing to reclaim while the player is here: the walk looks at liveness.
	ReclaimAbandonedOwnership(store);
	CHECK(NetworkOwnerOf(store, part) == player);

	// A player leaving is not told what it owned, so the row survives the
	// destroy and the next `PreSimulation` clears it. Run through the
	// scheduler, because the phase is the claim: reclaimed in
	// `PostSimulation`, the body would have been simulated once by nobody.
	store.DestroyInstance(player);
	REQUIRE_FALSE(store.Alive(player));
	CHECK(store.Has<NetworkOwner>(part));
	scheduler.RunPhases(store, engine::ecs::Phase::PreSimulation, engine::ecs::Phase::PreSimulation);
	CHECK_FALSE(store.Has<NetworkOwner>(part));
	CHECK(NetworkOwnerOf(store, part) == NULL_ENTITY);
}
