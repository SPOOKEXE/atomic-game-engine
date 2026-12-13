// One component covering the constraint family, and the classes that name its
// members.
//
// The prototype cases are the load-bearing ones. The whole argument for a
// generic six-degree-of-freedom joint is that `Instance.new("HingeConstraint")`
// produces a hinge without a `Kind` field saying so, and that only works if the
// prototype rows are actually set.

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <limits>

TEST_SUITE_ID("engine.scene.constraints")

using engine::core::CFrame;
using engine::core::Name;
using engine::core::Vector3;
using engine::ecs::Classes;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;
using engine::scene::Attachment;
using engine::scene::AttachmentClass;
using engine::scene::Constraint;
using engine::scene::CONSTRAINT_AXES;
using engine::scene::ConstraintActuator;
using engine::scene::ConstraintClass;
using engine::scene::ConstraintMotion;
using engine::scene::IsDrivenJoint;
using engine::scene::IsRigidJoint;
using engine::scene::JointBodies;
using engine::scene::JointInstance;
using engine::scene::RegisterSceneClasses;
using engine::scene::Transform;

namespace {
	// An attachment on a placed part, which is the only shape a joint anchors to.
	Entity MakeAnchor(Store &store, const char *name) {
		const Entity part = store.CreateInstance(Classes::Find(Name("Part")), name);
		store.Set(part, Transform{CFrame(Vector3(1.0f, 0.0f, 0.0f))});

		const Entity anchor = store.CreateInstance(AttachmentClass(), "Anchor");
		REQUIRE(store.SetParent(anchor, part));
		store.Set(anchor, Attachment{});
		return anchor;
	}

	const Constraint &Prototype(Store &store, const char *klass) {
		const Entity joint = store.CreateInstance(Classes::Find(Name(klass)), klass);
		const Constraint *row = store.Get<Constraint>(joint);
		REQUIRE(row != nullptr);
		return *row;
	}
}

TEST_CASE("the generic constraint default is every axis locked", "[scene][constraints]") {
	RegisterSceneClasses();
	Store store("constraints_test.weld");

	const Constraint &joint = Prototype(store, "Constraint");
	CHECK(IsRigidJoint(joint));
	CHECK_FALSE(IsDrivenJoint(joint));
}

TEST_CASE("each class's prototype is the joint that class names", "[scene][constraints]") {
	// The alternative to a `Kind` field, proved: seven classes, one component,
	// and the modes are what distinguishes them.
	RegisterSceneClasses();
	Store store("constraints_test.family");

	const Constraint &ball = Prototype(store, "BallSocketConstraint");
	CHECK_FALSE(IsRigidJoint(ball));
	for (size_t axis = 0; axis < CONSTRAINT_AXES; axis++) {
		CHECK(ball.Angular[axis] == ConstraintMotion::Free);
		CHECK(ball.Linear[axis] == ConstraintMotion::Locked);
	}

	const Constraint &hinge = Prototype(store, "HingeConstraint");
	CHECK(hinge.Angular[0] == ConstraintMotion::Free);
	CHECK(hinge.Angular[1] == ConstraintMotion::Locked);
	CHECK(hinge.Angular[2] == ConstraintMotion::Locked);

	const Constraint &prismatic = Prototype(store, "PrismaticConstraint");
	CHECK(prismatic.Linear[0] == ConstraintMotion::Free);
	CHECK(prismatic.Angular[0] == ConstraintMotion::Locked);

	const Constraint &cylindrical = Prototype(store, "CylindricalConstraint");
	CHECK(cylindrical.Linear[0] == ConstraintMotion::Free);
	CHECK(cylindrical.Angular[0] == ConstraintMotion::Free);

	const Constraint &rope = Prototype(store, "RopeConstraint");
	for (size_t axis = 0; axis < CONSTRAINT_AXES; axis++) {
		CHECK(rope.Linear[axis] == ConstraintMotion::Limited);
		CHECK(rope.Angular[axis] == ConstraintMotion::Free);
	}
	CHECK_FALSE(IsDrivenJoint(rope));

	// A spring is a rope with a stiffness, which is what the one-component
	// design buys: no new field, and the difference is a number an author can
	// also type.
	const Constraint &spring = Prototype(store, "SpringConstraint");
	CHECK(spring.Linear[0] == ConstraintMotion::Limited);
	CHECK(IsDrivenJoint(spring));
}

