// A vehicle's parts and its driver lease: who may steer, what they may ask for,
// and what a save keeps.

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/vehicles/Vehicles.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <limits>

TEST_SUITE_ID("engine.scene.vehicles")
TEST_DEPENDS("engine.scene.intent")

using namespace engine;
using namespace engine::scene;
using Catch::Approx;

namespace {
	struct Garage {
		ecs::Store Store{"vehicles"};
		ecs::Entity Controller;
		ecs::Entity Wheel;

		Garage() {
			RegisterSceneClasses();
			Controller = Make("VehicleController");
			Wheel = Make("WheelConstraint");
		}
		ecs::Entity Make(const char *className) {
			return Store.CreateInstance(ecs::Classes::Find(core::Name(className)), className);
		}
	};
}

TEST_CASE("one driver at a time steers a vehicle, within its range", "[scene][vehicles]") {
	Garage garage;
	ecs::Store &store = garage.Store;
	const ecs::Entity car = garage.Controller;
	CHECK(VehicleDriverOf(store, car) == DriverKind::None);
	CHECK(VehicleCommandOf(store, car) == VehicleCommand{});
	CHECK_FALSE(WriteVehicleIntent(store, car, 1, {}));

	// Only the driver's seat hands out a player's lease.
	CHECK(AcquireVehicleDriver(store, car, DriverKind::Player, {}) == 0);
	CHECK(AcquireVehicleDriver(store, garage.Wheel, DriverKind::Script, {}) == 0);
	const uint32_t bot = AcquireVehicleDriver(store, car, DriverKind::Bot, {});
	REQUIRE(bot != 0);
	CHECK(AcquireVehicleDriver(store, car, DriverKind::Script, {}) == 0);

	CHECK(WriteVehicleIntent(store, car, bot, {-4.0f, 9.0f, -1.0f, true}));
	CHECK(VehicleCommandOf(store, car) == VehicleCommand{-1.0f, 1.0f, 0.0f, true});
	const float nothing = std::numeric_limits<float>::quiet_NaN();
	CHECK_FALSE(WriteVehicleIntent(store, car, bot, {nothing, 0.0f, 0.0f, false}));
	CHECK_FALSE(WriteVehicleIntent(store, car, bot, {0.0f, 0.0f, nothing, false}));
	CHECK(store.Get<VehicleIntent>(car)->Sequence == 1);

	// Taking the lease again lets go of the controls and retires the old token.
	const uint32_t again = AcquireVehicleDriver(store, car, DriverKind::Bot, {});
	CHECK(again > bot);
	CHECK(VehicleCommandOf(store, car) == VehicleCommand{});
	CHECK_FALSE(WriteVehicleIntent(store, car, bot, {0.0f, 1.0f, 0.0f, false}));
	CHECK_FALSE(ReleaseVehicleDriver(store, car, bot));
	CHECK(WriteVehicleIntent(store, car, again, {0.0f, 1.0f, 0.0f, false}));
	CHECK(ReleaseVehicleDriver(store, car, again));
	CHECK(VehicleCommandOf(store, car) == VehicleCommand{});
	CHECK(AcquireVehicleDriver(store, car, DriverKind::Replay, {}) > again);
}

TEST_CASE("a vehicle's settings clamp, and a snapshot keeps them and its driver", "[scene][vehicles]") {
	Garage garage;
	ecs::Store &store = garage.Store;
	const auto set = [&](ecs::Entity entity, const char *name, float value) {
		return store.SetProperty(entity, core::Name(name), &value, sizeof(value));
	};
	const auto get = [&](ecs::Entity entity, const char *name) {
		float value = -1.0f;
		REQUIRE(store.GetProperty(entity, core::Name(name), &value, sizeof(value)));
		return value;
	};

	// The wheel is a joint that turns freely and slides on its suspension.
	const Constraint &joint = *store.Get<Constraint>(garage.Wheel);
	CHECK(joint.Angular[0] == ConstraintMotion::Free);
	CHECK(joint.Linear[1] == ConstraintMotion::Limited);
	CHECK(joint.Linear[0] == ConstraintMotion::Locked);
	CHECK(joint.DisableCollisions);

	CHECK(set(garage.Wheel, "MaxSteerAngle", 35.0f));
	CHECK(store.Get<VehicleWheel>(garage.Wheel)->MaxSteerAngle == Approx(0.6108652f));
	CHECK(get(garage.Wheel, "MaxSteerAngle") == Approx(35.0f));
	set(garage.Wheel, "MaxSteerAngle", 900.0f);
	CHECK(get(garage.Wheel, "MaxSteerAngle") == Approx(80.0f));
	set(garage.Wheel, "DriveShare", 7.0f);
	CHECK(get(garage.Wheel, "DriveShare") == 1.0f);
	set(garage.Controller, "DriveTorque", -5.0f);
	CHECK(get(garage.Controller, "DriveTorque") == 0.0f);
	set(garage.Controller, "SteerSpeed", 90.0f);
	CHECK_FALSE(set(garage.Wheel, "SlipRatio", 1.0f));
	CHECK(get(garage.Controller, "Speed") == 0.0f);

	const uint32_t token = AcquireVehicleDriver(store, garage.Controller, DriverKind::Replay, {});
	REQUIRE(WriteVehicleIntent(store, garage.Controller, token, {0.5f, -0.25f, 0.75f, true}));
	core::ByteWriter writer;
	REQUIRE(store.Save(writer));
	ecs::Store restored{"vehicles-restored"};
	core::ByteReader reader(writer.Bytes());
	REQUIRE(restored.Load(reader));
	CHECK(restored.Get<VehicleController>(garage.Controller)->SteerSpeed == Approx(1.5707964f));
	CHECK(restored.Get<VehicleWheel>(garage.Wheel)->DriveShare == 1.0f);
	CHECK(VehicleCommandOf(restored, garage.Controller) == VehicleCommand{0.5f, -0.25f, 0.75f, true});
	CHECK(WriteVehicleIntent(restored, garage.Controller, token, {}));
}
