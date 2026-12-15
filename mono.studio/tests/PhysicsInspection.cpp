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
#include <engine/scene/Ownership.hpp>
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
#include <cmath>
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
	const std::vector<ConstraintHandle> handles = ConstraintHandles(*world.Get<Constraint>(joint), frame);
	// Two ends of each limit, then the two break loads.
	REQUIRE(handles.size() == 4 + 2);
	CHECK(handles[0].Kind == HandleKind::Limit);
	CHECK(handles[0].Axis == 1);
	CHECK_FALSE(handles[0].Angular);
	CHECK(handles[0].Position.Y == Catch::Approx(frame.Position.Y - 3.0f));
	CHECK(handles[1].Position.Y == Catch::Approx(frame.Position.Y));
	CHECK(handles[3].Angular);
	CHECK(handles[3].Upper);
	CHECK(handles[3].Value == Catch::Approx(0.5f));

	// Forty pixels along a direction that spans twenty is two of its units.
	CHECK(HandleDragDelta(40.0f, 20.0f) == Catch::Approx(2.0f));
	CHECK(HandleDragDelta(40.0f, 0.5f) == 0.0f);
	const Constraint before = *world.Get<Constraint>(joint);
	const auto lowered = WithHandle(before, handles[1], -1.0f);
	REQUIRE(lowered.has_value());
	CHECK(lowered->LinearUpper[1] == -1.0f);
	// An end never passes the other, and an angle stays within a turn.
	CHECK(WithHandle(before, handles[1], -9.0f)->LinearUpper[1] == -3.0f);
	CHECK(WithHandle(before, handles[3], 9.0f)->AngularUpper[2] == Catch::Approx(3.14159265f));
	CHECK_FALSE(WithHandle(before, handles[0], std::numeric_limits<float>::quiet_NaN()).has_value());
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