TEST_CASE("every constraint class descends from the base", "[scene][constraints]") {
	RegisterSceneClasses();

	REQUIRE(ConstraintClass().IsValid());
	CHECK_FALSE(Classes::Describe(ConstraintClass()).Creatable);
	for (const char *klass :
		 {"BallSocketConstraint",
		  "HingeConstraint",
		  "PrismaticConstraint",
		  "CylindricalConstraint",
		  "RopeConstraint",
		  "SpringConstraint"}) {
		INFO(klass);
		const auto concrete = Classes::Find(Name(klass));
		CHECK(Classes::IsA(concrete, ConstraintClass()));
		CHECK(Classes::Describe(concrete).Creatable);
	}
}

TEST_CASE("Weld and WeldConstraint use their Roblox part-based hierarchies", "[scene][constraints]") {
	RegisterSceneClasses();
	Store store("constraints_test.rigid_classes");

	const auto jointBase = Classes::Find(Name("JointInstance"));
	const auto weldClass = Classes::Find(Name("Weld"));
	const auto directClass = Classes::Find(Name("WeldConstraint"));
	REQUIRE(jointBase.IsValid());
	CHECK_FALSE(Classes::Describe(jointBase).Creatable);
	CHECK(Classes::Describe(weldClass).Creatable);
	CHECK(Classes::IsA(weldClass, jointBase));
	CHECK_FALSE(Classes::IsA(directClass, ConstraintClass()));

	const Entity weld = store.CreateInstance(weldClass, "Weld");
	const Entity direct = store.CreateInstance(directClass, "WeldConstraint");
	CHECK(store.Get<JointInstance>(weld) != nullptr);
	CHECK(store.Get<engine::scene::WeldConstraint>(direct) != nullptr);
}

TEST_CASE("a stiffness with nothing free to move is still a weld", "[scene][constraints]") {
	// `IsDrivenJoint` asks about the modes and the stiffness together, because a
	// solver that built a drive row for a locked axis would fight its own
	// hard constraint.
	Constraint joint;
	joint.Stiffness = 5000.0f;
	CHECK(IsRigidJoint(joint));
	CHECK_FALSE(IsDrivenJoint(joint));

	joint.Angular[1] = ConstraintMotion::Free;
	CHECK(IsDrivenJoint(joint));
}

TEST_CASE("the bodies come from the attachments and not from a cached pair", "[scene][constraints]") {
	RegisterSceneClasses();
	Store store("constraints_test.bodies");

	const Entity first = MakeAnchor(store, "Door");
	const Entity second = MakeAnchor(store, "Frame");

	Constraint joint;
	joint.Attachment0 = first;
	joint.Attachment1 = second;

	Entity a;
	Entity b;
	CHECK(JointBodies(store, joint, a, b));
	CHECK(a == store.ParentOf(first));
	CHECK(b == store.ParentOf(second));

	// Reparenting an attachment moves the joint with it, which is the whole
	// reason the pair is a walk rather than two more fields.
	const Entity moved = store.CreateInstance(Classes::Find(Name("Part")), "Wall");
	store.Set(moved, Transform{});
	REQUIRE(store.SetParent(second, moved));

	CHECK(JointBodies(store, joint, a, b));
	CHECK(b == moved);
}

TEST_CASE("one unattached end is pinned to the world rather than refused", "[scene][constraints]") {
	// How a swinging door hangs off a wall that is not a body.
	RegisterSceneClasses();
	Store store("constraints_test.pinned");

	Constraint joint;
	joint.Attachment0 = MakeAnchor(store, "Door");

	Entity a;
	Entity b;
	CHECK(JointBodies(store, joint, a, b));
	CHECK(b == NULL_ENTITY);

	// An unanchored first end is the case there is nothing to solve for.
	Constraint loose;
	CHECK_FALSE(JointBodies(store, loose, a, b));

	// Nor is one whose second end is gone: it would hang its body in mid-air.
	joint.Attachment1 = MakeAnchor(store, "Wall");
	CHECK(JointBodies(store, joint, a, b));
	store.Destroy(joint.Attachment1);
	CHECK_FALSE(JointBodies(store, joint, a, b));
}

