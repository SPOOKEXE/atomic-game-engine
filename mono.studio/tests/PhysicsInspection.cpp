// What the Physics Profiler's live tabs read of a world that has stepped: the
// pairs touching, what each joint carries, the destruction counters, and the
// problems listed before play.

#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/BreakGroup.hpp>
#include <engine/scene/CollisionGroups.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Ragdoll.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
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

TEST_CASE("the overlay draws contacts, joints, mass and sleep, and limit handles drag", "[studio][physics]") {
	Yard yard;
	Store &world = yard.World;
	yard.Box("Floor", {0, -0.5f, 0}, {40, 1, 40}, true);
	const Entity crate = yard.Box("Crate", {0, 0.5f, 0}, {1, 1, 1}, false);
	const Entity beam = yard.Box("Beam", {6, 6, 0}, {1, 1, 1}, true);
	const Entity slider = yard.Box("Slider", {6, 4, 0}, {1, 1, 1}, false);
	const Entity top = yard.Make("Attachment", "Top", beam);
	const Entity bottom = yard.Make("Attachment", "Bottom", slider);
	const Entity joint = yard.Make("BallSocketConstraint", "Joint", beam);
	{
		Constraint *held = world.GetMutable<Constraint>(joint);
		held->Attachment0 = top;
		held->Attachment1 = bottom;
		held->Linear[1] = ConstraintMotion::Limited;
		held->LinearLower[1] = -3;
		held->LinearUpper[1] = 0;
		held->Angular[2] = ConstraintMotion::Limited;
		held->AngularLower[2] = -0.5f;
		held->AngularUpper[2] = 0.5f;
	}
	yard.Run(10);

	const auto count = [&](PhysicsOverlayWants wants, float reach = 100.0f, size_t limit = 100000) {
		return PhysicsOverlayLines(world, wants, {0, 2, 10}, reach, limit).size();
	};
	// A resting box has four corners on the floor: a mark and a normal each.
	CHECK(count({.Contacts = true}) >= 4 * 4);
	// Three axes, the line between the ends, the linear limit, and the arc.
	CHECK(count({.Joints = true}) == 3 + 1 + 1 + 2 + 12);
	CHECK(count({.Mass = true}) == 3 * 2);
	CHECK(count({.Contacts = true, .Joints = true}, 0.5f) == 0);
	CHECK(count({.Contacts = true, .Joints = true, .Mass = true, .Sleep = true}, 100.0f, 7) == 7);
	// Asleep, the crate is outlined as a box in its sleeping set's colour.
	yard.Run(300);
	CHECK(world.Resource<engine::physics::PhysicsWorld>()->Sleeping(crate));
	CHECK(count({.Sleep = true}) >= 12);

	const engine::core::CFrame frame = ResolveAttachment(world, top);
	const std::vector<LimitHandle> handles = LimitHandles(*world.Get<Constraint>(joint), frame);
	REQUIRE(handles.size() == 4);
	CHECK(handles[0].Axis == 1);
	CHECK_FALSE(handles[0].Angular);
	CHECK(handles[0].Position.Y == Catch::Approx(frame.Position.Y - 3.0f));
	CHECK(handles[1].Position.Y == Catch::Approx(frame.Position.Y));
	CHECK(handles[3].Angular);
	CHECK(handles[3].Upper);
	CHECK(handles[3].Value == Catch::Approx(0.5f));

	// Forty pixels along a direction that spans twenty is two of its units.
	CHECK(LimitDragDelta(40.0f, 20.0f) == Catch::Approx(2.0f));
	CHECK(LimitDragDelta(40.0f, 0.5f) == 0.0f);
	const Constraint before = *world.Get<Constraint>(joint);
	const auto lowered = WithLimit(before, handles[1], -1.0f);
	REQUIRE(lowered.has_value());
	CHECK(lowered->LinearUpper[1] == -1.0f);
	// An end never passes the other, and an angle stays within a turn.
	CHECK(WithLimit(before, handles[1], -9.0f)->LinearUpper[1] == -3.0f);
	CHECK(WithLimit(before, handles[3], 9.0f)->AngularUpper[2] == Catch::Approx(3.14159265f));
	CHECK_FALSE(WithLimit(before, handles[0], std::numeric_limits<float>::quiet_NaN()).has_value());
}

