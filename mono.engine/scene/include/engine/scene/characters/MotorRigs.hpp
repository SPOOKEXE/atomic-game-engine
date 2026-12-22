#pragma once

// Rigs an author built from parts and `Motor6D` joints, the way Roblox's are.
//
// **A motor rig is posed, not simulated.** The joints of a model with a
// `Humanoid` or an `Animator` are read once, as a tree out of the part no motor
// moves, and become what `MakeCharacter` builds by hand: a `Skeleton` on that
// root part, one `Bone` per motor named after the part it moves, and a
// `CharacterLimb` on each moved part. After that the rig is animated, replicated,
// cloned and drawn by the code every character already uses, and a client poses
// its own limbs.
//
// A `Motor6D` outside such a model animates nothing, so physics holds it as the
// `Weld` it derives from.
//
// **A skinned part wears its rig's bones.** A part drawing a mesh with joints
// and no bones of its own gets an empty `Skeleton`, and the renderer takes its
// palette from the root it hangs off. The rig's rest pose is the bind pose.
//
// @tier L7 · shared

#include <engine/core/types/CFrame.hpp>
#include <engine/ecs/ClassId.hpp>
#include <engine/ecs/Entity.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>

namespace engine::ecs {
	class Store;
	class Scheduler;
	enum class Phase : uint8_t;
}

namespace engine::scene {

	// What a `Motor6D` holds beyond its `JointInstance`.
	//
	// @since v0.27
	struct MotorJoint {
		// The `Bone` that moves `Part1`, or null while the motor is a plain weld.
		ecs::Entity Bone;

		// A cloned motor moves the cloned bone. See `ecs::TypeDescriptor::Relink`.
		void Relink(const std::function<ecs::Entity(ecs::Entity)> &replace) {
			Bone = replace(Bone);
		}
	};

	// The `Motor6D` class id, registering the scene tree on first call.
	ecs::ClassId Motor6DClass();

	// Resource: what the last `BindMotorRigs` saw of the joint tables and of the
	// things that animate, so an unchanged world is not scanned again.
	struct MotorRigState {
		uint64_t Motors = 0;
		uint64_t Joints = 0;
		uint64_t Drivers = 0;

		bool operator==(const MotorRigState &) const = default;
	};

	// Whether a joint is a motor whose part the rig's pose places, so nothing
	// else holds the two parts together.
	bool MovesBone(const ecs::Store &store, ecs::Entity joint);

	// Lets the rig's bones move the vertices of a limb whose mesh carries skin
	// weights: gives it the jointless `Skeleton` the renderer reads as "wears the
	// bones of its `CharacterLimb::Root`". Does nothing for any other part.
	void SkinMotorLimb(ecs::Store &store, ecs::Entity part);

	// Builds the skeleton and limbs of every motor rig that has none.
	//
	// Runs on the authority, and on a replica only for a rig the client made.
	// Bones are numbered parents first and by name among siblings, so two rigs
	// with the same joints share a `Skeleton::Rig` name and each other's clips.
	// `Bone` children the root already has join the skeleton: they are what a
	// skinned mesh is bound to. A moved part becomes anchored, since the pose
	// places it, and stops colliding when the rig has a `Humanoid`, whose root
	// collides for it as a capsule reaching down to `HipHeight`.
	//
	// @return How many motors were bound.
	// @since v0.27
	size_t BindMotorRigs(ecs::Store &store);

	// Runs `BindMotorRigs` each tick in `phase`: the authority's simulation binds
	// in `PreSimulation`, a replica its own rigs in `Animation`.
	void RegisterMotorRigSystems(ecs::Scheduler &scheduler, ecs::Phase phase);
}
