#include "fixtures/ConstraintWorld.hpp"

#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/BodyMotion.hpp>
#include <engine/physics/Clock.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <limits>

TEST_SUITE_ID("engine.physics.bodymotion")
TEST_DEPENDS("engine.scene.part")
TEST_DEPENDS("engine.physics.pipeline")

using Catch::Approx;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::Store;

namespace {
	Entity DynamicPart(Store &store, float mass = 1.0f) {
		engine::scene::PartDesc description;
		description.Simulated = true;
		const Entity part = engine::scene::MakePart(store, description);
		store.GetMutable<engine::scene::RigidBody>(part)->Mass = mass;
		return part;
	}
}

TEST_CASE("velocity setters wake and retain the other body velocity", "[physics][bodymotion]") {
	engine::scene::RegisterSceneClasses();
	Store store("physics.bodymotion.velocity");
	engine::physics::PreparePhysicsWorld(store);
	const Entity part = DynamicPart(store);

	REQUIRE(engine::physics::SetLinearVelocity(store, part, Vector3{3.0f, -2.0f, 1.0f}));
	CHECK(engine::physics::LinearVelocity(store, part) == Vector3{3.0f, -2.0f, 1.0f});
	CHECK(engine::physics::AngularVelocity(store, part) == Vector3::Zero);

	REQUIRE(engine::physics::SetAngularVelocity(store, part, Vector3{0.0f, 2.5f, -1.0f}));
	CHECK(engine::physics::LinearVelocity(store, part) == Vector3{3.0f, -2.0f, 1.0f});
	CHECK(engine::physics::AngularVelocity(store, part) == Vector3{0.0f, 2.5f, -1.0f});
}

TEST_CASE("admitted sleeping body restores its dynamic archetype state", "[physics][bodymotion]") {
	engine::scene::RegisterSceneClasses();
	Store store("physics.bodymotion.portal-sleep");
	engine::physics::PreparePhysicsWorld(store);
	const Entity part = DynamicPart(store);

	REQUIRE(engine::physics::SetSleeping(store, part, true));
	CHECK(engine::physics::Sleeping(store, part));
	CHECK_FALSE(store.Has<engine::scene::Motion>(part));

	REQUIRE(engine::physics::SetSleeping(store, part, false));
	CHECK_FALSE(engine::physics::Sleeping(store, part));
	REQUIRE(store.Has<engine::scene::Motion>(part));
	CHECK(engine::physics::LinearVelocity(store, part) == Vector3::Zero);
}

TEST_CASE("an impulse uses the same mass as the solver", "[physics][bodymotion]") {
	engine::scene::RegisterSceneClasses();
	Store store("physics.bodymotion.impulse");
	engine::physics::PreparePhysicsWorld(store);
	const Entity part = DynamicPart(store, 4.0f);

	REQUIRE(engine::physics::ApplyImpulse(store, part, Vector3{8.0f, -4.0f, 2.0f}));
	const Vector3 velocity = engine::physics::LinearVelocity(store, part);
	CHECK(velocity.X == Approx(2.0f));
	CHECK(velocity.Y == Approx(-1.0f));
	CHECK(velocity.Z == Approx(0.5f));
}

TEST_CASE("persistent world loads integrate once per physics step", "[physics][bodymotion]") {
	engine::scene::RegisterSceneClasses();
	Store store("physics.bodymotion.loads");
	engine::physics::PreparePhysicsWorld(store);
	const Entity part = DynamicPart(store, 2.0f);

	REQUIRE(engine::physics::SetAppliedForce(store, part, Vector3{4.0f, 0.0f, 0.0f}));
	REQUIRE(engine::physics::SetAppliedTorque(store, part, Vector3{0.0f, 2.0f, 0.0f}));
	CHECK(engine::physics::AppliedForce(store, part) == Vector3{4.0f, 0.0f, 0.0f});
	CHECK(engine::physics::AppliedTorque(store, part) == Vector3{0.0f, 2.0f, 0.0f});

	engine::ecs::Scheduler scheduler;
	engine::physics::RegisterPhysicsSystems(scheduler);
	scheduler.Tick(store, 1.0 / 60.0);
	CHECK(engine::physics::LinearVelocity(store, part).X == Approx(1.0f / 30.0f));
	CHECK(engine::physics::AngularVelocity(store, part).Y == Approx(0.1f));

	scheduler.Tick(store, 1.0 / 60.0);
	CHECK(engine::physics::LinearVelocity(store, part).X == Approx(1.0f / 15.0f));
	CHECK(engine::physics::AngularVelocity(store, part).Y == Approx(0.2f));

	REQUIRE(engine::physics::SetAppliedForce(store, part, Vector3::Zero));
	REQUIRE(engine::physics::SetAppliedTorque(store, part, Vector3::Zero));
	scheduler.Tick(store, 1.0 / 60.0);
	CHECK(engine::physics::LinearVelocity(store, part).X == Approx(1.0f / 15.0f));
	CHECK(engine::physics::AngularVelocity(store, part).Y == Approx(0.2f));
}