TEST_CASE("a joint crosses a snapshot whole", "[scene][constraints]") {
	RegisterSceneClasses();
	Store source("constraints_test.save.source");

	const Entity instance = source.CreateInstance(Classes::Find(Name("HingeConstraint")), "Hinge");

	Constraint joint;
	joint.Angular[0] = ConstraintMotion::Limited;
	joint.AngularLower[0] = -1.0f;
	joint.AngularUpper[0] = 1.0f;
	joint.Stiffness = 250.0f;
	joint.Target = CFrame(Vector3(0.0f, 3.0f, 0.0f));
	joint.LinearActuator = ConstraintActuator::Servo;
	joint.AngularActuator = ConstraintActuator::Motor;
	joint.AngularVelocity = -4.0f;
	joint.LinearVelocity = 2.0f;
	joint.DisableCollisions = true;
	joint.Enabled = false;
	joint.Broken = true;
	joint.BreakForce = 900.0f;
	joint.BreakTorque = 70.0f;
	source.Set(instance, joint);

	engine::core::ByteWriter writer;
	REQUIRE(source.Save(writer));

	Store restored("constraints_test.save.restored");
	engine::core::ByteReader reader(writer.Bytes());
	REQUIRE(restored.Load(reader));

	const Constraint *back = restored.Get<Constraint>(instance);
	REQUIRE(back != nullptr);
	CHECK(back->Angular[0] == ConstraintMotion::Limited);
	CHECK(back->AngularUpper[0] == 1.0f);
	CHECK(back->Stiffness == 250.0f);
	CHECK(back->Target.Position.Y == 3.0f);
	CHECK(back->LinearActuator == ConstraintActuator::Servo);
	CHECK(back->AngularActuator == ConstraintActuator::Motor);
	CHECK(back->AngularVelocity == -4.0f);
	CHECK(back->LinearVelocity == 2.0f);
	CHECK(back->DisableCollisions);
	CHECK_FALSE(back->Enabled);
	CHECK(back->Broken);
	CHECK(back->BreakForce == 900.0f);
	CHECK(back->BreakTorque == 70.0f);
}

TEST_CASE("a joint saved before actuators and break loads still opens", "[scene][constraints]") {
	// The older row is the struct's bytes up to `MaxTorque`.
	RegisterSceneClasses();
	const auto &wire = engine::ecs::Components::Describe(engine::ecs::Components::Of<Constraint>());

	engine::core::ByteWriter writer;
	for (const uint64_t anchor : {uint64_t{77}, uint64_t{78}})
		writer.WriteUInt64(anchor);
	for (const float value : {1.0f, 2.0f, 3.0f, 0.0f, 0.0f, 0.0f, 1.0f})
		writer.WriteFloat(value);
	for (const uint8_t flag : {0, 0, 0, 1, 0, 0, 1, 0, 0, 0, 0, 0})
		writer.WriteUInt8(flag);
	for (int limit = 0; limit < 12; limit++)
		writer.WriteFloat(static_cast<float>(limit));
	for (const float value : {40.0f, 5.0f, 600.0f, 700.0f})
		writer.WriteFloat(value);

	Constraint joint;
	engine::core::ByteReader reader(writer.Bytes());
	wire.Read(reader, &joint, 1);
	REQUIRE_FALSE(reader.Failed());
	CHECK(reader.Remaining() == 0);
	CHECK(joint.Attachment0 == Entity{77});
	CHECK(joint.Attachment1 == Entity{78});
	CHECK(joint.Target.Position == Vector3(1.0f, 2.0f, 3.0f));
	CHECK(joint.Angular[0] == ConstraintMotion::Limited);
	CHECK(joint.Enabled);
	CHECK(joint.AngularUpper[2] == 11.0f);
	CHECK(joint.MaxTorque == 700.0f);
	CHECK(joint.LinearActuator == ConstraintActuator::None);
	CHECK_FALSE(joint.Broken);
	CHECK(joint.BreakForce == 0.0f);
}

