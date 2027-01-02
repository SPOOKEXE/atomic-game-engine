// Motors, servos, stops and breaking: what drives a joint and what ends it.
// Each case runs at every physics rate a world is likely to pick.

#include "fixtures/ConstraintWorld.hpp"

#include <engine/physics/BodyMotion.hpp>
#include <engine/physics/Joints.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <limits>
#include <vector>

TEST_SUITE_ID("engine.physics.actuators")

using namespace engine;
using Catch::Approx;
using physics::testing::ConstraintWorld;
using physics::testing::RATES;
using scene::Constraint;
using scene::ConstraintActuator;
using scene::ConstraintMotion;

namespace {
	// The moment of a one metre cube about any axis through its centre.
	constexpr float CUBE = 1.0f / 6.0f;
	const core::Vector3 HALF{0.5f, 0.5f, 0.5f};
}

TEST_CASE("a motor turns at its speed and no harder than its torque", "[physics][actuators]") {
	for (const float rate : RATES) {
		INFO("rate " << rate);
		ConstraintWorld world(rate);
		const ecs::Entity base = world.Box({}, HALF, 0.0f);
		const ecs::Entity wheel = world.Box({2, 0, 0}, HALF, 3.0f);
		const ecs::Entity hinge = world.Join(
			"HingeConstraint",
			world.Attach(base, core::CFrame({2, 0, 0})),
			world.Attach(wheel),
			[](Constraint &joint) {
				joint.AngularActuator = ConstraintActuator::Motor;
				joint.AngularVelocity = 4.0f;
				joint.MaxTorque = 1.0f;
			}
		);

		// One newton metre on half a kilogram square metre: two radians a second
		// every second, until it is at speed.
		world.Run(1.0f, 0.0f);
		CHECK(world.Spin(wheel).X == Approx(1.0f / (3.0f * CUBE)).epsilon(0.03));
		CHECK(physics::JointLoadOf(world.Store, hinge).Torque == Approx(1.0f).epsilon(0.02));
		world.Run(2.0f, 0.0f);
		CHECK(world.Spin(wheel).X == Approx(4.0f).epsilon(0.01));
		CHECK((world.Frame(wheel).Position - core::Vector3{2, 0, 0}).Magnitude() < 1e-3f);

		// A slow one keeps its bodies awake, and a motor at rest is a brake.
		world.Change(hinge, [](Constraint &joint) {
			joint.AngularVelocity = 0.01f;
			joint.MaxTorque = 100.0f;
		});
		world.Run(3.0f, 0.0f);
		CHECK(world.Spin(wheel).X == Approx(0.01f).epsilon(0.05));
		world.Change(hinge, [](Constraint &joint) { joint.AngularVelocity = 0.0f; });
		world.Run(2.0f, 0.0f);
		CHECK(world.Physics().Sleeping(wheel));
		// Changing the joint of a sleeper wakes it.
		world.Change(hinge, [](Constraint &joint) { joint.AngularVelocity = -2.0f; });
		world.Run(0.5f, 0.0f);
		CHECK(world.Spin(wheel).X == Approx(-2.0f).epsilon(0.01));
	}
}

TEST_CASE("a fast motor turns no faster than it was asked to", "[physics][actuators]") {
	// A step turns a body by the tangent of half its spin, so a turn of a whole
	// radian and more a step is where a speed and an angle part.
	for (const float rate : {60.0f, 120.0f}) {
		for (const float speed : {10.0f, 63.5f, -127.0f, 178.0f}) {
			INFO("rate " << rate << " speed " << speed);
			ConstraintWorld world(rate);
			const ecs::Entity base = world.Box({}, HALF, 0.0f);
			const ecs::Entity wheel = world.Box({2, 0, 0}, HALF, 3.0f);
			world.Join(
				"HingeConstraint",
				world.Attach(base, core::CFrame({2, 0, 0})),
				world.Attach(wheel),
				[&](Constraint &joint) {
					joint.AngularActuator = ConstraintActuator::Motor;
					joint.AngularVelocity = speed;
					joint.MaxTorque = 50.0f;
				}
			);
			// A hundred radians a second every second.
			world.Run(3.0f, 0.0f);
			CHECK(world.Spin(wheel).X == Approx(speed).epsilon(0.01));
			CHECK((world.Frame(wheel).Position - core::Vector3{2, 0, 0}).Magnitude() < 1e-3f);
		}
	}
}

