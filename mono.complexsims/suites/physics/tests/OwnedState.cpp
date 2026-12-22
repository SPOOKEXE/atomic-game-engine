// A player's word about a vehicle it owns: believed while it is plausible, put
// back whole when it is not, and not asked again after too much of that.

#include "fixtures/VehicleWorld.hpp"

#include <engine/physics/OwnedState.hpp>
#include <engine/scene/Ownership.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <functional>
#include <limits>

TEST_SUITE_ID("engine.physics.owned-state")
TEST_DEPENDS("engine.physics.vehicles")

using namespace engine;
using core::Vector3;
using physics::OwnedStateGuard;
using physics::OwnedStateResult;
using physics::testing::Car;
using physics::testing::VehicleWorld;

namespace {
	struct OwnedCar : VehicleWorld {
		Car Built;
		ecs::Entity Ada;
		std::vector<ecs::Entity> Parts;

		OwnedCar() : VehicleWorld(60.0f) {
			Built = Build({0, 0, 0});
			Ada = scene::AddPlayer(Store, "Ada");
			Run(1.0f);
			REQUIRE(scene::SetNetworkOwner(Store, Built.Chassis, Ada));
			Parts = scene::ConstrainedAssembly(Store, Built.Chassis);
			REQUIRE(Parts.size() == 5);
		}

		// One tick of the server, with `claim` standing in for what arrived.
		OwnedStateResult Claim(OwnedStateGuard &guard, const std::function<void()> &claim) {
			Step(GRAVITY);
			(void)guard.Begin(Store);
			claim();
			return guard.Check(Store);
		}

		void Shift(ecs::Entity part, const Vector3 &by, const Vector3 &faster = {}) {
			scene::Transform placed = *Store.Get<scene::Transform>(part);
			placed.Frame.Position = placed.Frame.Position + by;
			Store.Set(part, placed);
			// A body at rest has no `Motion`.
			const auto *had = Store.Get<scene::Motion>(part);
			scene::Motion moving = had == nullptr ? scene::Motion{} : *had;
			moving.Linear = moving.Linear + faster;
			Store.Set(part, moving);
		}
	};
}

TEST_CASE("a plausible claim stands and a bad one is put back whole", "[physics][owned-state]") {
	OwnedCar car;
	OwnedStateGuard guard;
	CHECK(car.Claim(guard, [] {}).Accepted == 0);

	const Vector3 nudge{0.3f, 0, 0}, push{1, 0, 0};
	const float at = car.Frame(car.Built.Chassis).Position.X;
	const OwnedStateResult good = car.Claim(guard, [&] {
		for (const ecs::Entity part : car.Parts)
			car.Shift(part, nudge, push);
	});
	CHECK(good.Accepted == 1);
	CHECK(good.Corrected == 0);
	CHECK(car.Frame(car.Built.Chassis).Position.X > at + 0.25f);

	// Plausible steps that add up to a faster car than there is.
	const OwnedStateResult creep = [&] {
		OwnedStateResult result;
		for (int tick = 0; tick < 30 && result.Corrected == 0; tick++)
			result = car.Claim(guard, [&] {
				for (const ecs::Entity part : car.Parts)
					car.Shift(part, {0.3f, 0, 0});
			});
		return result;
	}();
	CHECK(creep.Corrected == 1);

	const float nothing = std::numeric_limits<float>::quiet_NaN();
	const ecs::Entity chassis = car.Built.Chassis, wheel = car.Built.Wheels[1];
	const std::pair<const char *, std::function<void()>> bad[] = {
		{"not a number", [&] { car.Shift(chassis, {nothing, 0, 0}); }},
		{"too far",
		 [&] {
			 for (const ecs::Entity part : car.Parts)
				 car.Shift(part, {0, 0, -40});
		 }},
		{"too fast", [&] { car.Shift(chassis, {}, {0, 0, -900}); }},
		{"too sudden", [&] { car.Shift(chassis, {}, {0, 0, -60}); }},
		{"a wheel without its car", [&] { car.Shift(wheel, {0, 2, 0}); }},
		{"no rotation", [&] {
			 scene::Transform placed = *car.Store.Get<scene::Transform>(wheel);
			 placed.Frame.QuaternionX = placed.Frame.QuaternionY = 0.0f;
			 placed.Frame.QuaternionZ = placed.Frame.QuaternionW = 0.0f;
			 car.Store.Set(wheel, placed);
		 }},
	};
	for (const auto &[why, claim] : bad) {
		INFO(why);
		std::vector<core::CFrame> before;
		const OwnedStateResult result = car.Claim(guard, [&] {
			for (const ecs::Entity part : car.Parts)
				before.push_back(car.Frame(part));
			// A good part does not carry a bad one through.
			car.Shift(car.Built.Wheels[0], {0.01f, 0, 0});
			claim();
		});
		CHECK(result.Corrected == 1);
		CHECK(result.Accepted == 0);
		for (size_t part = 0; part < car.Parts.size(); part++)
			CHECK(car.Frame(car.Parts[part]).Position == before[part].Position);
		CHECK(scene::NetworkOwnerOf(car.Store, chassis) == car.Ada);
	}
}

TEST_CASE("a player corrected too often, or no longer driving, loses the car", "[physics][owned-state]") {
	OwnedCar car;
	physics::OwnedStateLimits limits;
	limits.Strikes = 3;
	limits.ForgiveTicks = 5;
	OwnedStateGuard guard(limits);
	const auto cheat = [&] { return car.Claim(guard, [&] { car.Shift(car.Built.Chassis, {0, 50, 0}); }); };
	const auto owner = [&](ecs::Entity part) { return scene::NetworkOwnerOf(car.Store, part); };

	// Two, then long enough to be forgiven, then two more.
	CHECK(cheat().Revoked == 0);
	CHECK(cheat().Revoked == 0);
	for (int tick = 0; tick < 12; tick++)
		(void)car.Claim(guard, [] {});
	CHECK(cheat().Revoked == 0);
	CHECK(cheat().Revoked == 0);
	CHECK(owner(car.Built.Chassis) == car.Ada);
	CHECK(cheat().Revoked == 1);
	for (const ecs::Entity part : car.Parts)
		CHECK(owner(part) == ecs::NULL_ENTITY);

	// A car driven by one player is not another's to move.
	const ecs::Entity bob = scene::AddPlayer(car.Store, "Bob");
	REQUIRE(scene::SetNetworkOwner(car.Store, car.Built.Chassis, car.Ada));
	scene::VehicleIntent intent = *car.Store.Get<scene::VehicleIntent>(car.Built.Controller);
	intent.Kind = scene::DriverKind::Player;
	intent.Holder = car.Ada;
	car.Store.Set(car.Built.Controller, intent);
	CHECK(guard.Begin(car.Store) == 0);
	CHECK(owner(car.Built.Wheels[0]) == car.Ada);
	intent.Holder = bob;
	car.Store.Set(car.Built.Controller, intent);
	CHECK(guard.Begin(car.Store) == 1);
	CHECK(owner(car.Built.Wheels[0]) == ecs::NULL_ENTITY);
}