TEST_CASE(
	"target, speed and break handles edit their fields, and attachments move and turn", "[studio][physics]"
) {
	Yard yard;
	Store &world = yard.World;
	const Entity beam = yard.Box("Beam", {0, 6, 0}, {1, 1, 1}, true);
	const Entity top = yard.Make("Attachment", "Top", beam);
	Constraint joint;
	joint.Attachment0 = top;
	joint.Linear[0] = ConstraintMotion::Free;
	joint.Angular[0] = ConstraintMotion::Free;
	joint.LinearActuator = ConstraintActuator::Motor;
	joint.AngularActuator = ConstraintActuator::Servo;
	joint.Stiffness = 100.0f;
	joint.Target =
		engine::core::CFrame(Vector3{2, 0, 0}) * engine::core::CFrame::FromAxisAngle(Vector3::XAxis, 0.5f);
	joint.LinearVelocity = 3.0f;
	joint.AngularVelocity = -1.0f;
	joint.BreakForce = 999.0f;
	const engine::core::CFrame frame = ResolveAttachment(world, top);
	const std::vector<ConstraintHandle> handles = ConstraintHandles(joint, frame);
	const auto find = [&](HandleKind kind, bool angular) {
		const auto at = std::find_if(handles.begin(), handles.end(), [&](const ConstraintHandle &handle) {
			return handle.Kind == kind && handle.Angular == angular;
		});
		REQUIRE(at != handles.end());
		return *at;
	};
	// A linear target on X, the turn target, two speeds and two break loads.
	CHECK(handles.size() == 1 + 1 + 2 + 2);

	const ConstraintHandle slide = find(HandleKind::Target, false);
	CHECK(slide.Value == Catch::Approx(2.0f));
	CHECK(slide.Position.X == Catch::Approx(frame.Position.X + 2.0f));
	CHECK(WithHandle(joint, slide, -1.0f)->Target.Position.X == Catch::Approx(-1.0f));
	const ConstraintHandle turn = find(HandleKind::Target, true);
	CHECK(turn.Value == Catch::Approx(0.5f));
	const Constraint turned = *WithHandle(joint, turn, 1.0f);
	CHECK(turned.Target.Position.X == Catch::Approx(2.0f));
	CHECK(ConstraintHandles(turned, frame).size() == handles.size());
	CHECK(find(HandleKind::Target, true).Value == Catch::Approx(0.5f));
	const Vector3 up = turned.Target.VectorToWorldSpace(Vector3::YAxis);
	CHECK(std::atan2(up.Z, up.Y) == Catch::Approx(1.0f));
	CHECK(WithHandle(joint, turn, 9.0f).has_value());

	CHECK(find(HandleKind::Speed, false).Value == Catch::Approx(3.0f));
	CHECK(WithHandle(joint, find(HandleKind::Speed, false), 5.0f)->LinearVelocity == 5.0f);
	CHECK(WithHandle(joint, find(HandleKind::Speed, true), 2.0f)->AngularVelocity == 2.0f);

	// A thousand newtons is three on the log scale; below zero is never breaking.
	const ConstraintHandle force = find(HandleKind::BreakForce, false);
	CHECK(force.Value == Catch::Approx(3.0f));
	CHECK(WithHandle(joint, force, 4.0f)->BreakForce == Catch::Approx(9999.0f).epsilon(1e-4));
	CHECK(WithHandle(joint, force, -2.0f)->BreakForce == 0.0f);
	CHECK(WithHandle(joint, find(HandleKind::BreakTorque, true), 2.0f)->BreakTorque == Catch::Approx(99.0f));
	CHECK_FALSE(WithHandle(joint, force, std::numeric_limits<float>::infinity()).has_value());

	// Locked axes and no actuator leave only the break loads.
	CHECK(ConstraintHandles(Constraint{}, frame).size() == 2);

	// An attachment has an arrow and a ring for each axis. The arrow moves it
	// along its own axis; the ring turns it about one.
	const std::vector<AttachmentHandle> points = AttachmentHandles(frame);
	REQUIRE(points.size() == 6);
	const engine::core::CFrame local = engine::core::CFrame(Vector3{0, 0.5f, 0}) *
									   engine::core::CFrame::FromAxisAngle(Vector3::ZAxis, 1.5707963f);
	const auto moved = MovedAttachment(local, points[0], 2.0f);
	REQUIRE(moved.has_value());
	// Its X axis points along the part's Y after a quarter turn about Z.
	CHECK(moved->Position.Y == Catch::Approx(2.5f));
	CHECK(moved->Position.X == Catch::Approx(0.0f).margin(1e-5));
	const auto aimed = MovedAttachment(local, points[5], 1.5707963f);
	REQUIRE(aimed.has_value());
	CHECK(aimed->Position.Y == Catch::Approx(0.5f));
	CHECK(
		(aimed->VectorToWorldSpace(Vector3::XAxis) - local.VectorToWorldSpace(Vector3::XAxis)).Magnitude() >
		1.0f
	);
	CHECK_FALSE(MovedAttachment(local, points[1], std::numeric_limits<float>::quiet_NaN()).has_value());
}

TEST_CASE("connecting two parts makes a joint and the attachments it needs", "[studio][physics]") {
	Yard yard;
	Store &world = yard.World;
	const Entity left = yard.Box("Left", {0, 1, 0}, {1, 1, 1}, true);
	const Entity right = yard.Box("Right", {4, 1, 0}, {1, 1, 1}, false);
	const auto klass = [](const char *name) { return engine::ecs::Classes::Find(Name(name)); };

	const std::vector<Entity> hinge = ConnectParts(world, left, right, klass("HingeConstraint"));
	REQUIRE(hinge.size() == 3);
	const Constraint &joint = *world.Get<Constraint>(hinge[2]);
	CHECK(joint.Attachment0 == hinge[0]);
	CHECK(joint.Attachment1 == hinge[1]);
	CHECK(joint.Angular[0] == ConstraintMotion::Free);
	CHECK(world.ParentOf(hinge[0]) == left);
	CHECK(world.ParentOf(hinge[1]) == right);
	CHECK(world.ParentOf(hinge[2]) == left);
	// Both ends meet halfway between the parts.
	CHECK(ResolveAttachment(world, hinge[0]).Position.X == Catch::Approx(2.0f));
	CHECK(ResolveAttachment(world, hinge[1]).Position.X == Catch::Approx(2.0f));

	const std::vector<Entity> weld = ConnectParts(world, left, right, klass("WeldConstraint"));
	REQUIRE(weld.size() == 1);
	CHECK(world.Get<WeldConstraint>(weld[0])->Part0 == left);
	CHECK(world.Get<WeldConstraint>(weld[0])->Part1 == right);

	CHECK(ConnectParts(world, left, left, klass("HingeConstraint")).empty());
	CHECK(ConnectParts(world, left, hinge[0], klass("HingeConstraint")).empty());
	CHECK(ConnectParts(world, left, right, klass("Part")).empty());
}

