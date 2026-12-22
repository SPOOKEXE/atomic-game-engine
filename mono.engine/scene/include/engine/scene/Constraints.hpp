#pragma once

// What holds two bodies to each other, as one component and many classes.
//
// **One generic six-degree-of-freedom joint, not a struct per kind.** Roblox's
// constraint family is about twenty classes, and writing twenty components would
// be twenty columns, twenty queries and twenty solver paths for something every
// constrained-body solver in existence expresses as one thing: two frames, six
// axes, and a motion mode per axis. Bullet calls it `btGeneric6DofSpring2Constraint`
// and PhysX calls it a D6 joint; the shape is the same in both and it is the
// shape here.
//
// The family falls out of the six modes rather than out of a `Kind` field:
//
// - **Rigid** is every axis `Locked`.
// - **BallSocket** is three angular axes `Free`.
// - **Hinge** is one angular axis `Free` and the rest `Locked`.
// - **Prismatic** is one linear axis `Free`.
// - **Cylindrical** is one linear and the matching angular axis `Free`.
// - **Rope / Rod** is the linear axes `Limited` to a distance.
// - **Spring** is a `Limited` axis with a non-zero `Stiffness`.
// - **AlignPosition / AlignOrientation** are the drive: an axis with a
//   `Stiffness` pulled towards `Target` rather than clamped by a limit.
//
// **A `Kind` enum would be the second answer.** With one it would be possible to
// write a `HingeConstraint` whose angular axes were all free, and the solver
// would have to decide which of the two statements it believed. The class is how
// a kind is said - `Instance.new("HingeConstraint")` copies a prototype row whose
// modes are already a hinge's - which is exactly the trade `Light` makes across
// its three classes and `Collider::Extent` makes across its shapes.
//
// **`NoCollisionConstraint` is deliberately not in the family.** It is not a
// joint at all: it is a broadphase filter, and `Collider::Layer` and
// `Collider::Mask` are already this engine's answer to what may touch what. A
// class here that quietly meant something in `spatial` would be the second
// answer rule 2 refuses.
//
// **Nothing in this module solves one, and nothing here may.** `scene` is L7 and
// holds data; the solver is `physics` at L8, which reads these rows and is not
// read by them. The accumulated impulses a warm-started solve needs are
// per-step, so they belong in `physics::PhysicsWorld` beside the contact
// manifolds rather than on an authored row - `RigidBody` having no sleeping flag
// is the same decision already made once.
//
// arch-waiver public-header: forward API. The solver that reads these rows is
// `physics::Solve` in `physics/Solver.hpp`. Decision 16.
//
// @tier L7 · shared

#include <engine/core/types/CFrame.hpp>
#include <engine/ecs/ClassId.hpp>
#include <engine/ecs/Entity.hpp>

