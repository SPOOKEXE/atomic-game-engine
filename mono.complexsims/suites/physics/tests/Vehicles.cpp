// What a car built of ordinary parts does under its controller: it sits on its
// suspension, pulls away, stops, steers, slips and sleeps.

#include "fixtures/VehicleWorld.hpp"

#include <engine/physics/BodyMotion.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>

TEST_SUITE_ID("engine.physics.vehicles")
TEST_DEPENDS("engine.physics.actuators")

using namespace engine;
using Catch::Approx;
using physics::testing::Car;
using physics::testing::VehicleWorld;

TEST_CASE("a car sits on its suspension and falls asleep", "[physics][vehicles]") {
	for (const float rate : {60.0f, 120.0f}) {
		INFO("rate " << rate);
		VehicleWorld world(rate);
		const Car car = world.Build({0, 0, 0});
		world.Run(3.0f);
		// A quarter of the chassis on each spring.
		const float weight = VehicleWorld::CHASSIS_MASS * VehicleWorld::GRAVITY / 4.0f;
		for (size_t at = 0; at < 4; at++) {
			const scene::WheelState &wheel = world.Wheel(car, at);
			INFO("wheel " << at);
			CHECK(wheel.Ground == world.Floor);
			CHECK(wheel.Load == Approx(weight).epsilon(0.05));
			CHECK(wheel.Compression == Approx(weight / 30000.0f).epsilon(0.05));
			CHECK(wheel.ContactNormal.Y == Approx(1.0f).margin(0.01));
			CHECK(wheel.ContactPoint.Y == Approx(0.0f).margin(0.02));
			CHECK(std::abs(wheel.SlipRatio) < 0.01f);
		}
		CHECK(std::abs(world.Speed(car)) < 0.02f);
		world.Run(3.0f);
		CHECK(world.Physics().Sleeping(car.Chassis));
		CHECK(world.Wheel(car, 0).Ground == world.Floor);
		CHECK(world.Wheel(car, 0).Load == Approx(weight).epsilon(0.05));

		// Throttle wakes it.
		REQUIRE(world.Drive(car, {.Throttle = 1.0f}));
		world.Run(1.0f);
		CHECK(world.Speed(car) > 1.0f);
	}
}

TEST_CASE("throttle, brakes and steering do what they say", "[physics][vehicles]") {
	for (const float rate : {60.0f, 120.0f}) {
		INFO("rate " << rate);
		VehicleWorld world(rate);
		const Car car = world.Build({0, 0, 0});
		world.Run(1.0f);

		// Two driven wheels of 400 newton metres at 0.4 metres push 2000 newtons
		// at 1100 kilograms and what the wheels' own spin takes.
		REQUIRE(world.Drive(car, {.Throttle = 1.0f}));
		world.Run(3.0f);
		const float pace = world.Speed(car);
		CHECK(pace == Approx(3.0f * 2000.0f / 1150.0f).epsilon(0.08));
		CHECK(world.Frame(car.Chassis).Position.Z < -5.0f);
		CHECK(std::abs(world.Frame(car.Chassis).Position.X) < 0.2f);
		CHECK(world.Wheel(car, 2).SpinSpeed == Approx(pace / VehicleWorld::WHEEL_RADIUS).epsilon(0.05));

		REQUIRE(world.Drive(car, {.Brake = 1.0f}));
		world.Run(2.5f);
		CHECK(std::abs(world.Speed(car)) < 0.05f);

		// Reverse stops at its own top speed.
		REQUIRE(world.Drive(car, {.Throttle = -1.0f}));
		world.Run(8.0f);
		CHECK(world.Speed(car) == Approx(-8.0f).epsilon(0.05));

		// Right is to the right of where it looks, and the wheels take time to
		// get there.
		REQUIRE(world.Drive(car, {.Brake = 1.0f}));
		world.Run(3.0f);
		REQUIRE(world.Drive(car, {.Steering = 1.0f, .Throttle = 0.3f}));
		world.Step(VehicleWorld::GRAVITY);
		CHECK(world.Wheel(car, 0).SteerAngle == Approx(2.5f / rate).epsilon(0.01));
		world.Run(2.0f);
		// The axle turns 0.6 radians: the inner wheel more and the outer less, so
		// that no wheel is dragged sideways round the bend.
		const float slope = std::tan(0.6f);
		const float outer = std::atan(2.8f * slope / (2.8f + 1.1f * slope));
		CHECK(world.Wheel(car, 0).SteerAngle == Approx(outer).margin(0.005));
		CHECK(
			world.Wheel(car, 1).SteerAngle ==
			Approx(std::atan(2.8f * slope / (2.8f - 1.1f * slope))).margin(0.005)
		);
		for (size_t at = 0; at < 4; at++)
			CHECK(std::abs(world.Wheel(car, at).SlipAngle) < 0.03f);
		CHECK(world.Spin(car.Chassis).Y == Approx(-world.Speed(car) * slope / 2.8f).epsilon(0.05));
		CHECK(world.Wheel(car, 2).SteerAngle == 0.0f);
		// The wheel itself stands turned, not only the number.
		const core::Vector3 axle = world.Frame(car.Wheels[0]).UpVector();
		const core::Vector3 side = world.Frame(car.Chassis).RightVector();
		CHECK(std::acos(axle.Dot(side)) == Approx(outer).margin(0.01));
		CHECK(world.Frame(car.Chassis).UpVector().Y > 0.98f);
	}
}

