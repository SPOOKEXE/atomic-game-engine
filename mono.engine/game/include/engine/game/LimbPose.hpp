#pragma once

// Where a player's machine has the limbs of its own character, for the fall
// that may come.
//
// A host plays no animation, so a character it makes limp would fall from its
// rest pose. The client that plays it sends each ragdoll limb's bone now and
// then, and the host keeps the last (`physics::ReportLimbPose`), which checks
// every frame of it. Nothing is sent for a character with no ragdoll, and
// nothing while it is limp, since then the host's limbs are the pose.
//
// @tier L10 · shared

#include <engine/ecs/Entity.hpp>
#include <engine/physics/Ragdolls.hpp>

#include <cstddef>
#include <span>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::game {

	// Input ticks between two reports: ten a second at sixty ticks.
	inline constexpr uint64_t LIMB_POSE_TICKS = 6;

	// The limbs of `player`'s character as this machine draws them, or none when
	// it has no ragdoll to fall with or is limp.
	std::vector<physics::LimbPose> ReadLimbPose(const ecs::Store &store, ecs::Entity player);

	// Encodes a pose of at most `scene::MAXIMUM_RAGDOLL_LIMBS` limbs, 28 bytes
	// each. Rotations are quantised to sixteen bits a component.
	std::vector<std::byte> EncodeLimbPose(std::span<const physics::LimbPose> pose);

	// @return `false`, with `out` untouched, for another message, a malformed one
	//         or one naming more limbs than a ragdoll has.
	bool DecodeLimbPose(std::span<const std::byte> bytes, std::vector<physics::LimbPose> &out);
}
