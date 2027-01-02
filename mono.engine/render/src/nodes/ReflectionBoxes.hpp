#pragma once

// The baked `ReflectionProbe`s of a view as `reflection-probes.glsl` takes them.
//
// @tier L12 · client

#include "RendererAccess.hpp"

#include <engine/scene/environment/ReflectionProbe.hpp>

#include <SDL3/SDL_gpu.h>
#include <glm/glm.hpp>

#include <array>
#include <cstddef>

namespace engine::render {
	// As `REFLECTION_BOXES` of the shader.
	inline constexpr size_t MOST_REFLECTION_BOXES = 4;
	// Roughness past which a surface reflects nothing.
	inline constexpr float REFLECTION_ROUGHNESS_CUTOFF = 0.6f;

	struct ReflectionBoxRow {
		glm::vec4 Across{0.0f}, Up{0.0f}, Along{0.0f};
		glm::vec4 Half{0.0f}, From{0.0f}, Picture{0.0f};
	};

	struct ReflectionBoxUniforms {
		std::array<ReflectionBoxRow, MOST_REFLECTION_BOXES> Boxes{};
		glm::vec4 Count{0.0f};
	};

	// What one view is given: its block, and the picture of each box in it.
	struct ReflectionBoxes {
		ReflectionBoxUniforms Uniforms;
		std::array<SDL_GPUTexture *, MOST_REFLECTION_BOXES> Pictures{};
		size_t Count = 0;
	};

	// A probe's picture once it has arrived, or null. Null as well for a texture that is no such picture.
	//
	// @param side Set to the ways along its sharp square.
	SDL_GPUTexture *ReflectionPictureFor(
		const RendererAccess::Impl &state, const scene::ReflectionProbeState &probe, uint32_t &side
	);

	// @param side Of its picture.
	ReflectionBoxRow ReflectionRowOf(const scene::ReflectionProbeState &probe, uint32_t side);

	// The boxes nearest the eye that have their picture, in the order they count.
	ReflectionBoxes ReflectionBoxesFor(const RendererAccess::Impl &state, const core::Vector3 &eye);
}