TEST_CASE(
	"the overlay shows inertia, assembly roots, swept bodies, triggers and owners", "[studio][physics]"
) {
	Yard yard;
	Store &world = yard.World;
	yard.Box("Floor", {0, -0.5f, 0}, {40, 1, 40}, true);
	const Entity crate = yard.Box("Crate", {0, 0.5f, 0}, {1, 1, 1}, false);
	const Entity lid = yard.Box("Lid", {0, 1.25f, 0}, {1, 0.5f, 1}, false);
	const Entity weld = yard.Make("WeldConstraint", "Weld", crate);
	world.Set(weld, WeldConstraint{crate, lid});
	const Entity zone = yard.Box("Zone", {5, 1, 0}, {2, 2, 2}, true);
	world.GetMutable<Collider>(zone)->Trigger = true;
	const Entity bullet = yard.Box("Bullet", {-5, 0.1f, 0}, {0.2f, 0.2f, 0.2f}, false);
	world.GetMutable<RigidBody>(bullet)->Detection = CollisionDetection::Continuous;
	yard.Run(10);
	const auto count = [&](PhysicsOverlayWants wants) {
		return PhysicsOverlayLines(world, wants, {0, 2, 10}, 100.0f, 100000).size();
	};
	// Resting on the floor, so the solver holds them. Three axes for the
	// crate's assembly and three for the bullet.
	CHECK(count({.Inertia = true}) == 2 * 3);
	// The lid's line to its root, and the root's mark.
	CHECK(count({.Assemblies = true}) == 1 + 3);
	// Every simulated part is swept by default; one made discrete is not.
	CHECK(count({.Continuous = true}) == 3 * 12);
	world.GetMutable<RigidBody>(lid)->Detection = CollisionDetection::Discrete;
	CHECK(count({.Continuous = true}) == 2 * 12);
	CHECK(count({.Triggers = true}) == 12);
	// Every simulated part, all the server's and so in one colour.
	const auto colours = [&](Vector3 middle) {
		std::vector<uint32_t> found;
		for (const OverlayLine &line : PhysicsOverlayLines(world, {.Owners = true}, middle, 1.0f, 1000))
			if (std::find(found.begin(), found.end(), line.Colour) == found.end())
				found.push_back(line.Colour);
		return found;
	};
	CHECK(count({.Owners = true}) == 3 * 12);
	const Vector3 crateAt{0, 0.5f, 0}, bulletAt{-5, 0.1f, 0};
	const std::vector<uint32_t> server = colours(crateAt);
	REQUIRE(server.size() == 1);
	CHECK(colours(bulletAt) == server);

	// Handed to two players, each owner has a colour of its own, the lid goes
	// with the crate it is welded to, and giving one back makes it the server's.
	const Entity anna = world.CreateInstance(PlayerClass(), "Anna");
	const Entity ben = world.CreateInstance(PlayerClass(), "Ben");
	REQUIRE(SetNetworkOwner(world, crate, anna));
	REQUIRE(SetNetworkOwner(world, bullet, ben));
	const std::vector<uint32_t> annas = colours(crateAt), bens = colours(bulletAt);
	REQUIRE(annas.size() == 1);
	REQUIRE(bens.size() == 1);
	CHECK(annas != server);
	CHECK(bens != server);
	CHECK(annas != bens);
	CHECK(count({.Owners = true}) == 3 * 12);
	REQUIRE(SetNetworkOwner(world, crate, engine::ecs::NULL_ENTITY));
	CHECK(colours(crateAt) == server);
	CHECK(PhysicsOverlayWants{.Owners = true}.Any());
	CHECK_FALSE(PhysicsOverlayWants{}.Any());
}

