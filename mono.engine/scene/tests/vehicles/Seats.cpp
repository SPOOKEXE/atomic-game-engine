// Seats: who may sit, whose lease drives the vehicle, and how walking intent
// becomes steering. Being carried and getting out is `physics`'s suite.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/CollisionGroups.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/CharacterHold.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Intent.hpp>
#include <engine/scene/vehicles/Seats.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.scene.seats")
TEST_DEPENDS("engine.scene.vehicles")

using namespace engine;
using namespace engine::scene;
using core::Vector3;
using ecs::Entity;
using ecs::NULL_ENTITY;

namespace {
	struct Lot {
		ecs::Store Store{"seats"};
		Entity Chassis;
		Entity Controller;
		Entity Driver;
		Entity Passenger;

		Lot() {
			RegisterSceneClasses();
			InstallServices(Store);
			PartDesc body;
			body.Simulated = true;
			body.Frame = core::CFrame(Vector3{10, 2, 0});
			Chassis = MakePart(Store, body);
			Store.SetParent(Chassis, WorkspaceOf(Store));
			Controller = Make("VehicleController", Chassis);
			Store.GetMutable<VehicleController>(Controller)->Chassis = Chassis;
			Driver = Make("Seat", Chassis);
			Store.GetMutable<Attachment>(Driver)->Frame = core::CFrame(Vector3{0, 0.5f, 0});
			SetReference(Driver, "Vehicle", Controller);
			Passenger = Make("Seat", Chassis);
		}

		Entity Make(const char *className, Entity parent) {
			const Entity made = Store.CreateInstance(ecs::Classes::Find(core::Name(className)), className);
			Store.SetParent(made, parent);
			return made;
		}
		bool SetReference(Entity instance, const char *property, Entity value) {
			return Store.SetProperty(instance, core::Name(property), &value, sizeof(value));
		}
		Entity Person() {
			return Store.Get<Character>(MakeCharacter(Store, {}))->Humanoid;
		}
		const VehicleIntent &Intent() {
			return *Store.Get<VehicleIntent>(Controller);
		}
	};
}

TEST_CASE("a seat holds one live character and gives up its capsule", "[scene][seats]") {
	Lot lot;
	ecs::Store &store = lot.Store;
	const Entity bot = lot.Person(), other = lot.Person();
	const Entity root = RootOfHumanoid(store, bot);
	const Collider before = *store.Get<Collider>(root);

	REQUIRE(lot.SetReference(lot.Passenger, "Occupant", bot));
	CHECK(SeatOf(store, bot) == lot.Passenger);
	CHECK(store.Get<Transform>(root)->Frame.Position == Vector3{10, 2 + SEATED_HEIGHT, 0});
	CHECK(store.Get<Collider>(root)->Mask == spatial::LayerMask::None());
	CHECK(store.Get<Collider>(root)->Layer == before.Layer);

	// Taken, held elsewhere, and not a character.
	CHECK_FALSE(Sit(store, lot.Passenger, other));
	CHECK_FALSE(Sit(store, lot.Driver, bot));
	CHECK_FALSE(Sit(store, lot.Driver, lot.Chassis));
	CHECK(Sit(store, lot.Passenger, bot));
	CHECK(DriveSeats(store) == 1);

	// Getting up leaves it held until somebody finds it room, and then it has
	// the mask its group has by now.
	REQUIRE(lot.SetReference(lot.Passenger, "Occupant", NULL_ENTITY));
	CHECK(HoldOf(store, bot) != nullptr);
	REQUIRE(RegisterCollisionGroup(store, "Ghosts") == CollisionGroupStatus::Ok);
	REQUIRE(SetCollisionGroupsCollidable(store, "Ghosts", "Default", false) == CollisionGroupStatus::Ok);
	REQUIRE(ReleaseCharacter(store, bot, core::CFrame(Vector3{1, 3, 1}), {4, 0, 0}));
	CHECK(HoldOf(store, bot) == nullptr);
	CHECK(store.Get<Collider>(root)->Mask == CollisionGroupsOf(store).MaskFor(0));
	CHECK(store.Get<Motion>(root)->Linear == Vector3{4, 0, 0});

	// Switched off, dead or jumping, nobody stays in.
	REQUIRE(Sit(store, lot.Passenger, other));
	store.GetMutable<Seat>(lot.Passenger)->Enabled = false;
	CHECK(DriveSeats(store) == 0);
	CHECK(SeatOf(store, other) == lot.Passenger);
	CHECK(store.Get<Seat>(lot.Passenger)->Occupant == NULL_ENTITY);
	CHECK_FALSE(Sit(store, lot.Passenger, bot));
	store.GetMutable<Seat>(lot.Passenger)->Enabled = true;
	REQUIRE(Sit(store, lot.Passenger, bot));
	(void)TakeDamage(store, bot, 1000.0f);
	CHECK(DriveSeats(store) == 0);
	REQUIRE(ReleaseCharacter(store, bot, {}, {}));
	CHECK_FALSE(Sit(store, lot.Passenger, bot));
}