TEST_CASE("a servo goes to its target at its speed and holds a load there", "[physics][actuators]") {
	for (const float rate : RATES) {
		INFO("rate " << rate);
		ConstraintWorld world(rate);
		const ecs::Entity base = world.Box({}, HALF, 0.0f);
		// The slide runs straight up.
		const core::CFrame up = core::CFrame::FromAxisAngle({0, 0, 1}, 1.5707964f);
		const ecs::Entity lift = world.Box({0, 2, 0}, HALF, 10.0f);
		const ecs::Entity slide = world.Join(
			"PrismaticConstraint",
			world.Attach(base, core::CFrame({0, 2, 0}) * up),
			world.Attach(lift, up),
			[](Constraint &joint) {
				joint.LinearActuator = ConstraintActuator::Servo;
				joint.LinearVelocity = 1.0f;
				joint.MaxForce = 1000.0f;
				joint.Target = core::CFrame({1.5f, 0, 0});
			}
		);
		world.Run(1.0f, 10.0f);
		CHECK(world.Frame(lift).Position.Y == Approx(3.0f).margin(0.05));
		world.Run(1.5f, 10.0f);
		CHECK(world.Frame(lift).Position.Y == Approx(3.5f).margin(5e-3));
		CHECK(std::abs(world.Frame(lift).Position.X) < 1e-3f);
		CHECK(physics::JointLoadOf(world.Store, slide).Force == Approx(100.0f).epsilon(0.02));

		// Too weak for the load, it gives way at its cap.
		world.Change(slide, [](Constraint &joint) { joint.MaxForce = 40.0f; });
		const float before = world.Frame(lift).Position.Y;
		world.Run(0.5f, 10.0f);
		CHECK(world.Frame(lift).Position.Y < before - 0.5f);

		// A turning servo takes the shorter way round.
		const ecs::Entity dial = world.Box({4, 0, 0}, HALF, 1.0f);
		world.Join(
			"HingeConstraint",
			world.Attach(base, core::CFrame({4, 0, 0})),
			world.Attach(dial, core::CFrame::FromAxisAngle({1, 0, 0}, -3.0f)),
			[](Constraint &joint) {
				joint.AngularActuator = ConstraintActuator::Servo;
				joint.AngularVelocity = 1.0f;
				joint.Target = core::CFrame::FromAxisAngle({1, 0, 0}, 3.0f);
			}
		);
		// The joint starts at -3 and the target is at 3: a third of a radian
		// apart through the half turn.
		world.Run(1.0f, 0.0f);
		CHECK(world.TwistX(dial) == Approx(6.0f - 2.0f * 3.1415927f).margin(0.01));
	}
}

TEST_CASE("each stop of a limited axis holds on its own side", "[physics][actuators]") {
	for (const float rate : RATES) {
		INFO("rate " << rate);
		for (const float side : {1.0f, -1.0f}) {
			INFO("side " << side);
			ConstraintWorld world(rate);
			const ecs::Entity base = world.Box({}, HALF, 0.0f);
			const ecs::Entity slider = world.Box({3, 0, 0}, HALF, 2.0f);
			const ecs::Entity arm = world.Box({-3, 0, 0}, HALF, 2.0f);
			// A motor far stronger than it needs to be still stops at the stop.
			world.Join(
				"PrismaticConstraint",
				world.Attach(base, core::CFrame({3, 0, 0})),
				world.Attach(slider),
				[&](Constraint &joint) {
					joint.Linear[0] = ConstraintMotion::Limited;
					joint.LinearLower[0] = -0.25f;
					joint.LinearUpper[0] = 0.75f;
					joint.LinearActuator = ConstraintActuator::Motor;
					joint.LinearVelocity = side;
				}
			);
			world.Join(
				"HingeConstraint",
				world.Attach(base, core::CFrame({-3, 0, 0})),
				world.Attach(arm),
				[&](Constraint &joint) {
					joint.Angular[0] = ConstraintMotion::Limited;
					joint.AngularLower[0] = -0.5f;
					joint.AngularUpper[0] = 1.0f;
				}
			);
			world.Store.Set(arm, scene::Motion{{}, {2.0f * side, 0, 0}});
			world.Run(2.0f, 0.0f);
			CHECK(world.Frame(slider).Position.X - 3.0f == Approx(side > 0.0f ? 0.75f : -0.25f).margin(2e-3));
			CHECK(world.TwistX(arm) == Approx(side > 0.0f ? 1.0f : -0.5f).margin(0.03));
			CHECK(world.Spin(arm).Magnitude() < 0.02f);
		}
	}
}

