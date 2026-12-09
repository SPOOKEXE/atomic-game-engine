// Keeping a world ticking when nobody is in it.
//
// **The point of this component is that a host cannot work the answer out.** A
// server sees players and an editor sees players and viewports; neither can see
// that an NPC is halfway along a route or that a round timer has forty seconds
// left. So what is asserted here is the shape of the claim rather than any
// policy - the policy is `world::DecideLifecycle` and has its own suite.
//
// The case worth having is the last one: a claim dies with the entity that made
// it. That is the whole reason this is a component rather than a flag on the
// world, and it is the half that would be a leak rather than a gap.

#include <engine/ecs/Store.hpp>
#include <engine/scene/Awake.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.scene.awake")
TEST_DEPENDS("engine.scene.part")

using engine::core::Name;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;
using engine::scene::AwakeWorld;
using engine::scene::HoldsWorldAwake;
using engine::scene::KeepWorldAwake;
using engine::scene::LetWorldSleep;
using engine::scene::MakePart;
using engine::scene::PartDesc;
using engine::scene::WorldIsHeldAwake;

namespace awake_test {
	void Ready() {
		engine::scene::RegisterSceneClasses();
		engine::scene::RegisterSceneComponents();
	}
}

TEST_CASE("a world is held awake while any live entity claims it, and says why", "[scene][awake]") {
	awake_test::Ready();

	Store store("awake.claims");
	engine::scene::InstallServices(store);
	const Entity first = MakePart(store, PartDesc{});
	const Entity second = MakePart(store, PartDesc{});

	// The shape every game that never uses this has.
	CHECK_FALSE(WorldIsHeldAwake(store));

	// A dead entity cannot claim, and withdrawing a claim nobody made is not an
	// error, so a script tidying up need not remember whether it claimed.
	CHECK_FALSE(KeepWorldAwake(store, NULL_ENTITY, Name("nothing")));
	LetWorldSleep(store, first);
	CHECK_FALSE(WorldIsHeldAwake(store));

	// The reason comes back, because the question asked of a world that will
	// not sleep is what is holding it up.
	REQUIRE(KeepWorldAwake(store, first, Name("patrol")));
	CHECK(HoldsWorldAwake(store, first));
	Name reason;
	CHECK(WorldIsHeldAwake(store, &reason));
	CHECK(reason == Name("patrol"));

	// Restating replaces rather than stacks, so a script may say it every tick.
	REQUIRE(KeepWorldAwake(store, first, Name("returning")));
	REQUIRE(WorldIsHeldAwake(store, &reason));
	CHECK(reason == Name("returning"));

	// One of several claims is enough; the last going releases the world.
	REQUIRE(KeepWorldAwake(store, second, Name("restock")));
	LetWorldSleep(store, first);
	CHECK(WorldIsHeldAwake(store));
	LetWorldSleep(store, second);
	CHECK_FALSE(WorldIsHeldAwake(store));

	// A claim dies with the entity that made it. A flag on the world would
	// outlive whatever set it, and the code that would have cleared it is the
	// code that no longer runs.
	REQUIRE(KeepWorldAwake(store, second, Name("patrol")));
	store.DestroyInstance(second);
	CHECK_FALSE(store.Alive(second));
	CHECK_FALSE(WorldIsHeldAwake(store));
}

