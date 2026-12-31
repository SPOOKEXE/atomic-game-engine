#pragma once

// Boxes whose surroundings a developer has baked into a picture, for what shines in them. The guide is
// docs/engine/BOUNCED_LIGHT.md.
//
// @tier L7 · shared

#include <engine/core/Name.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Classes.hpp>

#include <cstddef>
#include <cstdint>
#include <span>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	// On a `ReflectionProbe`: a box, a place in it, and the picture of all that is to be seen from
	// there. What shines in the box reflects that picture where the screen does not show what it
	// reflects, as if everything in it lay on the sides of the box.
	//
	// @since v0.28
	struct ReflectionProbe {
		// The whole box, in metres, round the instance's place and turned with it.
		core::Vector3 Size{16.0f, 8.0f, 16.0f};
		// Where the picture is taken from, from the middle of the box and along its sides.
		core::Vector3 Offset;
		// Multiplies the baked light.
		float Intensity = 1.0f;
		// Metres inside the box's sides over which its reflections fade in.
		float Fade = 0.0f;
		// Texels along a side of the sharpest copy: 64, 128, 256 or 512.
		uint32_t Resolution = 256;
		// The picture the bake wrote, or invalid before there is one.
		core::Name Baked;
		bool Enabled = true;
	};

	inline constexpr uint32_t MINIMUM_REFLECTION_RESOLUTION = 64;
	inline constexpr uint32_t MAXIMUM_REFLECTION_RESOLUTION = 512;

	// The resolution a bake takes for one that was asked for: the next power of two, in the limits.
	uint32_t ReflectionResolution(int64_t asked);

	// One box, resolved for a renderer.
	struct ReflectionProbeState {
		core::CFrame Frame;
		core::Vector3 Size;
		core::Vector3 Offset;
		float Intensity = 1.0f;
		float Fade = 0.0f;
		core::Name Baked;
	};

	// A box as it stands, baked or not.
	ReflectionProbeState ReflectionProbeStateOf(const core::CFrame &frame, const ReflectionProbe &probe);

	inline constexpr size_t MAX_SCENE_REFLECTION_PROBES = 16;

	// The enabled boxes that have been baked, the smallest first, so that a room counts before the
	// house it is in.
	//
	// @return How many of `out` were written.
	size_t ResolveReflectionProbes(const ecs::Store &store, std::span<ReflectionProbeState> out);

	ecs::ClassId ReflectionProbeClass();

	// Adds the component. Called by `RegisterSceneComponents`.
	void RegisterReflectionProbeComponent();

	// Registers `ReflectionProbe` under `pvInstance`.
	void RegisterReflectionProbeClass(ecs::ClassId pvInstance);
}