TEST_CASE(
	"before play it finds rigid loops, unswept shapes and ragdoll limbs that meet", "[studio][physics]"
) {
	Yard yard;
	Store &world = yard.World;
	const Entity a = yard.Box("A", {0, 1, 0}, {1, 1, 1}, false);
	const Entity b = yard.Box("B", {2, 1, 0}, {1, 1, 1}, false);
	const Entity c = yard.Box("C", {4, 1, 0}, {1, 1, 1}, false);
	const auto weld = [&](Entity first, Entity second, float x) {
		const Entity made = yard.Make("Weld", "Weld", first);
		world.Set(made, JointInstance{first, second, engine::core::CFrame{Vector3{x, 0, 0}}, {}});
		return made;
	};
	const Entity first = weld(a, b, 2);
	const Entity second = weld(b, c, 2);
	CHECK(ValidatePhysics(world).empty());
	// The loop is told of once, at whichever of its welds is reached last.
	const Entity wrong = weld(a, c, 5);
	const std::vector<PhysicsProblem> loop = ValidatePhysics(world);
	REQUIRE(loop.size() == 1);
	CHECK((loop[0].Instance == first || loop[0].Instance == second || loop[0].Instance == wrong));
	CHECK(loop[0].Text.find("closes a loop") != std::string::npos);

	const Entity rock = yard.Box("Rock", {0, 5, 0}, {1, 1, 1}, false);
	world.GetMutable<Collider>(rock)->Shape = ShapeKind::Mesh;
	CHECK(Says(ValidatePhysics(world), rock, "moving mesh"));
	world.GetMutable<RigidBody>(rock)->Detection = CollisionDetection::Discrete;
	CHECK_FALSE(Says(ValidatePhysics(world), rock, ""));
	world.GetMutable<Collider>(rock)->Shape = ShapeKind::Hull;
	world.GetMutable<RigidBody>(rock)->Detection = CollisionDetection::Continuous;
	CHECK(Says(ValidatePhysics(world), rock, "not baked"));

	CharacterDesc person;
	person.Frame = engine::core::CFrame(Vector3{10, 0, 0});
	const Entity model = MakeCharacter(world, person);
	const Entity controller = yard.Make("RagdollController", "Ragdoll", model);
	CHECK_FALSE(Says(ValidatePhysics(world), controller, ""));
	std::vector<Entity> limbs;
	for (const RagdollLimb &limb : R6RagdollLimbs()) {
		const Entity made = yard.Make("RagdollLimb", "Limb", controller);
		world.Set(made, limb);
		limbs.push_back(made);
	}
	CHECK_FALSE(Says(ValidatePhysics(world), controller, ""));
	RagdollLimb *last = world.GetMutable<RagdollLimb>(limbs.back());
	last->Size = {4, 4, 4};
	last->Group = Name();
	CHECK(Says(ValidatePhysics(world), controller, "overlap where it stands"));
	last->Bone = Name("NoSuchBone");
	CHECK(Says(ValidatePhysics(world), limbs.back(), "left out"));
}

TEST_CASE("the overlay draws wheels on the ground and the limbs a ragdoll would make", "[studio][physics]") {
	Yard yard;
	Store &world = yard.World;
	yard.Box("Floor", {0, -0.5f, 0}, {40, 1, 40}, true);
	const auto count = [&](PhysicsOverlayWants wants) {
		return PhysicsOverlayLines(world, wants, {0, 2, 10}, 100.0f, 100000).size();
	};

	// A wheel hung from a chassis no controller drives, held up off the floor.
	const Entity chassis = yard.Box("Chassis", {0, 3, 0}, {2, 0.5f, 4}, true);
	const Entity wheel = yard.Box("Wheel", {0, 2, 0}, {0.8f, 0.3f, 0.8f}, false);
	const Entity axle = yard.Make("WheelConstraint", "Axle", wheel);
	{
		Constraint *held = world.GetMutable<Constraint>(axle);
		held->Attachment0 = yard.Make("Attachment", "Mount", chassis);
		held->Attachment1 = yard.Make("Attachment", "Hub", wheel);
	}
	CHECK(count({.Vehicles = true}) == 1);
	CHECK(Says(ValidatePhysics(world), axle, "joins no vehicle"));

	// Six limbs of twelve edges, and three limits on each limb but the first.
	CharacterDesc person;
	person.Frame = engine::core::CFrame(Vector3{6, 0, 0});
	const Entity controller = yard.Make("RagdollController", "Ragdoll", MakeCharacter(world, person));
	const size_t limbs = R6RagdollLimbs().size();
	CHECK(count({.Ragdolls = true}) == limbs * 12 + (limbs - 1) * 3 * (2 + 12));
	world.GetMutable<RagdollController>(controller)->Limp = true;
	CHECK(count({.Ragdolls = true}) == 0);
}
