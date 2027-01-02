#pragma once

// IK bone controllers: a chain of `Bone`s that reaches for a target, on top
// of whatever animation posed it.
//
//   IKHierarchyBoneController  the chain is RootBone and then each bone's
//                              first Bone child, ChainLength bones long (0:
//                              until a bone has none)
//   IKCustomBoneController     the chain is whatever SetChain / AddBone made
//                              it, in that order
//
// Both carry the same `IKBoneController` settings and are solved by one
// function, `SolveBoneController`: the chain's world joint positions are
// solved toward Target (Solver: TwoBone for exactly three joints, Fabrik or
// Ccd for any), the bones are turned onto them, and each bone's
// `Bone::Transform` is blended toward the result by Weight - so an animated
// pose is the starting point, never thrown away.
//
// AutoTick controllers are solved every presented frame between
// `evaluate-animations` and `resolve-bones`. Others are solved when a script
// calls `Solve`. Each solve keeps every chain bone's transform before and
// after it, which `BoneInterpolations` hands back for a caller that wants to
// blend between ticks itself.
//
// @tier L7 · shared

#include <engine/core/types/CFrame.hpp>
#include <engine/ecs/ClassId.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/StoreFwd.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace engine::ecs {
	class Scheduler;
}

namespace engine::scene {

	enum class IKSolver : uint8_t {
		TwoBone,
		Fabrik,
		Ccd,
	};

	// The row both IK controller classes share: target, pole, weight and solver.
	struct IKBoneController {
		// What the chain's tip reaches for: a part, attachment, bone or tracked
		// mesh point.
		ecs::Entity Target = ecs::NULL_ENTITY;
		// What the chain's middle bends toward, as Target is read.
		ecs::Entity Pole = ecs::NULL_ENTITY;
		// 0 leaves the animated pose, 1 is the full solve.
		float Weight = 1.0f;
		float Tolerance = 1e-3f;
		int32_t Iterations = 16;
		IKSolver Solver = IKSolver::Fabrik;
		bool AutoTick = true;
		bool Enabled = true;
		uint8_t Reserved[1] = {};
	};

	// An IKHierarchyBoneController's chain: RootBone and its first Bone children,
	// ChainLength bones long (0 runs until a bone has none). Spring chains read it too.
	struct IKHierarchyChain {
		ecs::Entity RootBone = ecs::NULL_ENTITY;
		int32_t ChainLength = 0;
		uint8_t Reserved[4] = {};
	};

	inline constexpr size_t IK_CUSTOM_CAPACITY = 32;

	// An IKCustomBoneController's chain, root first, as SetBoneChain wrote it.
	struct IKCustomChain {
		uint32_t Count = 0;
		uint8_t Reserved[4] = {};
		ecs::Entity Bones[IK_CUSTOM_CAPACITY] = {};
	};

