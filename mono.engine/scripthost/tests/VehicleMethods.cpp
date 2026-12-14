// Driving a vehicle, seating somebody in it and making them limp, through a real
// VM of each language. What the car does about it is `physics`'s suite.

#include <engine/ecs/Store.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Ragdoll.hpp>
#include <engine/scene/vehicles/Seats.hpp>
#include <engine/scene/vehicles/Vehicles.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.scripthost.vehicles")
TEST_TIER("fast")

using namespace engine;
using script::Language;

TEST_CASE("a vehicle, its seat and a ragdoll are used alike from both languages", "[script][vehicles]") {
	for (const Language language : {Language::Luau, Language::JavaScript}) {
		INFO(static_cast<int>(language));
		scene::RegisterSceneClasses();
		ecs::Store store("vehicle-methods");
		const auto workspace = scene::InstallServices(store);
		const auto model = scene::MakeCharacter(store, {});
		REQUIRE(store.SetInstanceName(model, "Person"));
		const auto runtime = script::MakeRuntime(store, language);
		const char *source = language == Language::Luau ? R"(
local chassis = Instance.new('Part')
chassis.Name = 'Car'
chassis.Parent = workspace
local car = Instance.new('VehicleController')
car.Name = 'Controller'
car.Chassis = chassis
car.Parent = chassis
assert(car.Driver == 'None')
assert(not car:StopDriving())
assert(car:Drive(-2, 0.5, 0.25, true))
assert(car.Driver == 'Script' and car.Steering == -1 and car.Throttle == 0.5)
assert(car.Brake == 0.25 and car.Handbrake)
assert(not car:Drive(0 / 0, 1))
assert(car:Drive(0, 1) and car.Brake == 0 and not car.Handbrake)
assert(car:StopDriving())
assert(car.Driver == 'None' and car.Throttle == 0)
assert(not pcall(function() chassis:Drive(0, 1) end))
assert(not pcall(function() car.Throttle = 1 end))

local seat = Instance.new('Seat')
seat.Vehicle = car
seat.Parent = chassis
local person = workspace.Person
seat.Occupant = person.Humanoid
assert(seat.Occupant == person.Humanoid)

local ragdoll = Instance.new('RagdollController')
ragdoll.Name = 'Ragdoll'
ragdoll.Mass = 60
ragdoll.Parent = person
local limb = Instance.new('RagdollLimb')
limb.Bone = 'Torso'
limb.Group = 'Body'
limb.Shape = Enum.ShapeKind.Capsule
limb.UpperAngles = Vector3.new(10, 20, 30)
limb.Parent = ragdoll
assert(limb.Bone == 'Torso' and limb.Shape == Enum.ShapeKind.Capsule)
assert(not ragdoll.Limp and not ragdoll.Blocked and ragdoll.Revision == 0)
assert(not pcall(function() ragdoll.Limp = true end))
ragdoll.Active = true
assert(ragdoll.Active)
)"
														: R"(
const check = (good, what) => { if (!good) throw new Error(what); };
const raises = (body) => { try { body(); } catch (_) { return true; } return false; };
const chassis = Instance.new('Part');
chassis.Name = 'Car';
chassis.Parent = workspace;
const car = Instance.new('VehicleController');
car.Name = 'Controller';
car.Chassis = chassis;
car.Parent = chassis;
check(car.Driver === 'None', 'no driver');
check(!car.StopDriving(), 'nothing to stop');
check(car.Drive(-2, 0.5, 0.25, true), 'drive');
check(car.Driver === 'Script' && car.Steering === -1 && car.Throttle === 0.5, 'asked');
check(car.Brake === 0.25 && car.Handbrake, 'brakes');
check(!car.Drive(NaN, 1), 'nan');
check(car.Drive(0, 1) && car.Brake === 0 && !car.Handbrake, 'again');
check(car.StopDriving(), 'stop');
check(car.Driver === 'None' && car.Throttle === 0, 'stopped');
check(raises(() => chassis.Drive(0, 1)), 'class');
check(raises(() => { car.Throttle = 1; }), 'read only');

const seat = Instance.new('Seat');
seat.Vehicle = car;
seat.Parent = chassis;
const person = workspace.FindFirstChild('Person');
seat.Occupant = person.FindFirstChild('Humanoid');
check(seat.Occupant.Name === 'Humanoid', 'occupant');

const ragdoll = Instance.new('RagdollController');
ragdoll.Name = 'Ragdoll';
ragdoll.Mass = 60;
ragdoll.Parent = person;
const limb = Instance.new('RagdollLimb');
limb.Bone = 'Torso';
limb.Group = 'Body';
limb.Shape = Enum.ShapeKind.Capsule;
limb.UpperAngles = Vector3.new(10, 20, 30);
limb.Parent = ragdoll;
check(limb.Bone === 'Torso' && limb.Shape.Name === 'Capsule', 'limb');
check(!ragdoll.Limp && !ragdoll.Blocked && ragdoll.Revision === 0, 'upright');
check(raises(() => { ragdoll.Limp = true; }), 'read only');
ragdoll.Active = true;
check(ragdoll.Active, 'active');
)";
		const bool ran = runtime->Run(source, "vehicles");
		INFO(runtime->LastError());
		REQUIRE(ran);

		const ecs::Entity humanoid = store.Get<scene::Character>(model)->Humanoid;
		CHECK(scene::SeatOf(store, humanoid) != ecs::NULL_ENTITY);
		const ecs::Entity ragdoll = store.FindFirstChild(model, "Ragdoll");
		REQUIRE(scene::RagdollHumanoid(store, ragdoll) == humanoid);
		const auto limbs = scene::RagdollLimbs(store, ragdoll);
		REQUIRE(limbs.size() == 1);
		CHECK(limbs[0].Limb.Shape == scene::ShapeKind::Capsule);
		CHECK(limbs[0].Limb.UpperAngles == core::Vector3{10, 20, 30});
	}
}
