#pragma once

// The colour clear things give the light of the sun, beside the map of its shadow around the
// eye. Each blended caster adds what it takes from the light, in nepers: a solid by the metres
// light goes in it, a sheet once. So they need no order, as rays do not (`ray-scene.glsl`).
// `sun-tint.glsl` reads it.
//
// Nothing is made and nothing is drawn in a world where no clear thing casts. Whether the
// image holds the frame's casters is `BeamUniforms::SunCascade.w`.

#include "nodes/ClearLook.hpp"

#include <SDL3/SDL_gpu.h>
#include <glm/mat4x4.hpp>

#include <cstdint>
#include <vector>

namespace engine::render {
	class SunTint {
	  public:
		SunTint() = default;
		SunTint(const SunTint &) = delete;
		SunTint &operator=(const SunTint &) = delete;
		~SunTint();

		// Draws the clear casters among `count` slots from `first` that fall in the map.
		//
		// @param shadow The map of what stops the light, drawn already for the same `light`.
		// @param draws  Grows by the draws made.
		// @return Whether the image holds anything.
		bool Record(
			RendererAccess::Impl &state,
			SDL_GPUCommandBuffer *command,
			uint32_t first,
			uint32_t count,
			SDL_GPUTexture *shadow,
			const glm::mat4 &light,
			uint32_t &draws
		);

		// Null until the first caster.
		SDL_GPUTexture *Image() const {
			return Map;
		}

	  private:
		bool Ensure(RendererAccess::Impl &state);

		SDL_GPUDevice *Device = nullptr;
		SDL_GPUTexture *Map = nullptr;
		ClearLook Look;
		bool Tried = false;
		std::vector<ClearLook::Thing> Casters;

		// The clear casters of a stretch of scene slots and how far each reaches. An imported
		// place has thousands of clear things, of which a map holds a few, so they are read
		// again only when some slot was written since. See `SlotStamps`.
		struct Clear {
			glm::vec3 Place;
			float Reach = 0.0f;
			uint32_t Slot = 0;
		};
		std::vector<Clear> Known;
		uint32_t KnownStamp = 0;
		uint32_t KnownFirst = 0;
		uint32_t KnownCount = 0;
	};
}
