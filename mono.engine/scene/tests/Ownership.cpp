// Who simulates a body: absent means the server, a null hands it back, only a
// live `Player` may own, a body goes with everything it is joined to, and what
// nobody can simulate any more comes back.
//
// The reclaim is tested against a *destroyed* player rather than a stale
// handle. `Entity` carries a generation, so a stale handle is already safe, and
// it is the first one that happens when somebody disconnects.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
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

TEST_CASE("a body is owned with everything it is joined to, or not at all", "[scene][ownership]") {
	using namespace engine::scene;
	ownership_test::Ready();
	Store store("ownership.assembly");
	InstallServices(store);
	const Entity ada = AddPlayer(store, "Ada"), bob = AddPlayer(store, "Bob");
	const auto body = [&] { return MakePart(store, ownership_test::Dynamic()); };
	const auto hinge = [&](Entity first, Entity second) {
		const auto attach = [&](Entity part) {
			const Entity at = store.CreateInstance(AttachmentClass(), "Attachment");
			store.SetParent(at, part);
			return at;
		};
		const Entity joint =
			store.CreateInstance(engine::ecs::Classes::Find(engine::core::Name("HingeConstraint")), "Hinge");
		Constraint row = *store.Get<Constraint>(joint);
		row.Attachment0 = attach(first);
		row.Attachment1 = attach(second);
		store.Set(joint, row);
		return joint;
	};
	const auto weld = [&](Entity first, Entity second) {
		const Entity joint = store.Create();
		store.Set(joint, WeldConstraint{first, second});
		return joint;
	};

	// A chassis with a wheel on a hinge and cargo welded on, hung from a post
	// that another car also hangs from.
	const Entity chassis = body(), wheel = body(), cargo = body(), other = body(), loose = body();
	const Entity post = MakePart(store, PartDesc{});
	hinge(chassis, wheel);
	weld(chassis, cargo);
	weld(chassis, post);
	weld(other, post);
	CHECK(ConstrainedAssembly(store, wheel) == std::vector<Entity>{chassis, wheel, cargo});
	CHECK(ConstrainedAssembly(store, loose) == std::vector<Entity>{loose});
	CHECK(ConstrainedAssembly(store, post).empty());
	CHECK(OwnedAssemblies(store).empty());

	// Any part of it will do, and nobody owns a wheel of it apart.
	REQUIRE(SetNetworkOwner(store, wheel, ada));
	for (const Entity part : {chassis, wheel, cargo})
		CHECK(NetworkOwnerOf(store, part) == ada);
	CHECK(NetworkOwnerOf(store, other) == NULL_ENTITY);
	const std::vector<OwnedAssembly> owned = OwnedAssemblies(store);
	REQUIRE(owned.size() == 1);
	CHECK(owned[0].Player == ada);
	CHECK(owned[0].Parts == std::vector<Entity>{chassis, wheel, cargo});
	CHECK(owned[0].Links.size() == 2);
	REQUIRE(SetNetworkOwner(store, cargo, bob));
	CHECK(NetworkOwnerOf(store, chassis) == bob);

	// What is hitched on later goes with it, and what comes off stays owned.
	const Entity hitch = hinge(chassis, loose);
	ReclaimAbandonedOwnership(store);
	CHECK(NetworkOwnerOf(store, loose) == bob);
	store.GetMutable<Constraint>(hitch)->Enabled = false;
	ReclaimAbandonedOwnership(store);
	CHECK(NetworkOwnerOf(store, loose) == bob);

	// Two players' bodies joined are nobody's, and giving back gives back all.
	REQUIRE(SetNetworkOwner(store, loose, ada));
	store.GetMutable<Constraint>(hitch)->Enabled = true;
	ReclaimAbandonedOwnership(store);
	for (const Entity part : {chassis, wheel, cargo, loose})
		CHECK(NetworkOwnerOf(store, part) == NULL_ENTITY);
	REQUIRE(SetNetworkOwner(store, chassis, ada));
	REQUIRE(SetNetworkOwner(store, loose, NULL_ENTITY));
	CHECK(OwnedAssemblies(store).empty());

	// An assembly past the cap is refused whole.
	Entity last = body();
	const Entity first = last;
	for (size_t at = 0; at < MAXIMUM_OWNED_ASSEMBLY; at++) {
		const Entity next = body();
		weld(last, next);
		last = next;
	}
	CHECK_FALSE(SetNetworkOwner(store, first, ada));
	CHECK(OwnedAssemblies(store).empty());
}