TEST_CASE("mass, inertia and assembly roots show for bodies in free fall and asleep", "[studio][physics]") {
	Yard yard;
	Store &world = yard.World;
	const Entity left = yard.Box("Left", {0, 50, 0}, {1, 1, 1}, false);
	const Entity right = yard.Box("Right", {2, 50, 0}, {1, 1, 1}, false);
	world.Set(yard.Make("WeldConstraint", "Weld", left), WeldConstraint{left, right});
	yard.Box("Alone", {8, 50, 0}, {1, 1, 1}, false);
	yard.Run(3);
	REQUIRE(world.Resource<engine::physics::PhysicsWorld>()->Bodies().empty());
	const auto lines = [&](PhysicsOverlayWants wants) {
		return PhysicsOverlayLines(world, wants, {0, 50, 0}, 100.0f, 100000);
	};
	// Two bodies, three lines each.
	const std::vector<OverlayLine> mass = lines({.Mass = true});
	REQUIRE(mass.size() == 2 * 3);
	CHECK((mass[0].From.X + mass[0].To.X) * 0.5f == Catch::Approx(1.0f));
	CHECK(lines({.Inertia = true}).size() == 2 * 3);
	// The other part's line to the root, and the root's mark.
	CHECK(lines({.Assemblies = true}).size() == 1 + 3);

	yard.Box("Floor", {0, 47, 0}, {40, 1, 40}, true);
	yard.Run(400);
	REQUIRE(world.Resource<engine::physics::PhysicsWorld>()->Sleeping(left));
	CHECK(lines({.Mass = true}).size() == 2 * 3);
}

TEST_CASE("the overlay and the contact rows show each push and its materials", "[studio][physics]") {
	Yard yard;
	Store &world = yard.World;
	const Entity floor = yard.Box("Floor", {0, -0.5f, 0}, {40, 1, 40}, true);
	const Entity crate = yard.Box("Crate", {0, 0.5f, 0}, {1, 1, 1}, false);
	yard.Box("Far", {15, 0.5f, 0}, {1, 1, 1}, false);
	world.GetMutable<Surface>(floor)->Material = Name("Ice");
	world.GetMutable<Surface>(crate)->Material = Name("Wood");
	world.GetMutable<RigidBody>(crate)->Mass = 10.0f;
	yard.Run(5);

	size_t total = 0;
	const std::vector<ContactRow> rows = InspectContacts(world, 10, total);
	REQUIRE(rows.size() == 2);
	const ContactRow &row = rows[0].A == crate || rows[0].B == crate ? rows[0] : rows[1];
	CHECK((row.A == floor ? row.Push.MaterialA : row.Push.MaterialB) == Name("Ice"));
	CHECK((row.A == floor ? row.Push.MaterialB : row.Push.MaterialA) == Name("Wood"));
	CHECK(row.Push.Normal > 0.5f);

	const Vector3 eye{0, 1, 3};
	const PhysicsOverlayWants wants{.Impulses = true};
	// A line for each point that pushed, straight up or down.
	const std::vector<OverlayLine> lines = PhysicsOverlayLines(world, wants, eye, 8.0f, 1000);
	REQUIRE(lines.size() >= 3);
	for (const OverlayLine &line : lines)
		CHECK(std::abs((line.To - line.From).Unit().Y) > 0.99f);

	// One label a pair, the nearest first, at most as many as asked.
	CHECK(PhysicsOverlayLabels(world, wants, eye, 100.0f, 10).size() == 2);
	CHECK(PhysicsOverlayLabels(world, wants, eye, 8.0f, 10).size() == 1);
	const std::vector<OverlayLabel> labels = PhysicsOverlayLabels(world, wants, eye, 100.0f, 1);
	REQUIRE(labels.size() == 1);
	CHECK(labels[0].Text.find("Ice") != std::string::npos);
	CHECK(labels[0].Text.find("Wood") != std::string::npos);
	CHECK(labels[0].Text.find("N s") != std::string::npos);
	CHECK(labels[0].At.Y == Catch::Approx(0.0f).margin(0.02));
	CHECK(PhysicsOverlayLabels(world, {}, eye, 100.0f, 10).empty());
}