TEST_CASE("persistent world loads run for every fast-world substep", "[physics][bodymotion]") {
	engine::scene::RegisterSceneClasses();
	Store store("physics.bodymotion.fast-loads");
	engine::physics::PreparePhysicsWorld(store);
	engine::physics::SetPhysicsTickRate(store, 120.0);
	const Entity part = DynamicPart(store, 2.0f);

	REQUIRE(engine::physics::SetAppliedForce(store, part, Vector3{4.0f, 0.0f, 0.0f}));
	REQUIRE(engine::physics::SetAppliedTorque(store, part, Vector3{0.0f, 2.0f, 0.0f}));
	engine::ecs::Scheduler scheduler;
	engine::physics::RegisterPhysicsSystems(scheduler);
	scheduler.Tick(store, 1.0 / 60.0);

	// Two 1/120-second steps make the same one-sixtieth-second load response
	// as one ordinary step. Applying only in the Simulation phase would halve it.
	CHECK(engine::physics::LinearVelocity(store, part).X == Approx(1.0f / 30.0f));
	CHECK(engine::physics::AngularVelocity(store, part).Y == Approx(0.1f));
}

TEST_CASE("a persistent world load restores a sleeping body's motion", "[physics][bodymotion]") {
	engine::scene::RegisterSceneClasses();
	Store store("physics.bodymotion.wake-loads");
	engine::physics::PreparePhysicsWorld(store);
	const Entity part = DynamicPart(store, 2.0f);

	REQUIRE(engine::physics::SetAppliedForce(store, part, Vector3{4.0f, 0.0f, 0.0f}));
	const Entity other = DynamicPart(store, 2.0f);
	store.GetMutable<engine::scene::Transform>(other)->Frame.Position = Vector3{0.0f, 40.0f, 0.0f};
	store.Remove<engine::scene::Motion>(part);
	store.Remove<engine::scene::Motion>(other);

	engine::ecs::Scheduler scheduler;
	engine::physics::RegisterPhysicsSystems(scheduler);
	const auto tick = [&] {
		store.ClearChanges();
		scheduler.Tick(store, 1.0 / 60.0);
	};
	tick();
	CHECK(engine::physics::LinearVelocity(store, part).X == Approx(1.0f / 30.0f));
	CHECK_FALSE(store.Has<engine::scene::Motion>(other));

	// Put to sleep again under the same load, with nothing written to the body.
	for (int again = 0; again < 2; again++) {
		store.Remove<engine::scene::Motion>(part);
		tick();
		CHECK(engine::physics::LinearVelocity(store, part).X == Approx(1.0f / 30.0f));
		CHECK_FALSE(store.Has<engine::scene::Motion>(other));
	}

	// And a load written straight to the row of one that slept all along, after
	// the step and before the marks are cleared.
	store.GetMutable<engine::scene::RigidBody>(other)->AppliedForce = Vector3{4.0f, 0.0f, 0.0f};
	tick();
	CHECK(engine::physics::LinearVelocity(store, other).X == Approx(1.0f / 30.0f));
	// A part out of the world sleeps on, and goes when it is put back.
	store.Set(other, engine::scene::OutsideWorld{});
	store.Remove<engine::scene::Motion>(other);
	tick();
	CHECK_FALSE(store.Has<engine::scene::Motion>(other));
	store.Remove<engine::scene::OutsideWorld>(other);
	tick();
	CHECK(engine::physics::LinearVelocity(store, other).X == Approx(1.0f / 30.0f));
}