TEST_CASE("a seated character has its collision group back when it gets up", "[scene][seats]") {
	Lot lot;
	ecs::Store &store = lot.Store;
	const Entity stays = lot.Person(), loses = lot.Person();
	for (const char *group : {"Red", "Blue"})
		REQUIRE(RegisterCollisionGroup(store, group) == CollisionGroupStatus::Ok);
	const auto join = [&](Entity person, const char *group) {
		Collider *body = store.GetMutable<Collider>(RootOfHumanoid(store, person));
		REQUIRE(
			SetCollisionGroup(CollisionGroupsOf(store), *body, core::Name(group)) == CollisionGroupStatus::Ok
		);
	};
	join(stays, "Blue");
	join(loses, "Red");
	REQUIRE(Sit(store, lot.Passenger, stays));
	REQUIRE(Sit(store, lot.Driver, loses));

	// Another group gets the bit of the one that goes.
	REQUIRE(RemoveCollisionGroup(store, "Red") == CollisionGroupStatus::Ok);
	REQUIRE(RegisterCollisionGroup(store, "Green") == CollisionGroupStatus::Ok);
	REQUIRE(RenameCollisionGroup(store, "Blue", "Navy") == CollisionGroupStatus::Ok);
	REQUIRE(SetCollisionGroupsCollidable(store, "Navy", "Green", false) == CollisionGroupStatus::Ok);
	for (const auto &[person, group] : {std::pair{stays, "Navy"}, std::pair{loses, "Default"}}) {
		INFO(group);
		REQUIRE(ReleaseCharacter(store, person, {}, {}));
		const Collider &body = *store.Get<Collider>(RootOfHumanoid(store, person));
		const auto &groups = CollisionGroupsOf(store);
		CHECK(CollisionGroupOf(store, body) == core::Name(group));
		CHECK(body.Mask == groups.MaskFor(groups.IndexOf(core::Name(group))));
	}
}

TEST_CASE("the driver's seat steers with the intent its occupant walks with", "[scene][seats]") {
	Lot lot;
	ecs::Store &store = lot.Store;
	const Entity bot = lot.Person();
	const uint32_t walking = AcquireDriver(store, bot, DriverKind::Bot, NULL_ENTITY);
	REQUIRE(Sit(store, lot.Driver, bot));

	const auto ask = [&](const Vector3 &move) {
		REQUIRE(WriteIntent(store, bot, walking, move, false, {}));
		REQUIRE(DriveSeats(store) == 1);
		return VehicleCommandOf(store, lot.Controller);
	};
	CHECK(ask({0, 0, -1}) == VehicleCommand{0.0f, 1.0f, 0.0f, false});
	CHECK(ask({1, 0, 0}) == VehicleCommand{1.0f, 0.0f, 0.0f, false});
	CHECK(ask({-0.5f, 0, 0.5f}).Throttle == Catch::Approx(-std::sqrt(0.5f)));
	CHECK(ask({0, 0, 0}) == VehicleCommand{});
	CHECK(lot.Intent().Kind == DriverKind::Bot);
	CHECK(lot.Intent().Holder == bot);

	// A jump gets up and lets go of the wheel.
	REQUIRE(ask({0, 0, -1}).Throttle == 1.0f);
	REQUIRE(WriteIntent(store, bot, walking, {}, true, {}));
	CHECK(DriveSeats(store) == 0);
	CHECK(VehicleDriverOf(store, lot.Controller) == DriverKind::None);
	CHECK(VehicleCommandOf(store, lot.Controller) == VehicleCommand{});

	// A player takes the wheel from a script, and not from another player.
	const Entity ada = AddPlayer(store, "Ada"), bob = AddPlayer(store, "Bob");
	const auto sit = [&](Entity seat, Entity player) {
		const Entity model = LoadCharacter(store, player);
		REQUIRE(Sit(store, seat, store.Get<Character>(model)->Humanoid));
	};
	const uint32_t script = AcquireVehicleDriver(store, lot.Controller, DriverKind::Script, NULL_ENTITY);
	REQUIRE(script != 0);
	sit(lot.Driver, ada);
	REQUIRE(DriveSeats(store) == 1);
	CHECK(lot.Intent().Kind == DriverKind::Player);
	CHECK(lot.Intent().Holder == ada);
	CHECK_FALSE(WriteVehicleIntent(store, lot.Controller, script, {}));
	REQUIRE(lot.SetReference(lot.Passenger, "Vehicle", lot.Controller));
	sit(lot.Passenger, bob);
	REQUIRE(DriveSeats(store) == 2);
	CHECK(lot.Intent().Holder == ada);

	// Once Ada's character is no longer hers, the wheel is the bot's it became.
	REQUIRE(SetPlayerCharacter(store, ada, NULL_ENTITY));
	REQUIRE(DriveSeats(store) == 2);
	CHECK(lot.Intent().Holder != ada);
}