	// A bone chain that swings: each joint after the root trails its animated
	// place with inertia, sags under Gravity, is pulled back by Stiffness and
	// slowed by Damping, keeps its bone's length, and turns no further than
	// AngleLimit from the animated direction. The chain comes from the
	// controller's IKHierarchyChain (RootBone and ChainLength). A tail, a
	// ponytail, an antenna, a soft part on a chain.
	//
	// It steps on its own clock, 60 steps a second of Substeps substeps each,
	// whatever the frame rate: Stiffness and Damping are shares of a 60th of a
	// second, taken as `1 - (1 - S)^(60 h)` over a substep of h seconds, so a
	// chain swings the same at 30 and at 144 frames a second. What is drawn
	// is the animated pose of the frame plus each joint's offset from its
	// animated place, taken between the clock's last two substeps, so the
	// root and a stiff chain sit exactly on the animation.
	//
	// Each joint is a sphere of Radius and each bone a capsule of Radius,
	// kept out of every DeformCollider of the controller's ColliderGroup in
	// its model (a tail between two thigh capsules). The inertia block
	// (`DeformInertia`) takes the chain's root bone as its frame: past the
	// speed limits, and for the share 1 - WorldInertia, the root's motion
	// carries the chain rigidly; LocalInertia does the same for each joint's
	// animated motion relative to the root; TeleportMode Keep carries the
	// chain through a jump and Reset puts it back on its animated pose.
	//
	// SkinMesh, when set, names a part (a MeshPart, so the GPU does not skin
	// it again) drawing an EditableMesh whose Joints name the chain's
	// `Bone::Joint` slots, or any other bone of the same skeleton. Each step
	// rewrites its positions from the shape captured when it was first set: a
	// vertex any chain bone moves is dual-quaternion skinned, so a folded soft
	// part keeps its volume, and one only other bones move is skinned exactly
	// as the renderer skins the rig, so a seam shared with the rig's own mesh
	// stays closed. Clearing it, disabling or destroying the controller writes
	// that shape back.
	//
	// While an editor's `AnimationPreview` poses the rig, the chain hangs from
	// and writes the previewed pose, never the `Bone` rows.
	struct SpringBoneChain {
		ecs::Entity SkinMesh = ecs::NULL_ENTITY;
		// Per second squared, in the world.
		core::Vector3 Gravity{0.0f, -20.0f, 0.0f};
		// How hard each joint is pulled to its animated place, 0 to 1, per
		// 60th of a second.
		float Stiffness = 0.2f;
		// How much of a joint's velocity is lost per 60th of a second, 0 to 1.
		float Damping = 0.15f;
		// Degrees a bone may turn from its animated direction; 0 is no limit.
		float AngleLimit = 0.0f;
		// 0 leaves the animated pose, 1 is the full swing.
		float Weight = 1.0f;
		bool Enabled = true;
		uint8_t Reserved[3] = {};
		// Studs: each joint's sphere and each bone's capsule against colliders.
		float Radius = 0.1f;
		// Substeps of each 60 Hz step, 1 to 16.
		int32_t Substeps = 2;
	};

	const core::Name &IKSolverEnum();

	ecs::ClassId IKHierarchyBoneControllerClass();
	ecs::ClassId IKCustomBoneControllerClass();

	// A frame anything can be aimed at or pinned to: a part's transform, an
	// attachment's world frame, a bone's resolved frame, or a tracked mesh
	// point. Nullopt when the target is gone or is none of these.
	std::optional<core::CFrame> TargetFrameOf(const ecs::Store &store, ecs::Entity target);

	// The controller's chain, root first, skipping bones that are gone.
	std::vector<ecs::Entity> BoneChainOf(const ecs::Store &store, ecs::Entity controller);

	// Sets a custom controller's chain. False for a non-custom controller or
	// more than `IK_CUSTOM_CAPACITY` bones or anything that is not a Bone.
	bool SetBoneChain(ecs::Store &store, ecs::Entity controller, std::span<const ecs::Entity> bones);

	// Solves one controller now. False when it has no usable chain or target.
	bool SolveBoneController(ecs::Store &store, ecs::Entity controller);

	// Solves every enabled AutoTick controller.
	size_t SolveBoneControllers(ecs::Store &store);

	// Advances every enabled spring bone chain's clock by `dt` seconds, and
	// writes its bones; with no time passed they are drawn as they hung.
	// `scene.ik` calls it once a frame with the time the world has moved on.
	// Returns how many.
	size_t StepSpringBones(ecs::Store &store, float dt);

	ecs::ClassId SpringBoneControllerClass();

	// Adds `scene.ik` (IK controllers, then spring chains) to PreRender after
	// `evaluate-animations` and before `resolve-bones` where those are present.
	void RegisterBoneControllerSystem(ecs::Scheduler &scheduler);

	// One chain bone's transform before and after the last solve.
	struct BoneInterpolation {
		ecs::Entity Bone;
		core::CFrame Previous;
		core::CFrame Current;
	};

	// Each chain bone's `Bone::Transform` before and after the last solve.
	std::vector<BoneInterpolation> BoneInterpolations(const ecs::Store &store, ecs::Entity controller);

	// How far the chain's tip ended from Target after the last solve, with
	// Weight applied. Nullopt before a solve.
	std::optional<float> BoneControllerError(const ecs::Store &store, ecs::Entity controller);

	void RegisterBoneControllerComponents();
	void RegisterBoneControllerClasses(ecs::ClassId instance);
}