TEST_CASE(
	"only simulated non-static bodies accept velocity and only dynamics accept impulse",
	"[physics][bodymotion]"
) {
	engine::scene::RegisterSceneClasses();
	Store store("physics.bodymotion.kinds");
	engine::physics::PreparePhysicsWorld(store);

	engine::scene::PartDesc staticDescription;
	const Entity staticPart = engine::scene::MakePart(store, staticDescription);
	CHECK_FALSE(engine::physics::SetLinearVelocity(store, staticPart, Vector3::XAxis));

	const Entity kinematic = DynamicPart(store);
	store.GetMutable<engine::scene::RigidBody>(kinematic)->Kind = engine::scene::BodyKind::Kinematic;
	CHECK(engine::physics::SetLinearVelocity(store, kinematic, Vector3::XAxis));
	CHECK_FALSE(engine::physics::ApplyImpulse(store, kinematic, Vector3::XAxis));
	CHECK_FALSE(engine::physics::SetAppliedForce(store, kinematic, Vector3::XAxis));
	CHECK_FALSE(engine::physics::SetAppliedTorque(store, kinematic, Vector3::XAxis));

	const Entity dynamic = DynamicPart(store);
	CHECK_FALSE(
		engine::physics::SetAppliedForce(
			store, dynamic, Vector3{std::numeric_limits<float>::infinity(), 0.0f, 0.0f}
		)
	);
}

TEST_CASE("rigid body damping drags velocity independent of step count", "[physics][bodymotion]") {
	engine::scene::RegisterSceneClasses();
	Store store("physics.bodymotion.damping");
	engine::physics::PreparePhysicsWorld(store);
	const Entity part = DynamicPart(store);
	store.GetMutable<engine::scene::RigidBody>(part)->LinearDamping = 0.5f;
	store.GetMutable<engine::scene::RigidBody>(part)->AngularDamping = 2.0f;
	REQUIRE(engine::physics::SetLinearVelocity(store, part, Vector3{10.0f, 0.0f, 0.0f}));
	REQUIRE(engine::physics::SetAngularVelocity(store, part, Vector3{0.0f, 4.0f, 0.0f}));

	engine::ecs::Scheduler scheduler;
	engine::physics::RegisterPhysicsSystems(scheduler);
	for (int step = 0; step < 60; step++) {
		scheduler.Tick(store, 1.0 / 60.0);
	}
	CHECK(engine::physics::LinearVelocity(store, part).X == Approx(10.0f * std::exp(-0.5f)).epsilon(1e-3));
	CHECK(engine::physics::AngularVelocity(store, part).Y == Approx(4.0f * std::exp(-2.0f)).epsilon(1e-3));
}

TEST_CASE("an impulse at a point turns a body, and a welded one answers whole", "[physics][bodymotion]") {
	using engine::core::CFrame;
	for (const float rate : engine::physics::testing::RATES) {
		INFO(rate << " Hz");
		engine::physics::testing::ConstraintWorld world(rate);
		// A cube of 12 kg and a metre a side: 2 kg m2 about each axis.
		const Entity lone = world.Box({0.0f, 0.0f, 0.0f}, {0.5f, 0.5f, 0.5f}, 12.0f);
		REQUIRE(
			engine::physics::ApplyImpulseAtPosition(
				world.Store, lone, Vector3{0.0f, 12.0f, 0.0f}, Vector3{0.5f, 0.0f, 0.0f}
			)
		);
		REQUIRE(engine::physics::ApplyAngularImpulse(world.Store, lone, Vector3{4.0f, 0.0f, 0.0f}));
		CHECK((world.Velocity(lone) - Vector3{0.0f, 1.0f, 0.0f}).Magnitude() < 1e-4f);
		CHECK((world.Spin(lone) - Vector3{2.0f, 0.0f, 3.0f}).Magnitude() < 1e-4f);

		// Two such cubes side by side weigh 24 kg, with 10 kg m2 across the pair.
		const Entity left = world.Box({10.0f, 0.0f, 0.0f}, {0.5f, 0.5f, 0.5f}, 12.0f);
		const Entity right = world.Box({11.0f, 0.0f, 0.0f}, {0.5f, 0.5f, 0.5f}, 12.0f);
		const Entity weld = world.Store.CreateInstance(
			engine::ecs::Classes::Find(engine::core::Name("WeldConstraint")), "Weld"
		);
		world.Store.SetParent(weld, world.Workspace);
		engine::scene::WeldConstraint link = *world.Store.Get<engine::scene::WeldConstraint>(weld);
		link.Part0 = left;
		link.Part1 = right;
		world.Store.Set(weld, link);
		world.Step(0.0f);
		REQUIRE(
			engine::physics::ApplyImpulseAtPosition(
				world.Store, right, Vector3{0.0f, 24.0f, 0.0f}, Vector3{11.0f, 0.0f, 0.0f}
			)
		);
		world.Step(0.0f);
		for (const Entity half : {left, right})
			CHECK((world.Spin(half) - Vector3{0.0f, 0.0f, 1.2f}).Magnitude() < 1e-3f);
		CHECK(std::abs(world.Velocity(left).Y + world.Velocity(right).Y - 2.0f) < 1e-3f);
	}
}

