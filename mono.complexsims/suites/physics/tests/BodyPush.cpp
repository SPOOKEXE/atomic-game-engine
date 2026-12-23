// The force hook: a whole welded body found and pushed as one.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/BodyMotion.hpp>
#include <engine/physics/BodyPush.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/physics/Welds.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <limits>

TEST_SUITE_ID("engine.physics.body-push")
TEST_DEPENDS("engine.physics.welds")

using namespace engine;
using Catch::Approx;

TEST_CASE("a push moves every welded part as one body and refuses what cannot move", "[physics][push]") {
	scene::RegisterSceneClasses();
	physics::RegisterPhysicsComponents();
	ecs::Store store{"push"};
	const ecs::Entity workspace = scene::InstallServices(store);
	physics::PreparePhysicsWorld(store, 4.0f);
	const auto make = [&](core::Vector3 at, bool loose, float mass) {
		const ecs::Entity part = scene::MakePart(
			store, {.Frame = core::CFrame{at}, .Size = {2.0f, 2.0f, 2.0f}, .Simulated = loose}
		);
		store.SetParent(part, workspace);
		store.GetMutable<scene::RigidBody>(part)->Mass = mass;
		return part;
	};
	const ecs::Entity first = make({0.0f, 0.0f, 0.0f}, true, 1.0f);
	const ecs::Entity second = make({4.0f, 0.0f, 0.0f}, true, 3.0f);
	const ecs::Entity alone = make({20.0f, 0.0f, 0.0f}, true, 2.0f);
	const ecs::Entity fixed = make({40.0f, 0.0f, 0.0f}, false, 1.0f);
	const ecs::Entity weld = store.CreateInstance(ecs::Classes::Find(core::Name("WeldConstraint")), "Weld");
	store.SetParent(weld, first);
	store.Set(weld, scene::WeldConstraint{first, second});
	physics::SolveRigidJoints(store);

	const auto pair = physics::MovingBodyOf(store, second);
	REQUIRE(pair.has_value());
	CHECK(pair->Mass == Approx(4.0f));
	CHECK(pair->Centre.X == Approx(3.0f));
	CHECK(physics::MovingBodyOf(store, first)->Root == pair->Root);
	// Spread along X, so it turns more easily about X than about Y.
	CHECK(pair->InverseInertia[0] > pair->InverseInertia[1]);
	CHECK(pair->SpinFrom({0.0f, 1.0f, 0.0f}).Y == Approx(pair->InverseInertia[1]));

	REQUIRE(physics::PushBody(store, *pair, {0.0f, 2.0f, 0.0f}, {0.0f, 0.0f, 1.0f}));
	// One radian a second about the shared centre, three metres from one part
	// and one from the other.
	CHECK(store.Get<scene::Motion>(first)->Linear.Y == Approx(-1.0f));
	CHECK(store.Get<scene::Motion>(second)->Linear.Y == Approx(3.0f));
	CHECK(store.Get<scene::Motion>(second)->Angular.Z == Approx(1.0f));
	const auto after = physics::MovingBodyOf(store, first);
	REQUIRE(after.has_value());
	CHECK(after->Linear.Y == Approx(2.0f));

	const auto lone = physics::MovingBodyOf(store, alone);
	REQUIRE(lone.has_value());
	CHECK(lone->Mass == Approx(2.0f));
	const float bad = std::numeric_limits<float>::quiet_NaN();
	CHECK_FALSE(physics::PushBody(store, *lone, {bad, 0.0f, 0.0f}, {}));
	CHECK(store.Get<scene::Motion>(alone)->Linear.Magnitude() == 0.0f);
	CHECK_FALSE(physics::MovingBodyOf(store, fixed).has_value());
	// Asleep, it has no motion to change, and asking wakes nothing.
	REQUIRE(physics::SetSleeping(store, alone, true));
	CHECK_FALSE(physics::MovingBodyOf(store, alone).has_value());
	CHECK(physics::Sleeping(store, alone));
	store.Destroy(second);
	CHECK_FALSE(physics::MovingBodyOf(store, second).has_value());
}
