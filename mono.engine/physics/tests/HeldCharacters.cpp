// Being driven about in a seat and getting out of it: the rider goes with the
// car, three kinds of driver make it do the same, and nobody climbs out into a
// wall.

#include "fixtures/VehicleWorld.hpp"

#include <engine/physics/Characters.hpp>
#include <engine/physics/HeldCharacters.hpp>
#include <engine/scene/characters/CharacterHold.hpp>
#include <engine/scene/characters/CharacterState.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Intent.hpp>
#include <engine/scene/vehicles/Seats.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <functional>

TEST_SUITE_ID("engine.physics.held-characters")
TEST_DEPENDS("engine.physics.vehicles")
TEST_DEPENDS("engine.scene.seats")

using namespace engine;
using Catch::Approx;
using core::Vector3;
using ecs::Entity;
using physics::testing::Car;
using physics::testing::VehicleWorld;

namespace {
	struct Ride : VehicleWorld {
		Car Built;
		Entity Seat;
		Entity Humanoid;

		Ride() : VehicleWorld(60.0f) {
			Built = Build({0, 0, 0});
			(void)scene::ReleaseVehicleDriver(Store, Built.Controller, Built.Driver);
			Seat = Store.CreateInstance(ecs::Classes::Find(core::Name("Seat")), "Seat");
			Store.SetParent(Seat, Built.Chassis);
			const Entity vehicle = Built.Controller;
			REQUIRE(Store.SetProperty(Seat, core::Name("Vehicle"), &vehicle, sizeof(vehicle)));
			scene::CharacterDesc person;
			person.Frame = core::CFrame(Vector3{8, 0, 0});
			Humanoid = Store.Get<scene::Character>(scene::MakeCharacter(Store, person))->Humanoid;
			physics::RegisterCharacterSystems(Systems);
		}

		Vector3 Root() {
			return Frame(scene::RootOfHumanoid(Store, Humanoid)).Position;
		}

		void Tick(int count, const std::function<void()> &before = [] {}) {
			for (int tick = 0; tick < count; tick++) {
				before();
				Step(GRAVITY);
			}
		}
	};
}

TEST_CASE("a seated driver goes with the car, whoever is asking", "[physics][seats]") {
	std::vector<Vector3> ends;
	for (const auto kind : {scene::DriverKind::Player, scene::DriverKind::Bot, scene::DriverKind::Replay}) {
		INFO(static_cast<int>(kind));
		Ride ride;
		uint32_t lease = 0;
		if (kind == scene::DriverKind::Player) {
			const Entity ada = scene::AddPlayer(ride.Store, "Ada");
			REQUIRE(scene::SetPlayerCharacter(ride.Store, ada, ride.Store.ParentOf(ride.Humanoid)));
			lease = scene::PlayerDriverOf(ride.Store, ride.Humanoid, ada);
		} else {
			lease = scene::AcquireDriver(ride.Store, ride.Humanoid, kind, ecs::NULL_ENTITY);
		}
		REQUIRE(scene::Sit(ride.Store, ride.Seat, ride.Humanoid));
		int tick = 0;
		ride.Tick(240, [&] {
			const Vector3 move = tick++ < 120 ? Vector3{0, 0, -1} : Vector3{0.6f, 0, -0.8f};
			REQUIRE(scene::WriteIntent(ride.Store, ride.Humanoid, lease, move, false, {}));
		});
		const core::CFrame chassis = ride.Frame(ride.Built.Chassis);
		CHECK(chassis.Position.Z < -8.0f);
		CHECK(
			(ride.Root() - (chassis * core::CFrame(Vector3{0, scene::SEATED_HEIGHT, 0})).Position)
				.Magnitude() < 0.01f
		);
		CHECK(scene::CharacterStateOf(ride.Store, ride.Humanoid) == core::Name(scene::SEATED_STATE));
		ends.push_back(chassis.Position);

		// Out at speed: beside the car, still moving, the capsule solid again.
		const float speed = ride.Speed(ride.Built);
		REQUIRE(scene::WriteIntent(ride.Store, ride.Humanoid, lease, {}, true, {}));
		ride.Tick(1);
		REQUIRE(scene::HoldOf(ride.Store, ride.Humanoid) == nullptr);
		CHECK(ride.Store.Get<scene::Seat>(ride.Seat)->Occupant == ecs::NULL_ENTITY);
		CHECK((ride.Root() - ride.Frame(ride.Built.Chassis).Position).Magnitude() > 1.4f);
		const auto *moving = ride.Store.Get<scene::Motion>(scene::RootOfHumanoid(ride.Store, ride.Humanoid));
		REQUIRE(moving != nullptr);
		CHECK(moving->Linear.Magnitude() > 0.7f * speed);
	}
	CHECK(ends[0] == ends[1]);
	CHECK(ends[1] == ends[2]);
}

TEST_CASE("nobody gets out into a wall", "[physics][seats]") {
	Ride ride;
	REQUIRE(scene::Sit(ride.Store, ride.Seat, ride.Humanoid));
	ride.Tick(30);

	// A garage with no room in it, and one side of it open.
	const Entity left = ride.Box({-1.9f, 5, 0}, {0.3f, 5, 6}, 0.0f);
	(void)ride.Box({1.9f, 5, 0}, {0.3f, 5, 6}, 0.0f);
	(void)ride.Box({0, 5, -4.5f}, {2, 5, 0.3f}, 0.0f);
	(void)ride.Box({0, 5, 4.5f}, {2, 5, 0.3f}, 0.0f);
	(void)ride.Box({0, 4, 0}, {2, 0.3f, 5}, 0.0f);
	ride.Tick(1);
	const Vector3 before = ride.Root();
	REQUIRE(scene::LeaveSeat(ride.Store, ride.Seat));
	ride.Tick(10);
	CHECK(scene::HoldOf(ride.Store, ride.Humanoid) != nullptr);
	CHECK((ride.Root() - before).Magnitude() < 0.1f);

	ride.Store.DestroyInstance(left);
	ride.Tick(2);
	REQUIRE(scene::HoldOf(ride.Store, ride.Humanoid) == nullptr);
	CHECK(ride.Root().X < -1.5f);

	// A car that goes away leaves its driver where they can stand.
	Ride gone;
	REQUIRE(scene::Sit(gone.Store, gone.Seat, gone.Humanoid));
	gone.Tick(10);
	gone.Store.DestroyInstance(gone.Built.Chassis);
	gone.Tick(2);
	CHECK(scene::HoldOf(gone.Store, gone.Humanoid) == nullptr);
	CHECK(gone.Root().Y >= 2.4f);
}

TEST_CASE("out of a wide car is beside it, not on its roof", "[physics][seats]") {
	Ride ride;
	scene::Collider wide = *ride.Store.Get<scene::Collider>(ride.Built.Chassis);
	wide.Extent = {2.5f, 0.3f, 2.5f};
	ride.Store.Set(ride.Built.Chassis, wide);
	REQUIRE(scene::Sit(ride.Store, ride.Seat, ride.Humanoid));
	ride.Tick(30);
	REQUIRE(scene::LeaveSeat(ride.Store, ride.Seat));
	ride.Tick(1);
	REQUIRE(scene::HoldOf(ride.Store, ride.Humanoid) == nullptr);
	const Vector3 chassis = ride.Frame(ride.Built.Chassis).Position;
	const Vector3 out = ride.Root() - chassis;
	CHECK(std::hypot(out.X, out.Z) > 2.5f);
	CHECK(out.Y < 2.0f);
}