TEST_CASE(
	"actuator, limit and break properties reach the joint and refuse bad values", "[scene][constraints]"
) {
	RegisterSceneClasses();
	Store store("constraints_test.properties");
	const Entity hinge = store.CreateInstance(Classes::Find(Name("HingeConstraint")), "Hinge");
	const auto flag = [&](const char *name) {
		bool value = false;
		REQUIRE(store.GetProperty(hinge, Name(name), &value, sizeof(value)));
		return value;
	};
	const auto set = [&](const char *name, auto value) {
		return store.SetProperty(hinge, Name(name), &value, sizeof(value));
	};

	CHECK_FALSE(flag("LimitsEnabled"));
	CHECK(set("LimitsEnabled", true));
	CHECK(flag("LimitsEnabled"));
	CHECK(store.Get<Constraint>(hinge)->Angular[0] == ConstraintMotion::Limited);
	CHECK(store.Get<Constraint>(hinge)->Angular[1] == ConstraintMotion::Locked);
	CHECK(set("LimitsEnabled", false));
	CHECK(store.Get<Constraint>(hinge)->Angular[0] == ConstraintMotion::Free);

	CHECK(set("AngularActuator", Name("Motor")));
	CHECK(store.Get<Constraint>(hinge)->AngularActuator == ConstraintActuator::Motor);
	CHECK(set("AngularVelocity", 6.0f));
	CHECK(store.Get<Constraint>(hinge)->AngularVelocity == 6.0f);
	set("AngularVelocity", std::numeric_limits<float>::quiet_NaN());
	CHECK(std::isfinite(store.Get<Constraint>(hinge)->AngularVelocity));
	set("MaxTorque", std::numeric_limits<float>::infinity());
	CHECK(std::isfinite(store.Get<Constraint>(hinge)->MaxTorque));
	set("BreakForce", -5.0f);
	CHECK(store.Get<Constraint>(hinge)->BreakForce >= 0.0f);

	// A broken joint says so, cannot be told otherwise, and enabling repairs it.
	store.GetMutable<Constraint>(hinge)->Enabled = false;
	store.GetMutable<Constraint>(hinge)->Broken = true;
	CHECK(flag("Broken"));
	CHECK_FALSE(set("Broken", false));
	CHECK(flag("Broken"));
	CHECK(set("Enabled", true));
	CHECK_FALSE(flag("Broken"));

	// A rope's length is its limit, so it has no axis to open.
	const Entity rope = store.CreateInstance(Classes::Find(Name("RopeConstraint")), "Rope");
	const bool open = false;
	store.SetProperty(rope, Name("LimitsEnabled"), &open, sizeof(open));
	CHECK(store.Get<Constraint>(rope)->Linear[0] == ConstraintMotion::Limited);
}

TEST_CASE("Active reports each joint class inside the joint cap", "[scene][constraints]") {
	RegisterSceneClasses();
	Store store("constraints_test.active");
	const Entity workspace = engine::scene::InstallServices(store);
	const auto active = [&store](Entity joint) {
		for (const auto &property : store.PropertiesOf(joint)) {
			if (property.Name != Name("Active")) continue;
			bool value = false;
			REQUIRE(store.GetProperty(joint, property, &value, sizeof(value)));
			return value;
		}
		FAIL("no Active property");
		return false;
	};
	const auto part = [&](const char *name) {
		const Entity placed = store.CreateInstance(Classes::Find(Name("Part")), name);
		store.Set(placed, Transform{});
		REQUIRE(store.SetParent(placed, workspace));
		return placed;
	};
	const Entity first = part("First");
	const Entity second = part("Second");
	const auto anchor = [&](Entity on) {
		const Entity attachment = store.CreateInstance(AttachmentClass(), "Anchor");
		REQUIRE(store.SetParent(attachment, on));
		store.Set(attachment, Attachment{});
		return attachment;
	};

	const Entity hinge = store.CreateInstance(Classes::Find(Name("HingeConstraint")), "Hinge");
	REQUIRE(store.SetParent(hinge, first));
	store.GetMutable<Constraint>(hinge)->Attachment0 = anchor(first);
	store.GetMutable<Constraint>(hinge)->Attachment1 = anchor(second);
	const Entity weld = store.CreateInstance(Classes::Find(Name("WeldConstraint")), "Weld");
	REQUIRE(store.SetParent(weld, first));
	store.Set(weld, engine::scene::WeldConstraint{first, second});
	const Entity legacy = store.CreateInstance(Classes::Find(Name("Weld")), "Legacy");
	REQUIRE(store.SetParent(legacy, first));
	JointInstance joint;
	joint.Part0 = first;
	joint.Part1 = second;
	store.Set(legacy, joint);

	// No admission yet: every wired joint is active.
	CHECK(active(hinge));
	CHECK(active(weld));
	CHECK(active(legacy));

	// Physics admitted only the lowest id.
	REQUIRE(hinge.Id < weld.Id);
	REQUIRE(weld.Id < legacy.Id);
	store.SetResource(engine::scene::JointAdmission{3, 2, hinge.Id});
	CHECK(active(hinge));
	CHECK_FALSE(active(weld));
	CHECK_FALSE(active(legacy));

	// Disabled is inactive regardless of the cap.
	store.SetResource(engine::scene::JointAdmission{});
	store.GetMutable<Constraint>(hinge)->Enabled = false;
	CHECK_FALSE(active(hinge));
}
