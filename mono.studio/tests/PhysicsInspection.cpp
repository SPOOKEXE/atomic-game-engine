// What the Physics Profiler's live tabs read of a world that has stepped: the
// pairs touching, what each joint carries, the destruction counters, and the
// problems listed before play.

#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/BreakGroup.hpp>
#include <engine/scene/CollisionGroups.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <limits>
#include <string>
#include <studio/PhysicsInspection.hpp>

TEST_SUITE_ID("studio.physicsinspection")
TEST_DEPENDS("engine.physics.breakreports")

using engine::core::Name;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::Store;
using namespace engine::scene;
using namespace studio;

namespace {
	struct Yard {
		Store World{"studio.physicsinspection"};
		engine::ecs::Scheduler Systems;
		Entity Workspace;

		Yard() {
			RegisterSceneComponents();
			RegisterSceneClasses();
			Workspace = InstallServices(World);
			engine::physics::PreparePhysicsWorld(World, 4.0f);
			engine::physics::RegisterPhysicsSystems(Systems);
			PrepareGravity(World);
			RegisterGravitySystem(Systems);
		}

		Entity Box(const char *, Vector3 at, Vector3 size, bool anchored) {
			const Entity part =
				MakePart(World, {.Frame = engine::core::CFrame{at}, .Size = size, .Simulated = !anchored});
			REQUIRE(World.SetParent(part, Workspace));
			return part;
		}

		Entity Make(const char *className, const char *name, Entity parent) {
			const Entity made = World.CreateInstance(engine::ecs::Classes::Find(Name(className)), name);
			REQUIRE(World.SetParent(made, parent));
			return made;
		}

		void Run(int ticks) {
			for (int tick = 0; tick < ticks; tick++)
				Systems.Tick(World, 1.0f / 60.0f);
		}
	};

	bool Says(const std::vector<PhysicsProblem> &problems, Entity instance, const std::string &text) {
		return std::any_of(problems.begin(), problems.end(), [&](const PhysicsProblem &problem) {
			return problem.Instance == instance && problem.Text.find(text) != std::string::npos;
		});
	}
}

