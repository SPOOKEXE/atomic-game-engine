// What a body's motion becomes when its time runs slower, stops and goes on, and what gravity
// gives it meanwhile. Who gets which rate is `engine.physics.bodyrates`.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/BodyRate.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/environment/GravityController.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.scene.bodyrate");
TEST_TIER("fast");

using namespace engine;
using namespace engine::scene;
using Catch::Approx;
using core::Vector3;
using ecs::Entity;

namespace {
	Entity Crate(ecs::Store &store, const Motion &motion) {
		PartDesc desc;
		desc.Simulated = true;
		const Entity made = MakePart(store, desc);
		store.SetParent(made, WorkspaceOf(store));
		store.Set(made, motion);
		return made;
	}
}

TEST_CASE("a motion turns with its rate and a held one waits", "[bodyrate]") {
	ecs::Store store("rates");
	(void)InstallServices(store);
	const Entity body = Crate(store, {{4.0f, 0.0f, 0.0f}, {0.0f, 2.0f, 0.0f}});
	CHECK_FALSE(AnyBodyRate(store));
	SetBodyRate(store, body, 1.0f);
	CHECK_FALSE(AnyBodyRate(store));

	SetBodyRate(store, body, 0.25f);
	CHECK(BodyRateOf(store, body) == 0.25f);
	CHECK(store.Get<Motion>(body)->Linear.X == 1.0f);
	CHECK(OwnMotionOf(store, body).Linear.X == 4.0f);
	CHECK_FALSE(PushHeld(store, body, {1.0f, 0.0f, 0.0f}, {}));

	SetBodyRate(store, body, 0.0f);
	CHECK(store.Get<Motion>(body)->Linear == Vector3{});
	CHECK(OwnMotionOf(store, body).Angular.Y == 2.0f);
	CHECK(PushHeld(store, body, {0.0f, 3.0f, 0.0f}, {}));
	CHECK(store.Get<Motion>(body)->Linear == Vector3{});
	// A blow without end is cut, and what it was going at before stays.
	CHECK(PushHeld(store, body, {0.0f, 0.0f, 1.0e6f}, {}));
	CHECK(OwnMotionOf(store, body).Linear.Magnitude() == Approx(MAXIMUM_KEPT_SPEED));

	SetBodyRate(store, body, 0.5f);
	CHECK(store.Get<Motion>(body)->Linear.Magnitude() == Approx(0.5f * MAXIMUM_KEPT_SPEED));
	CHECK(store.Get<BodyRate>(body)->HeldLinear == Vector3{});
	SetBodyRate(store, body, 1.0f);
	CHECK_FALSE(store.Has<BodyRate>(body));
	CHECK(store.Get<Motion>(body)->Linear.Magnitude() == Approx(MAXIMUM_KEPT_SPEED));

	// One with no motion loses its row, and nothing comes of it.
	SetBodyRate(store, body, 0.5f);
	store.Remove<Motion>(body);
	SetBodyRate(store, body, 0.5f);
	CHECK_FALSE(store.Has<BodyRate>(body));
}

TEST_CASE("momentum gained in slow time leaves with a body, unless its volume says no", "[bodyrate]") {
	ecs::Store store("rates");
	(void)InstallServices(store);
	for (const bool keeps : {true, false}) {
		const Entity body = Crate(store, {});
		SetBodyRate(store, body, 0.25f, keeps);
		store.Set(body, Motion{{4.0f, 0.0f, 0.0f}, {}});
		// It is outside by now, so what says no is the volume it was in.
		SetBodyRate(store, body, 1.0f, true);
		CHECK(store.Get<Motion>(body)->Linear.X == (keeps ? 16.0f : 4.0f));
	}
	// Never faster than a claim may be, however slow time was.
	const Entity body = Crate(store, {});
	SetBodyRate(store, body, 1.0f / 50.0f);
	store.Set(body, Motion{{10.0f, 0.0f, 0.0f}, {}});
	SetBodyRate(store, body, 1.0f);
	CHECK(store.Get<Motion>(body)->Linear.X == Approx(MAXIMUM_KEPT_SPEED));
}

TEST_CASE("gravity pulls for own seconds and is seen at the own rate", "[bodyrate][gravity]") {
	ecs::Store store("rates");
	(void)InstallServices(store);
	PrepareGravity(store);
	ecs::Scheduler systems;
	RegisterGravitySystem(systems);
	const Entity even = Crate(store, {}), slow = Crate(store, {}), held = Crate(store, {});
	const Entity own = Crate(store, {});
	const Entity controller =
		store.CreateInstance(ecs::Classes::Find(core::Name("GravityController")), "way");
	store.SetParent(controller, own);
	GravityController row;
	row.Direction = {1.0f, 0.0f, 0.0f};
	row.Strength = 10.0f;
	store.Set(controller, row);
	SetBodyRate(store, slow, 0.25f);
	SetBodyRate(store, own, 0.25f);
	SetBodyRate(store, held, 0.0f);
	store.AdvanceTick(0.1f);
	systems.RunPhases(store, ecs::Phase::PreSimulation, ecs::Phase::PreSimulation);
	CHECK(store.Get<Motion>(even)->Linear.Y == Approx(-0.981f));
	CHECK(store.Get<Motion>(slow)->Linear.Y == Approx(-0.981f / 16.0f));
	CHECK(store.Get<Motion>(own)->Linear.X == Approx(1.0f / 16.0f));
	CHECK(store.Get<Motion>(held)->Linear == Vector3{});
	TakeBackWeight(store);
	CHECK(store.Get<Motion>(slow)->Linear.Y == Approx(0.0f).margin(1e-6));
}