TEST_CASE("a car goes no faster than its MaxSpeed", "[physics][vehicles]") {
	for (const float rate : {60.0f, 120.0f}) {
		for (const float most : {20.0f, 40.0f, 56.0f}) {
			INFO("rate " << rate << " MaxSpeed " << most);
			VehicleWorld world(rate);
			const Car car = world.Build({0, 0, 450});
			scene::VehicleController settings = *world.Store.Get<scene::VehicleController>(car.Controller);
			settings.MaxSpeed = most;
			world.Store.Set(car.Controller, settings);
			world.Run(0.5f);
			// Nine tenths of the way there already, and time to pass the mark.
			const core::Vector3 pace{0, 0, -0.9f * most};
			REQUIRE(physics::SetLinearVelocity(world.Store, car.Chassis, pace));
			for (const ecs::Entity wheel : car.Wheels) {
				REQUIRE(physics::SetLinearVelocity(world.Store, wheel, pace));
				REQUIRE(
					physics::SetAngularVelocity(
						world.Store, wheel, {pace.Z / VehicleWorld::WHEEL_RADIUS, 0, 0}
					)
				);
			}
			REQUIRE(world.Drive(car, {.Throttle = 1.0f}));
			world.Run(10.0f);
			CHECK(world.Speed(car) == Approx(most).epsilon(0.03));
			CHECK(world.Wheel(car, 2).SpinSpeed == Approx(most / VehicleWorld::WHEEL_RADIUS).epsilon(0.03));
			CHECK(world.Frame(car.Chassis).UpVector().Y > 0.98f);
		}
	}
}

TEST_CASE("a wheel reports how it slips, and what it is not touching", "[physics][vehicles]") {
	VehicleWorld world(60.0f);
	Car car = world.Build({0, 0, 0});
	scene::VehicleController settings = *world.Store.Get<scene::VehicleController>(car.Controller);
	settings.DriveTorque = 20000.0f;
	settings.MaxSpeed = 40.0f;
	world.Store.Set(car.Controller, settings);
	world.Run(1.0f);

	// Far more torque than grip: the driven wheels spin, the others roll.
	REQUIRE(world.Drive(car, {.Throttle = 1.0f}));
	world.Run(0.5f);
	CHECK(world.Wheel(car, 2).SlipRatio > 1.0f);
	CHECK(std::abs(world.Wheel(car, 0).SlipRatio) < 0.1f);

	// The handbrake locks the rear wheels alone.
	REQUIRE(world.Drive(car, {.Throttle = 0.1f}));
	world.Run(1.0f);
	REQUIRE(world.Drive(car, {.Handbrake = true}));
	world.Run(0.4f);
	REQUIRE(world.Speed(car) > 2.0f);
	CHECK(world.Wheel(car, 3).SlipRatio == Approx(-1.0f).margin(0.05));
	CHECK(std::abs(world.Wheel(car, 1).SlipRatio) < 0.1f);

	// A car sliding sideways reports the angle.
	REQUIRE(world.Drive(car, {}));
	REQUIRE(physics::SetLinearVelocity(world.Store, car.Chassis, {6, 0, 0}));
	world.Run(0.05f);
	CHECK(world.Wheel(car, 0).SlipAngle > 0.3f);

	// In the air nothing is under it, and a released driver leaves it alone.
	REQUIRE(physics::Teleport(world.Store, car.Chassis, core::CFrame({0, 30, 0})));
	for (size_t at = 0; at < 4; at++)
		REQUIRE(
			physics::Teleport(
				world.Store, car.Wheels[at], core::CFrame({0, 29, 0}) * world.Frame(car.Wheels[at])
			)
		);
	world.Run(0.1f);
	CHECK(world.Wheel(car, 0).Ground == ecs::NULL_ENTITY);
	REQUIRE(scene::ReleaseVehicleDriver(world.Store, car.Controller, car.Driver));
	CHECK_FALSE(world.Drive(car, {.Throttle = 1.0f}));
}

TEST_CASE("the same intent drives the same car whoever writes it", "[physics][vehicles]") {
	const auto lap = [](scene::DriverKind kind) {
		VehicleWorld world(60.0f);
		Car car = world.Build({0, 0, 0});
		REQUIRE(scene::ReleaseVehicleDriver(world.Store, car.Controller, car.Driver));
		car.Driver = scene::AcquireVehicleDriver(world.Store, car.Controller, kind, ecs::NULL_ENTITY);
		for (int tick = 0; tick < 240; tick++) {
			const float turn = std::sin(static_cast<float>(tick) * 0.05f);
			REQUIRE(world.Drive(car, {turn, tick < 200 ? 1.0f : 0.0f, tick < 200 ? 0.0f : 1.0f, false}));
			world.Step(VehicleWorld::GRAVITY);
		}
		return world.Frame(car.Chassis);
	};
	const core::CFrame script = lap(scene::DriverKind::Script);
	CHECK(script.Position.Magnitude() > 5.0f);
	for (const scene::DriverKind kind : {scene::DriverKind::Bot, scene::DriverKind::Replay}) {
		const core::CFrame other = lap(kind);
		CHECK(other.Position == script.Position);
		CHECK(other.Rotation() == script.Rotation());
	}
}