TEST_CASE("the profiler reads contacts, joints, destruction and problems", "[studio][physics]") {
	Yard yard;
	Store &world = yard.World;
	const Entity floor = yard.Box("Floor", {0, -0.5f, 0}, {40, 1, 40}, true);
	const Entity crate = yard.Box("Crate", {0, 0.5f, 0}, {1, 1, 1}, false);

	// A hanging weight that pulls on its rope, and one rope that breaks at once.
	const Entity beam = yard.Box("Beam", {6, 6, 0}, {1, 1, 1}, true);
	const auto hang = [&](float x, float breakForce) {
		const Entity weight = yard.Box("Weight", {x, 4, 0}, {1, 1, 1}, false);
		const Entity top = yard.Make("Attachment", "Top", beam);
		world.GetMutable<Attachment>(top)->Frame = engine::core::CFrame{Vector3{x - 6, -0.5f, 0}};
		const Entity bottom = yard.Make("Attachment", "Bottom", weight);
		world.GetMutable<Attachment>(bottom)->Frame = engine::core::CFrame{Vector3{0, 0.5f, 0}};
		const Entity rope = yard.Make("BallSocketConstraint", "Rope", beam);
		Constraint *joint = world.GetMutable<Constraint>(rope);
		joint->Attachment0 = top;
		joint->Attachment1 = bottom;
		joint->BreakForce = breakForce;
		return rope;
	};
	const Entity holds = hang(6, 0);
	const Entity snaps = hang(9, 1);

	// Problems: limits the wrong way round, an uncapped motor, a weld to nothing,
	// limits that are not numbers, and a group larger than the world allows.
	const Entity backwards = yard.Make("BallSocketConstraint", "Backwards", beam);
	{
		Constraint *joint = world.GetMutable<Constraint>(backwards);
		joint->Linear[1] = ConstraintMotion::Limited;
		joint->LinearLower[1] = 2;
		joint->LinearUpper[1] = 1;
		joint->AngularActuator = ConstraintActuator::Motor;
		joint->MaxTorque = std::numeric_limits<float>::infinity();
	}
	const Entity loose = yard.Make("WeldConstraint", "Loose", beam);
	world.Set(loose, WeldConstraint{beam, engine::ecs::NULL_ENTITY});
	world.Set(crate, BreakLimits{.Impulse = std::numeric_limits<float>::quiet_NaN()});
	const Entity wall = yard.Make("BreakGroup", "Wall", yard.Workspace);
	REQUIRE(
		BakePieces(world, wall, yard.Box("Whole", {-6, 1, 0}, {4, 2, 0.5f}, true), {4, 2, 1}, floor) == 8
	);
	world.SetResource(DestructionLimits{.GroupPieces = 6});

	yard.Run(30);

	size_t total = 0;
	const std::vector<ContactRow> contacts = InspectContacts(world, 1, total);
	CHECK(total >= 1);
	REQUIRE(contacts.size() == 1);
	CHECK(
		((contacts[0].A == floor && contacts[0].B == crate) ||
		 (contacts[0].A == crate && contacts[0].B == floor))
	);
	CHECK(contacts[0].Points >= 1);
	CHECK(std::abs(contacts[0].Normal.Y) > 0.99f);

	const std::vector<JointRow> joints = InspectJoints(world);
	const auto row = [&](Entity joint) {
		const auto found = std::find_if(joints.begin(), joints.end(), [&](const JointRow &each) {
			return each.Joint == joint;
		});
		REQUIRE(found != joints.end());
		return *found;
	};
	CHECK(row(holds).Active);
	CHECK(row(holds).Force > 5.0f);
	CHECK(row(snaps).Broken);
	CHECK_FALSE(row(snaps).Active);
	CHECK(row(loose).Weld);
	CHECK_FALSE(row(loose).Active);
	CHECK(std::is_sorted(joints.begin(), joints.end(), [](const JointRow &a, const JointRow &b) {
		return a.Joint.Id < b.Joint.Id;
	}));

	// The wall is over its limit, so cutting it loose is refused and counted.
	CHECK(ReleaseBreakGroup(world, wall) == 0);
	const DestructionView destruction = InspectDestruction(world);
	CHECK(destruction.Limits.GroupPieces == 6);
	CHECK(destruction.State.Refused == 1);
	REQUIRE(destruction.Groups.size() == 1);
	CHECK(destruction.Groups[0].Group == wall);
	CHECK(destruction.Groups[0].Standing == 8);
	CHECK(destruction.Groups[0].Links == 4 + 6 + 4);

	const std::vector<PhysicsProblem> problems = ValidatePhysics(world);
	CHECK(Says(problems, backwards, "has no Attachment0"));
	CHECK(Says(problems, backwards, "linear limit on Y"));
	CHECK(Says(problems, backwards, "no torque cap"));
	CHECK(Says(problems, loose, "missing a part"));
	CHECK(Says(problems, crate, "not finite"));
	CHECK(Says(problems, wall, "8 pieces, over the world's 6"));
	CHECK_FALSE(Says(problems, holds, ""));
	CHECK(
		std::is_sorted(
			problems.begin(), problems.end(), [](const PhysicsProblem &a, const PhysicsProblem &b) {
				return a.Instance.Id < b.Instance.Id;
			}
		)
	);

	for (int at = 0; at < 30; at++)
		REQUIRE(RegisterCollisionGroup(world, "Group" + std::to_string(at)) == CollisionGroupStatus::Ok);
	CHECK_FALSE(Says(ValidatePhysics(world), engine::ecs::NULL_ENTITY, "collision groups"));
	REQUIRE(RegisterCollisionGroup(world, "Last") == CollisionGroupStatus::Ok);
	CHECK(Says(ValidatePhysics(world), engine::ecs::NULL_ENTITY, "all 32 collision groups are taken"));
}
