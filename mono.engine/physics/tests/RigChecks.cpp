// What Studio is told about a vehicle or a ragdoll before it plays, and how a
// wheel is doing while it does.

#include "fixtures/VehicleWorld.hpp"

#include <engine/physics/RigChecks.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Ragdoll.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <string_view>

TEST_SUITE_ID("engine.physics.rig-checks")
TEST_DEPENDS("engine.physics.vehicles")
TEST_DEPENDS("engine.physics.ragdolls")

using namespace engine;
using core::Vector3;
using ecs::Entity;
using physics::testing::Car;
using physics::testing::VehicleWorld;

namespace {
	bool Says(const std::vector<physics::RigProblem> &problems, Entity instance, std::string_view words) {
		for (const physics::RigProblem &problem : problems)
			if (problem.Instance == instance && problem.Text.find(words) != std::string::npos) return true;
		return false;
	}

	Entity Make(ecs::Store &store, const char *className, Entity parent) {
		const Entity made = store.CreateInstance(ecs::Classes::Find(core::Name(className)), className);
		store.SetParent(made, parent);
		return made;
	}
}

TEST_CASE(
	"a vehicle is told what keeps it from driving, and its wheels what they stand on", "[physics][vehicles]"
) {
	VehicleWorld world(60.0f);
	const Car car = world.Build({0, 0, 0});
	CHECK(physics::CheckVehicles(world.Store).empty());
	world.Run(1.0f);
	const auto wheels = physics::InspectWheels(world.Store);
	REQUIRE(wheels.size() == 4);
	for (const physics::WheelRow &wheel : wheels) {
		CHECK(wheel.Vehicle == car.Controller);
		CHECK(wheel.Ground == world.Floor);
		CHECK(wheel.Load > 0.0f);
	}

	// No drive, an anchored chassis, a wheel on nothing and a car with no chassis.
	for (const Entity joint : car.Joints)
		world.Store.GetMutable<scene::VehicleWheel>(joint)->DriveShare = 0.0f;
	CHECK(Says(physics::CheckVehicles(world.Store), car.Controller, "no wheel with a drive share"));
	world.Store.Remove<scene::Simulated>(car.Chassis);
	const Entity loose = world.Box({20, 1, 0}, {0.4f, 0.15f, 0.4f}, 25.0f);
	const Entity stray = world.Join(
		"WheelConstraint",
		world.Attach(world.Box({20, 2, 0}, {1, 0.3f, 1}, 100.0f)),
		world.Attach(loose),
		[](auto &) {}
	);
	world.Store.Set(stray, scene::VehicleWheel{});
	const Entity bare = Make(world.Store, "VehicleController", world.Workspace);
	const auto problems = physics::CheckVehicles(world.Store);
	CHECK(Says(problems, car.Controller, "anchored"));
	CHECK(Says(problems, stray, "joins no vehicle"));
	CHECK(Says(problems, bare, "no chassis"));
	CHECK(physics::InspectWheels(world.Store)[4].Vehicle == ecs::NULL_ENTITY);
}

TEST_CASE(
	"a ragdoll is told which limbs it leaves out, which collide, and where it cannot rise",
	"[physics][ragdoll]"
) {
	VehicleWorld world(60.0f);
	scene::CharacterDesc person;
	const Entity model = scene::MakeCharacter(world.Store, person);
	const Entity controller = Make(world.Store, "RagdollController", model);
	world.Run(0.5f);
	CHECK(physics::CheckRagdolls(world.Store).empty());
	const auto limbs = physics::PreviewRagdoll(world.Store, controller);
	REQUIRE(limbs.size() == scene::R6RagdollLimbs().size());
	CHECK(limbs[0].LowerAngles == Vector3{});
	for (size_t at = 1; at < limbs.size(); at++) {
		CHECK(limbs[at].Parent == 0);
		CHECK(limbs[at].UpperAngles.X > limbs[at].LowerAngles.X);
	}

	// Authored limbs: one on a bone the rig lacks, one with its limits the wrong way
	// round, and two arms wide enough to meet across the chest.
	const auto limb = [&](const char *bone, const char *parent, Vector3 size) {
		const Entity made = Make(world.Store, "RagdollLimb", controller);
		scene::RagdollLimb row;
		row.Bone = core::Name(bone);
		if (parent != nullptr) row.ParentBone = core::Name(parent);
		row.Size = size;
		world.Store.Set(made, row);
		return made;
	};
	(void)limb("Torso", nullptr, {2, 2, 1});
	const Entity nowhere = limb("Tail", "Torso", {1, 1, 1});
	const Entity backwards = limb("Head", "Torso", {1, 1, 1});
	world.Store.GetMutable<scene::RagdollLimb>(backwards)->LowerAngles = {50, 0, 0};
	const Entity left = limb("LeftShoulder", "Torso", {5, 1, 1});
	const Entity right = limb("RightShoulder", "Torso", {5, 1, 1});
	auto problems = physics::CheckRagdolls(world.Store);
	CHECK(Says(problems, nowhere, "left out"));
	CHECK(Says(problems, backwards, "lower limit above"));
	CHECK(Says(problems, controller, "LeftShoulder and RightShoulder overlap"));
	for (const Entity upper : {left, right, backwards})
		world.Store.GetMutable<scene::RagdollLimb>(upper)->Group = core::Name("Upper");
	CHECK_FALSE(Says(physics::CheckRagdolls(world.Store), controller, "overlap"));

	// Buried, so there is nowhere to stand.
	(void)world.Box({0, 2.5f, 0}, {8, 8, 8}, 0.0f);
	world.Step(0.0f);
	CHECK(Says(physics::CheckRagdolls(world.Store), controller, "no room to get up"));

	const Entity lost = Make(world.Store, "RagdollController", world.Workspace);
	CHECK(Says(physics::CheckRagdolls(world.Store), lost, "not on a character"));
}