#include <cstddef>
#include <cstdint>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {

	// What one axis of a constraint is allowed to do.
	//
	// **Three modes and not two**, because `Limited` is what separates a rope
	// from a weld and a hinge with stops from a hinge without. A solver that had
	// only `Locked` and `Free` would need a second component to say "free between
	// these two numbers", which is the per-kind variant this design exists to
	// avoid.
	//
	// The numbers are the format: `Constraint` is trivially copied and its object
	// representation reaches a file, so reordering this is a format change. That
	// is `NormalId`'s decision restated.
	//
	// @since v0.19
	enum class ConstraintMotion : uint8_t {
		// Held at zero. The axis contributes a hard row to the solve.
		Locked = 0,

		// Held between `Constraint::Lower` and `Constraint::Upper` for this axis,
		// and free between them.
		Limited = 1,

		// Unconstrained. The axis contributes nothing unless it is driven.
		Free = 2,
	};

	// What moves a joint along or about the X axis of `Attachment0`.
	//
	// @since v0.27
	enum class ConstraintActuator : uint8_t {
		// Nothing but `Constraint::Stiffness` and `Damping`.
		None = 0,

		// Keeps the axis moving at a speed, as hard as `MaxForce` or `MaxTorque`
		// allows.
		Motor = 1,

		// Goes to `Constraint::Target` no faster than that speed, and holds
		// there.
		Servo = 2,
	};

	// How many axes a constraint has: three linear and three angular.
	inline constexpr size_t CONSTRAINT_AXES = 3;

	// Two bodies held to each other, on a constraint instance.
	//
	// **Two attachments and not two parts**, which is Roblox's arrangement and is
	// right for the reason `Attachment` exists at all: a joint is anchored at a
	// point with an orientation, and naming the parts would leave the frame to be
	// stated somewhere else. The constraint's own frame is `Attachment0`'s, so
	// "the hinge axis" is that attachment's X axis and an author aims a joint by
	// turning an attachment they can see.
	//
	// **`Attachment1` may be null and that is a real case.** A constraint with one
	// end unattached is pinned to the world at `Attachment0`'s frame, which is how
	// a swinging door hangs off a wall that is not a body.
	//
	// @since v0.19
	struct Constraint {
		// Where the joint is anchored on the first body.
		//
		// **Widest first**, so the object representation a snapshot writes holds
		// no padding between the handles and the frames below them.
		ecs::Entity Attachment0;

		// Where it is anchored on the second, or a null entity to pin it to the
		// world.
		ecs::Entity Attachment1;

		// Where a driven joint is trying to get to, in `Attachment0`'s frame.
		//
		// **The drive and the limit are the same six axes read two ways**, which
		// is what folds `AlignPosition` and `AlignOrientation` into this type
		// instead of giving them one each: an axis with a `Stiffness` is pulled
		// towards this frame, and an axis without one is clamped by its limit.
		// PhysX's D6 drive is the same arrangement, and having tried the
		// alternative once - a separate mover component - the engine would then
		// have two things that both move a body towards a frame.
		core::CFrame Target;

		// What each linear axis of `Attachment0`'s frame may do.
		ConstraintMotion Linear[CONSTRAINT_AXES] = {
			ConstraintMotion::Locked,
			ConstraintMotion::Locked,
			ConstraintMotion::Locked,
		};

		// What each angular axis may do.
		ConstraintMotion Angular[CONSTRAINT_AXES] = {
			ConstraintMotion::Locked,
			ConstraintMotion::Locked,
			ConstraintMotion::Locked,
		};

		// Whether the solver acts on this joint at all.
		//
		// Roblox's `Constraint.Enabled`, and a flag rather than removing the
		// component because a game toggling a joint should not pay an archetype
		// move and a structural message per toggle.
		bool Enabled = true;

		// What drives the X axis, instead of `Stiffness` and `Damping`. Only an
		// axis that is not `Locked` is driven, and the two are apart because a
		// `CylindricalConstraint` slides and turns along one line.
		//@{
		ConstraintActuator LinearActuator = ConstraintActuator::None;
		ConstraintActuator AngularActuator = ConstraintActuator::None;
		//@}

		// Whether the two joined parts pass through each other.
		bool DisableCollisions = false;

		// Whether a load past `BreakForce` or `BreakTorque` is what switched this
		// joint off. Physics sets it together with clearing `Enabled`; enabling
		// the joint again is the repair and clears it.
		bool Broken = false;

		// Explicit padding, for the reason `Components.hpp` opens with: this
		// component is trivially copyable and its object representation reaches a
		// file.
		//
		// **One, and the number is what the members add up to rather than a
		// target.** The modes and flags above come to eleven bytes.
		uint8_t Reserved[1] = {};

		// How far a `Limited` linear axis may travel each way, in metres.
		//@{
		float LinearLower[CONSTRAINT_AXES] = {};
		float LinearUpper[CONSTRAINT_AXES] = {};
		//@}

		// How far a `Limited` angular axis may turn each way, in radians.
		//
		// **Radians and not degrees, unlike the property surface.** Everything the
		// solver does is trigonometric and Roblox's constraint angles are degrees,
		// so one of the two has to convert; doing it in the property setter is
		// `Orientation`'s arrangement and keeps the conversion at the one place a
		// human types a number.
		//@{
		float AngularLower[CONSTRAINT_AXES] = {};
		float AngularUpper[CONSTRAINT_AXES] = {};
		//@}

		// How hard a driven axis pulls towards `Target`, in newtons per metre.
		// Zero is an undriven joint, which is every joint an author has not asked
		// to move.
		float Stiffness = 0.0f;

		// How much a driven axis resists the speed it is closing at, in newton
		// seconds per metre. Roblox's `AlignPosition.Responsiveness` is this and a
		// stiffness rolled into one number; two are kept here because a
		// critically damped drive is `2 * sqrt(k * m)` and a game that wants one
		// cannot express it through a single dial.
		float Damping = 0.0f;

		// The most force a driven linear axis may apply, in newtons.
		//
		// **Infinite is not the default**, because an unbounded drive against a
		// wall is how a solver produces a body moving at a kilometre a second.
		// Roblox defaults `MaxForce` to a large finite number for the same reason.
		float MaxForce = 100000.0f;

		// The most torque a driven angular axis may apply, in newton metres.
		float MaxTorque = 100000.0f;

		// How fast an actuator drives its axis, in metres per second and radians
		// per second. A servo reads the size and ignores the sign.
		//@{
		float LinearVelocity = 0.0f;
		float AngularVelocity = 0.0f;
		//@}

		// The load that breaks the joint, in newtons and newton metres. Zero
		// never breaks.
		//@{
		float BreakForce = 0.0f;
		float BreakTorque = 0.0f;
		//@}
	};

	// The shared surface of legacy rigid joints such as `Weld`.
	//
	// `Part0 * C0 == Part1 * C1` is the invariant enforced by physics. The two
	// frames are authored rather than cached so changing either moves the joined
	// part without destroying the intended offset.
	//
	// @since v0.22
	struct JointInstance {
		// First connected part entity.
		ecs::Entity Part0;
		// Second connected part entity.
		ecs::Entity Part1;
		// Joint frame expressed in Part0 local space.
		core::CFrame C0{};
		// Joint frame expressed in Part1 local space.
		core::CFrame C1{};
		// Whether the joint participates in constraint resolution.
		bool Enabled = true;
		// Explicit padding retained for the fixed joint record layout.
		uint8_t Reserved[7] = {};
	};

	// A rigid link between two parts which captures their current relative pose.
	//
	// Unlike `Weld`, this class has no authored C0 or C1. Physics remembers the
	// relative frame when a valid pair first becomes active and keeps it until a
	// part assignment changes.
	//
	// @since v0.22
	struct WeldConstraint {
		// First part held at a fixed relative transform.
		ecs::Entity Part0;
		// Second part held at a fixed relative transform.
		ecs::Entity Part1;
		// Whether the weld is active for the current constraint solve.
		bool Enabled = true;
		// Explicit padding retained for the weld component layout.
		uint8_t Reserved[7] = {};
	};

	// Whether every axis of a constraint is held at zero.
	//
	// **The one predicate this module offers about a constraint**, because it is
	// the question two separate consumers ask: a solver deciding whether to build
	// six rows or one rigid block, and an editor deciding whether to draw a joint
	// or a weld. Two statements of it would disagree about a joint whose axes were
	// locked one at a time.
	//
	// @param joint The constraint.
	// @return `true` when all six axes are `Locked`.
	bool IsRigidJoint(const Constraint &joint);

	// Whether any axis of a constraint is driven towards `Target`.
	//
	// A joint with a stiffness and nothing free to move is still a weld, so this
	// asks about the stiffness and about the modes together.
	//
	// @param joint The constraint.
	// @return `true` when a non-locked axis has a non-zero stiffness.
	bool IsDrivenJoint(const Constraint &joint);

	// Switches a constraint on or off. Switching a broken one on repairs it.
	void SetJointEnabled(Constraint &joint, bool enabled);

	// The bodies a constraint joins, resolved through its attachments.
	//
	// **A function rather than two more fields**, for the reason `EquippedTool` is
	// a walk rather than a flag: an attachment's parent already says which part it
	// is on, and a cached pair would go stale the first time a script reparents
	// one.
	//
	// @param store   The world.
	// @param joint   The constraint.
	// @param first   Filled with the part `Attachment0` sits on.
	// @param second  Filled with the part `Attachment1` sits on, or a null entity.
	// @return Whether the first end resolves to a part and the second does too or
	//         names nothing, which pins the joint to the world. An `Attachment1`
	//         that was destroyed or has not arrived yet joins nothing.
	bool
	JointBodies(const ecs::Store &store, const Constraint &joint, ecs::Entity &first, ecs::Entity &second);

	// Which joint rows physics solved at its last admission, as a world resource.
	//
	// `JointInstance`, `WeldConstraint` and `Constraint` rows share one count
	// cap (`physics::PhysicsWorkLimits::Joints`). Over it, the rows with the
	// lowest entity ids are solved and the rest sit out as if disabled, so a
	// world past the cap keeps simulating. Physics writes this each scheduled
	// tick; it is derived, so a snapshot restores it empty and the next tick
	// recounts.
	//
	// @since v0.26.2
	struct JointAdmission {
		// Joint rows counted at the last admission.
		uint64_t Joints = 0;
		// Rows left out at the last admission; zero under the cap.
		uint64_t Inactive = 0;
		// The highest entity id solved. Every id at or below it is admitted.
		uint64_t LastAdmitted = UINT64_MAX;
	};

	// Whether physics admitted `joint` at its last count. True when no
	// admission has run, so a world that never ticked reports every joint.
	//
	// @param store The world.
	// @param joint A `JointInstance`, `WeldConstraint` or `Constraint` row.
	// @return `false` only when the joint sits past the cap.
	bool JointAdmitted(const ecs::Store &store, ecs::Entity joint);

	// The base `Constraint` class id, registering the scene tree on first call.
	//
	// The concrete classes - `BallSocketConstraint`,
	// `HingeConstraint`, `PrismaticConstraint`, `CylindricalConstraint`,
	// `RopeConstraint` and `SpringConstraint` - all derive from it and differ only
	// in the prototype row `Instance.new` copies.
	//
	// @return The class id.
	ecs::ClassId ConstraintClass();
}
