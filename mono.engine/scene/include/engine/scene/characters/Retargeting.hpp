#pragma once

// How the clips of one rig are read by another, on a `RetargetProfile`.
//
// The bytes are an `assets::RetargetProfileData`: both rigs' joints as they
// were when the profile was made, the bones that follow each other, and the
// corrections. Opaque here, as every baked block is. A profile is used to bake
// a clip for the target rig; playback only ever sees the baked clip.
//
// @tier L7 · shared

#include <engine/ecs/ClassId.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/StoreFwd.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::scene {

	// The baked profile. Kept where the baking happens and never sent.
	struct RetargetProfile {
		static constexpr size_t MAXIMUM_BYTES = 1024u * 1024u;

		std::vector<std::byte> Data;
		uint32_t Revision = 0;
	};

	// Replaces a profile's bytes and moves its revision.
	// @return `false` when the entity is not a `RetargetProfile` or there are
	//         too many bytes.
	bool SetRetargetProfile(ecs::Store &store, ecs::Entity instance, std::span<const std::byte> bytes);

	void RegisterRetargetingComponents();
	void RegisterRetargetingClasses(ecs::ClassId instance);
}