TEST_CASE(
	"a kinematic body ends the step on its target, carries a rider and stops", "[physics][bodymotion]"
) {
	using engine::core::CFrame;
	for (const float rate : engine::physics::testing::RATES) {
		INFO(rate << " Hz");
		engine::physics::testing::ConstraintWorld world(rate);
		const Entity lift = world.Box({0.0f, 0.0f, 0.0f}, {2.0f, 0.25f, 2.0f}, 100.0f);
		engine::scene::RigidBody body = *world.Store.Get<engine::scene::RigidBody>(lift);
		body.Kind = engine::scene::BodyKind::Kinematic;
		world.Store.Set(lift, body);
		const Entity rider = world.Box({0.0f, 0.75f, 0.0f}, {0.5f, 0.5f, 0.5f}, 1.0f);
		world.Run(1.5f, 0.0f);

		CFrame target;
		for (int step = 0; step < static_cast<int>(rate); step++) {
			const float share = float(step + 1) / rate;
			target = CFrame(Vector3{0.0f, share, 0.0f}) * CFrame::FromAxisAngle(Vector3::YAxis, share);
			REQUIRE(engine::physics::SetKinematicTarget(world.Store, lift, target));
			world.Step(9.81f);
			CHECK((world.Frame(lift).Position - target.Position).Magnitude() < 1e-4f);
		}
		CHECK((world.Frame(lift).RightVector() - target.RightVector()).Magnitude() < 1e-3f);
		CHECK(std::abs(world.Frame(rider).Position.Y - 1.75f) < 0.02f);
		world.Run(0.5f, 9.81f);
		CHECK((world.Frame(lift).Position - target.Position).Magnitude() < 1e-4f);
		CHECK(world.Velocity(lift) == Vector3::Zero);
		CHECK(std::abs(world.Frame(rider).Position.Y - 1.75f) < 0.02f);

		// A dynamic body has no target to follow.
		CHECK_FALSE(engine::physics::SetKinematicTarget(world.Store, rider, target));
	}
}

TEST_CASE("a teleport forgets contacts and wakes what is left behind", "[physics][bodymotion]") {
	using engine::core::CFrame;
	engine::physics::testing::ConstraintWorld world(60.0f);
	const Entity floor = world.Box({0.0f, -0.5f, 0.0f}, {20.0f, 0.5f, 20.0f}, 0.0f);
	const Entity lower = world.Box({0.0f, 0.5f, 0.0f}, {0.5f, 0.5f, 0.5f}, 1.0f);
	const Entity upper = world.Box({0.0f, 1.5f, 0.0f}, {0.5f, 0.5f, 0.5f}, 1.0f);
	world.Run(3.0f, 9.81f);
	REQUIRE(engine::physics::Sleeping(world.Store, lower));
	REQUIRE(engine::physics::Sleeping(world.Store, upper));

	// A box stands in the way, and is not touched.
	const Entity bystander = world.Box({5.0f, 0.5f, 0.0f}, {0.5f, 0.5f, 0.5f}, 1.0f);
	REQUIRE(engine::physics::Teleport(world.Store, lower, CFrame(Vector3{10.0f, 0.5f, 0.0f})));
	world.Step(9.81f);
	CHECK((world.Frame(lower).Position - Vector3{10.0f, 0.5f, 0.0f}).Magnitude() < 0.01f);
	CHECK(world.Velocity(lower).Magnitude() < 0.2f);
	CHECK_FALSE(engine::physics::Sleeping(world.Store, upper));
	world.Run(2.0f, 9.81f);
	CHECK(std::abs(world.Frame(upper).Position.Y - 0.5f) < 0.01f);
	CHECK(std::abs(world.Frame(bystander).Position.X - 5.0f) < 1e-3f);

	// Sleepers standing on a part that is taken away fall too.
	REQUIRE(engine::physics::Sleeping(world.Store, upper));
	REQUIRE(engine::physics::Teleport(world.Store, floor, CFrame(Vector3{0.0f, -10.5f, 0.0f})));
	world.Run(0.5f, 9.81f);
	CHECK(world.Frame(upper).Position.Y < 0.0f);
	CHECK_FALSE(
		engine::physics::Teleport(
			world.Store, upper, CFrame(Vector3{std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f})
		)
	);
}