TEST_CASE("an overloaded joint breaks once, after its step, and can be repaired", "[physics][actuators]") {
	for (const float rate : RATES) {
		INFO("rate " << rate);
		ConstraintWorld world(rate);
		const ecs::Entity roof = world.Box({0, 10, 0}, HALF, 0.0f);
		const ecs::Entity load = world.Box({0, 8, 0}, HALF, 10.0f);
		const ecs::Entity arm = world.Box({4, 10, 0}, HALF, 10.0f);
		const ecs::Entity tie = world.Join(
			"BallSocketConstraint",
			world.Attach(roof, core::CFrame({0, -1, 0})),
			world.Attach(load, core::CFrame({0, 1, 0})),
			[](Constraint &joint) { joint.BreakForce = 150.0f; }
		);
		// Held out sideways, two metres from its joint.
		const ecs::Entity bracket = world.Join(
			"HingeConstraint",
			world.Attach(roof, core::CFrame({2, 0, 0})),
			world.Attach(arm, core::CFrame({-2, 0, 0})),
			[](Constraint &joint) {
				joint.Angular[0] = ConstraintMotion::Locked;
				joint.BreakTorque = 300.0f;
			}
		);

		std::vector<physics::JointBreak> seen;
		const auto run = [&](float seconds, float gravity) {
			const int steps = static_cast<int>(std::lround(seconds / world.Delta));
			for (int step = 0; step < steps; step++) {
				world.Step(gravity);
				for (const physics::JointBreak &entry : physics::JointBreaks(world.Store))
					seen.push_back(entry);
			}
		};
		run(1.0f, 10.0f);
		CHECK(seen.empty());
		CHECK(physics::JointLoadOf(world.Store, tie).Force == Approx(100.0f).epsilon(0.02));
		CHECK(physics::JointLoadOf(world.Store, bracket).Torque == Approx(200.0f).epsilon(0.03));

		// Half as heavy again and a little: both go, in constraint order. Both
		// came to rest, and a sleeper has no weight.
		REQUIRE(physics::SetSleeping(world.Store, load, false));
		REQUIRE(physics::SetSleeping(world.Store, arm, false));
		run(0.5f, 16.0f);
		REQUIRE(seen.size() == 2);
		CHECK(seen[0].Constraint == tie);
		CHECK(seen[0].Part0 == roof);
		CHECK(seen[0].Part1 == load);
		CHECK(seen[0].Reason == physics::JointBreakReason::Force);
		CHECK(seen[0].Force > 150.0f);
		CHECK(seen[1].Constraint == bracket);
		CHECK(seen[1].Reason == physics::JointBreakReason::Torque);
		CHECK(seen[1].Torque > 300.0f);
		CHECK_FALSE(world.Store.Get<Constraint>(tie)->Enabled);
		CHECK(world.Store.Get<Constraint>(tie)->Broken);
		CHECK_FALSE(physics::JointLoadOf(world.Store, tie).Active);
		CHECK(world.Frame(load).Position.Y < 7.5f);

		// Mended under a light load it holds again.
		world.Change(tie, [](Constraint &joint) { scene::SetJointEnabled(joint, true); });
		seen.clear();
		world.Change(tie, [](Constraint &joint) { joint.BreakForce = 0.0f; });
		run(0.5f, 10.0f);
		CHECK(seen.empty());
		CHECK(physics::JointLoadOf(world.Store, tie).Active);
		CHECK_FALSE(world.Store.Get<Constraint>(tie)->Broken);
	}
}

TEST_CASE(
	"DisableCollisions lets the joined parts through each other until it is off", "[physics][actuators]"
) {
	for (const float rate : RATES) {
		INFO("rate " << rate);
		ConstraintWorld world(rate);
		const ecs::Entity floor = world.Box({0, -0.5f, 0}, {5, 0.5f, 5}, 0.0f);
		const ecs::Entity box = world.Box({0, 0.5f, 0}, HALF, 1.0f);
		const ecs::Entity bystander = world.Box({3, 0.5f, 0}, HALF, 1.0f);
		const ecs::Entity rope = world.Join(
			"RopeConstraint",
			world.Attach(floor, core::CFrame({0, 0.5f, 0})),
			world.Attach(box),
			[](Constraint &joint) { joint.LinearUpper[0] = 2.0f; }
		);
		world.Run(1.5f, 10.0f);
		REQUIRE(world.Physics().Sleeping(box));
		world.Change(rope, [](Constraint &joint) { joint.DisableCollisions = true; });
		world.Run(1.5f, 10.0f);
		CHECK(world.Frame(box).Position.Y == Approx(-2.0f).margin(0.02));
		CHECK(world.Frame(bystander).Position.Y == Approx(0.5f).margin(0.01));

		// Off again, with the box inside the floor: it is pushed out.
		world.Store.Set(box, scene::Transform{core::CFrame({0, 0.3f, 0})});
		world.Change(rope, [](Constraint &joint) { joint.DisableCollisions = false; });
		world.Run(2.0f, 10.0f);
		CHECK(world.Frame(box).Position.Y == Approx(0.5f).margin(0.02));
	}
}

TEST_CASE("a joint with a number that is not one is left out", "[physics][actuators]") {
	ConstraintWorld world(60.0f);
	const ecs::Entity base = world.Box({}, HALF, 0.0f);
	const ecs::Entity part = world.Box({2, 0, 0}, HALF, 1.0f);
	const ecs::Entity joint =
		world.Join("PrismaticConstraint", world.Attach(base), world.Attach(part), [](Constraint &row) {
			row.LinearActuator = ConstraintActuator::Motor;
			row.LinearVelocity = std::numeric_limits<float>::quiet_NaN();
		});
	world.Run(0.5f, 10.0f);
	CHECK_FALSE(physics::JointLoadOf(world.Store, joint).Active);
	CHECK(world.Frame(part).Position.Y == Approx(-1.25f).margin(0.1));
}
