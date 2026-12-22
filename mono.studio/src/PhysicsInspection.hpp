#pragma once

// What Studio's Physics Profiler shows of one world's contacts, joints and
// destruction, and the physics problems it lists before play.
//
// Pure reads of one store, so the panel and the headless tests ask the same
// questions. Live rows come from the last physics step; nothing is cached.

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/ClassId.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/physics/BodyInspection.hpp>
#include <engine/scene/BreakGroup.hpp>
#include <engine/scene/Constraints.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace studio {

	// One pair of colliders touching.
	struct ContactRow {
		engine::ecs::Entity A;
		engine::ecs::Entity B;
		engine::core::Vector3 Normal;
		uint8_t Points = 0;
		// The deepest overlap of its points, in metres.
		float Depth = 0.0f;
		bool Trigger = false;
		// What the last step pushed with, in newton seconds, the two materials,
		// and what they agreed on.
		engine::physics::ContactPush Push{};
	};

	// The contacts of the last step, in pair order. At most `limit` rows;
	// `total` is set to how many there were.
	std::vector<ContactRow> InspectContacts(const engine::ecs::Store &store, size_t limit, size_t &total);

	// One joint: a `Constraint` or a `WeldConstraint`.
	struct JointRow {
		engine::ecs::Entity Joint;
		bool Weld = false;
		bool Enabled = false;
		// Solved in the last step.
		bool Active = false;
		bool Broken = false;
		// Newtons and newton metres carried, and the limits that break it, zero
		// for none.
		float Force = 0.0f;
		float Torque = 0.0f;
		float BreakForce = 0.0f;
		float BreakTorque = 0.0f;
	};

	// Every joint in `store`, by entity id.
	std::vector<JointRow> InspectJoints(engine::ecs::Store &store);

	// One `BreakGroup`.
	struct BreakGroupRow {
		engine::ecs::Entity Group;
		size_t Standing = 0;
		size_t Fallen = 0;
		size_t Links = 0;
	};

	// A world's destruction: its limits, what it has done, and its groups.
	struct DestructionView {
		engine::scene::DestructionLimits Limits;
		engine::scene::DestructionState State;
		uint64_t DroppedReports = 0;
		size_t FallenPieces = 0;
		std::vector<BreakGroupRow> Groups;
	};

	DestructionView InspectDestruction(engine::ecs::Store &store);

	// Something that will not behave as authored once the world plays.
	struct PhysicsProblem {
		engine::ecs::Entity Instance;
		std::string Text;
	};

	// Problems Studio lists before play, by instance id and then in the order
	// they are checked: joints that join nothing or join across worlds, limits
	// whose lower end is above the upper, motors and servos without a force cap,
	// welds that close a loop at a different pose than the rest of the loop
	// holds, continuous collision asked of a shape it is not done for, break
	// limits that are not finite, the vehicles and ragdolls
	// `physics::CheckVehicles` and `physics::CheckRagdolls` find wanting, break
	// groups over the world's limits, and a world whose 32 collision groups are
	// all taken.
	std::vector<PhysicsProblem> ValidatePhysics(engine::ecs::Store &store);

	// What the viewport's physics overlay draws.
	struct PhysicsOverlayWants {
		// Contact points and their normals.
		bool Contacts = false;
		// Joint attachments, the line between them, axes and limits.
		bool Joints = false;
		// Each moving body's centre of mass, whether it falls, rests or sleeps.
		bool Mass = false;
		// Bodies outlined green while awake, and in their sleeping set's colour
		// while asleep.
		bool Sleep = false;
		// Each wheel's line to where it touches the ground, and the normal there.
		bool Vehicles = false;
		// The limbs a standing ragdoll would make, and its joints' limits.
		bool Ragdolls = false;
		// Each turning body's radius of gyration about the world axes, both ways
		// from its centre of mass.
		bool Inertia = false;
		// A line from each welded part to its assembly's root, and a mark on
		// the root.
		bool Assemblies = false;
		// Simulated parts that continuous collision sweeps, outlined: `Swept`
		// in amber and `Continuous` in red.
		bool Continuous = false;
		// Trigger colliders, outlined.
		bool Triggers = false;
		// Simulated parts outlined grey for the server and in one colour per
		// owning player otherwise.
		bool Owners = false;
		// The last step's impulse at each contact point, as it pushed the second
		// of the pair, a decade of newton seconds to a quarter metre. The
		// labels say how much and between which materials.
		bool Impulses = false;

		// Whether anything is asked for.
		bool Any() const {
			return Contacts || Joints || Mass || Sleep || Vehicles || Ragdolls || Inertia || Assemblies ||
				   Continuous || Triggers || Owners || Impulses;
		}
	};

	// One world-space segment, coloured as imgui's `IM_COL32` packs it.
	struct OverlayLine {
		engine::core::Vector3 From;
		engine::core::Vector3 To;
		uint32_t Colour = 0;
	};

	// The physics overlay of what lies within `reach` metres of `eye`, at most
	// `limit` lines. A pure read of the last step, in entity order.
	std::vector<OverlayLine> PhysicsOverlayLines(
		engine::ecs::Store &store,
		const PhysicsOverlayWants &wants,
		const engine::core::Vector3 &eye,
		float reach,
		size_t limit
	);

	// Words beside a point in the world.
	struct OverlayLabel {
		engine::core::Vector3 At;
		std::string Text;
	};

	// For the `Impulses` overlay, each touching pair's materials, impulse, and
	// dynamic friction, for the `limit` pairs nearest `eye` within `reach`.
	std::vector<OverlayLabel> PhysicsOverlayLabels(
		const engine::ecs::Store &store,
		const PhysicsOverlayWants &wants,
		const engine::core::Vector3 &eye,
		float reach,
		size_t limit
	);

	// What one constraint handle edits.
	enum class HandleKind : uint8_t {
		// One end of a limited axis.
		Limit,
		// Where a driven axis pulls to: `Target` along a linear axis, or its
		// turn about X.
		Target,
		// An actuator's `LinearVelocity` or `AngularVelocity`.
		Speed,
		// `BreakForce` and `BreakTorque`, on a log scale: a value v is a load of
		// 10^v - 1, so one drag reaches from a newton to a meganewton.
		BreakForce,
		BreakTorque,
	};

	// One handle of a constraint, which the viewport lets an author drag.
	struct ConstraintHandle {
		HandleKind Kind = HandleKind::Limit;
		uint8_t Axis = 0;
		bool Angular = false;
		// For a limit, the upper end.
		bool Upper = false;
		// Where it is drawn, and how far it moves in the world for one unit of
		// `Value`.
		engine::core::Vector3 Position;
		engine::core::Vector3 Direction;
		// What it edits now, in metres, radians, per second, or the log load.
		float Value = 0.0f;
	};

	// The handles of `joint`, whose first attachment sits at `frame`: each
	// limited axis's two ends, each driven axis's target, each actuator's speed,
	// and the two break loads.
	std::vector<ConstraintHandle>
	ConstraintHandles(const engine::scene::Constraint &joint, const engine::core::CFrame &frame);

	// How far a handle's value moves when the pointer moves `along` pixels on
	// screen, where one unit of the handle's direction spans `unit` pixels.
	// Zero for a direction seen end on.
	float HandleDragDelta(float along, float unit);

	// `joint` with one handle at `value`: a limit kept on its side of the other
	// end and an angle within a half turn, a break load at zero or more. Nothing
	// for a value that is not finite.
	std::optional<engine::scene::Constraint>
	WithHandle(const engine::scene::Constraint &joint, const ConstraintHandle &handle, float value);

	// One handle of an attachment: an arrow along one of its axes, or a point on
	// the ring that turns it about one. Turning a constraint's first attachment
	// is how its axis is aimed.
	struct AttachmentHandle {
		uint8_t Axis = 0;
		bool Turn = false;
		engine::core::Vector3 Position;
		// One metre along the arrow, or one radian round the ring.
		engine::core::Vector3 Direction;
	};

	// The handles of an attachment at `world`.
	std::vector<AttachmentHandle> AttachmentHandles(const engine::core::CFrame &world);

	// The attachment frame, in its part's space, after `handle` moved `amount`
	// metres or radians from `local`, along or about the attachment's own axis.
	// Nothing for an amount that is not finite.
	std::optional<engine::core::CFrame>
	MovedAttachment(const engine::core::CFrame &local, const AttachmentHandle &handle, float amount);

	// Joins two parts with a new instance of `klass`. A `WeldConstraint` names
	// the parts; any other constraint gets an Attachment on each part, both at
	// the point halfway between them and facing the world's axes, so a hinge
	// turns about world X until its attachment is turned. The joint goes under
	// `first`.
	//
	// @return What was made, the joint last, or nothing when either part is not
	//         a placed part, the two are one, or `klass` is not a constraint.
	std::vector<engine::ecs::Entity> ConnectParts(
		engine::ecs::Store &store,
		engine::ecs::Entity first,
		engine::ecs::Entity second,
		engine::ecs::ClassId klass
	);
}
