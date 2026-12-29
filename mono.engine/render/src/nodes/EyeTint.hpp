#pragma once

// The colour clear things give what is seen through them, in frames that draw their glass. Each
// thing adds what it takes along the look of the eye, in nepers: a solid by the metres, a sheet
// once. `surface-shading.glsl` colours the picture behind the nearest one with the sum, so a
// pane that stands behind another counts too, although only the nearest is drawn.
//
// Nothing is made and nothing is drawn while no coloured glass is in view.

#include "nodes/ClearLook.hpp"

#include <glm/mat4x4.hpp>

#include <cstdint>
#include <span>
#include <vector>

namespace engine::render {
	class EyeTint {
	  public:
		EyeTint() = default;
		EyeTint(const EyeTint &) = delete;
		EyeTint &operator=(const EyeTint &) = delete;
		~EyeTint();

		// Where a picture is seen from.
		struct View {
			glm::mat4 ViewProjection;
			glm::vec3 Eye;
			// `PbrUniforms::CameraDepth`.
			glm::vec4 CameraDepth;
			uint32_t Width = 0, Height = 0;
			// Metres to the nearest solid thing at each pixel.
			SDL_GPUTexture *Depth = nullptr;
			// Metres to the far plane.
			float Far = 0.0f;
		};

		// Draws those of `things` that light goes through. Their rows are found here. One that is
		// `OverSky` counts only where the depth has nothing: elsewhere the picture has it already.
		//
		// @param drawn Where the slots of `State.DrawOrder` begin.
		// @param draws Grows by the draws made.
		// @return Whether the image holds anything. If not, all of them are white.
		bool Record(
			RendererAccess::Impl &state,
			SDL_GPUCommandBuffer *command,
			std::span<const ClearLook::Thing> things,
			uint32_t drawn,
			const View &view,
			uint32_t &draws
		);

		SDL_GPUTexture *Image() const {
			return Takes;
		}

	  private:
		bool Ensure(RendererAccess::Impl &state, uint32_t width, uint32_t height);

		SDL_GPUDevice *Device = nullptr;
		SDL_GPUTexture *Takes = nullptr;
		uint32_t Width = 0, Height = 0;
		ClearLook Look;
		std::vector<ClearLook::Thing> Clear;
	};
}
