#pragma once

// Shapes and controls shared by everything `deform` simulates on a body.
//
//   DeformCollider  a sphere, capsule, box or plane parented to a Bone, an
//                   Attachment or a part, following its frame: what cloth,
//                   strands, spring chains and soft tissue are kept out of
//                   without the body being a part (a thigh, an upper arm)
//
// Three rows ride on the deformable classes rather than being instances of
// their own, so they read as those classes' properties:
//
//   DeformColliderGroup  `ColliderGroup`: every DeformCollider of that Group in
//                        the same model is used, beside CollideWithParts
//   DeformInertia        how much of the body's own motion the simulation
//                        feels: world and local inertia, speed limits, a
//                        centrifugal share and teleport handling (MagicaCloth
//                        style), shared by MeshCloth, ClothGroup,
//                        ClothStrand and SpringBoneController; the
//                        shaping itself is `InertiaShaping.hpp`
//   ClothLimits          per-vertex limits for a MeshCloth: how far a vertex
//                        may leave its animated place, a backstop sphere that
//                        keeps it out of the body, and a weight attribute
//
// @tier L7 · shared

#include <engine/core/Name.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/ClassId.hpp>
#include <engine/ecs/Entity.hpp>

#include <cstdint>
#include <optional>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {

	enum class DeformColliderShape : uint8_t {
		Sphere,
		Capsule,
		Box,
		// The half-space below the frame's up vector.
		Plane,
	};

	// The DeformCollider row: a shape in its parent's frame.
	struct DeformCollider {
		// Where the shape sits in its parent's frame; a capsule runs along its
		// up vector.
		core::CFrame Offset;
		// A box's full size.
		core::Vector3 Size{1.0f, 1.0f, 1.0f};
		float Radius = 0.5f;
		// A capsule's length between its two cap centres.
		float Length = 1.0f;
		core::Name Group;
		DeformColliderShape Shape = DeformColliderShape::Sphere;
		bool Enabled = true;
		uint8_t Reserved[2] = {};
	};

	// The ColliderGroup row of a deformable: which DeformColliders it meets.
	struct DeformColliderGroup {
		core::Name Group;
	};

	// What happens when the body moves further in one step than it could have.
	enum class DeformTeleportMode : uint8_t {
		// Nothing: the jump is felt like any motion.
		None,
		// The simulation is carried along by the jump, keeping its shape.
		Keep,
		// The simulation starts again at its rest pose.
		Reset,
	};

	// The inertia block: how much of the body's motion the simulation feels.
	struct DeformInertia {
		// 0 carries the simulation with the body's motion through the world
		// (it feels none), 1 leaves it to inertia (today's behaviour).
		float WorldInertia = 1.0f;
		// Studs a second and degrees a second past which the body's motion is
		// carried rigidly instead of felt; 0 for no limit.
		float WorldSpeedLimit = 0.0f;
		float WorldRotationLimit = 0.0f;
		// The same as WorldInertia for motion of the body relative to its root
		// (a limb swinging): 0 feels none of it.
		float LocalInertia = 1.0f;
		// While rotation is carried rigidly, how much of the outward pull a
		// turning frame gives is added back: 0 none, 1 all of it.
		float CentrifugalScale = 0.0f;
		// Studs a second no particle may exceed; 0 for no limit.
		float ParticleSpeedLimit = 0.0f;
		// A step moving the body further than this (studs, degrees) is a
		// teleport; 0 never.
		float TeleportDistance = 0.0f;
		float TeleportRotation = 0.0f;
		DeformTeleportMode TeleportMode = DeformTeleportMode::Keep;
		uint8_t Reserved[3] = {};
	};

	// The ClothLimits row of a MeshCloth: limits relative to where the part
	// puts each vertex (its animated place).
	struct ClothLimits {
		// Studs a vertex may move from its animated place; 0 for no limit.
		float MaxDistance = 0.0f;
		// A sphere of BackstopRadius set BackstopDistance behind each vertex
		// along its animated normal, which the vertex stays outside of: the
		// body's skin without a surface query. Radius 0 for none.
		float BackstopDistance = 0.0f;
		float BackstopRadius = 0.0f;
		// An attribute channel (0 to 3) of the drawn mesh read per vertex as
		// (move, max distance scale, backstop scale, friction scale): move 0
		// fixes a vertex to its animated place, 1 frees it. -1 for none.
		int32_t WeightAttribute = -1;
		// Cloths sharing a Body step innermost first, each finished surface a
		// contact surface for the layers above it.
		int32_t Layer = 0;
		// How much an outer layer pushes back on the one under it, 0 to 1.
		float LayerCoupling = 0.0f;
		// Before building, the drawn mesh is reduced until no edge is shorter
		// than this (studs) and the reduced mesh is simulated; 0 simulates the
		// drawn mesh.
		float ProxyEdge = 0.0f;
	};

	// Enum names, for `EnumTable` and properties.
	const core::Name &DeformColliderShapeEnum();
	const core::Name &DeformTeleportModeEnum();

	ecs::ClassId DeformColliderClass();

	// The collider's world frame (its parent's frame times Offset), or
	// nullopt when the parent has no frame.
	std::optional<core::CFrame> DeformColliderFrame(const ecs::Store &store, ecs::Entity collider);

	// The model `entity` belongs to: its ancestor just under a root service
	// (or itself), so colliders of one character are not met by another's.
	ecs::Entity DeformModelOf(const ecs::Store &store, ecs::Entity entity);

	// One DeformCollider a deformable meets, and where it is now.
	struct DeformColliderPlacement {
		ecs::Entity Entity;
		DeformCollider Row;
		core::CFrame Frame;
	};

	// Every enabled DeformCollider whose Group is `group`, in `owner`'s model
	// and with a frame, by entity id. None for an empty group.
	std::vector<DeformColliderPlacement>
	DeformCollidersOf(const ecs::Store &store, ecs::Entity owner, core::Name group);

	// How deep `point` is inside the shape `row` describes placed at `frame`
	// (negative outside), and the outward normal at the nearest surface point.
	// A plane is the half-space below the frame's up vector.
	float DeformColliderDepth(
		const DeformCollider &row,
		const core::CFrame &frame,
		const core::Vector3 &point,
		core::Vector3 &normal
	);

	// Called by `RegisterSceneComponents`, after everything before it.
	void RegisterDeformColliderComponents();

	// Called by the class tree once `Instance` exists.
	void RegisterDeformColliderClasses(ecs::ClassId instance);

	// The shared rows' properties on a class that carries them.
	void RegisterColliderGroupProperty(ecs::ClassId owner);
	void RegisterInertiaProperties(ecs::ClassId owner);
	void RegisterClothLimitProperties(ecs::ClassId owner);
}
