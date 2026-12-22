#pragma once

// What a vehicle or a ragdoll gets wrong before it plays, how each wheel is
// doing while it does, and where a ragdoll's limbs and limits are, for Studio's
// list of physics problems and its overlay.
//
// Reads of one store, so the editor and headless tests ask the same questions.
//
// @tier L8 · shared

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/scene/Components.hpp>

#include <cstddef>
#include <string>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::physics {

	// Something about a vehicle or a ragdoll that will not play as authored.
	struct RigProblem {
		ecs::Entity Instance;
		std::string Text;
	};

	// Vehicles with no chassis or an anchored one, with no wheel joined to the
	// chassis or none that drives, and wheel joints that belong to no vehicle. By
	// controller, then by wheel.
	std::vector<RigProblem> CheckVehicles(ecs::Store &store);

	// Ragdolls that hang from nothing, limbs that name a bone the rig does not
	// have or hang from a limb that is not there, limits whose lower end is above
	// the upper, limbs that overlap where the character stands and would push
	// apart when it goes limp, and, in a world physics was prepared for,
	// characters with no room to get up where they are. By controller.
	std::vector<RigProblem> CheckRagdolls(ecs::Store &store);

	// What one wheel did in the last step.
	struct WheelRow {
		ecs::Entity Joint;
		ecs::Entity Vehicle;
		// What it stands on, or nothing in the air.
		ecs::Entity Ground;
		// Of `scene::WheelState`.
		float Compression = 0.0f;
		float Load = 0.0f;
		float SlipRatio = 0.0f;
		float SlipAngle = 0.0f;
		float SteerAngle = 0.0f;
		float SpinSpeed = 0.0f;
	};

	// Every wheel joint, by entity id. `Vehicle` is the controller whose chassis
	// it is joined to, or nothing.
	std::vector<WheelRow> InspectWheels(ecs::Store &store);

	// One limb of a ragdoll as it would be made now, and the turns its joint
	// allows.
	struct LimbPreview {
		ecs::Entity Bone;
		// The bone, where the joint to its parent limb turns.
		core::CFrame Joint;
		// The limb's middle.
		core::CFrame Frame;
		core::Vector3 Size;
		scene::ShapeKind Shape = scene::ShapeKind::Box;
		// Degrees about the joint's X, Y and Z. Zero for the first limb.
		core::Vector3 LowerAngles;
		core::Vector3 UpperAngles;
		// The limb it hangs from, its own index for the first.
		size_t Parent = 0;
	};

	// The limbs `controller` would make if the character went limp now, in the
	// order they are made. Empty when it hangs from no character.
	std::vector<LimbPreview> PreviewRagdoll(const ecs::Store &store, ecs::Entity controller);
}
