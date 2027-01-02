#pragma once

// The balls of `View::LightProbeOrbs` and `View::ReflectionProbeOrbs`, for the `adornments` node: one
// where each probe stands, that shows what is baked for it.
//
// @tier L12 · client

#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "SceneDepth.hpp"

#include <engine/core/types/Vector3.hpp>

#include <SDL3/SDL_gpu.h>
#include <glm/glm.hpp>

#include <cstdint>

namespace engine::render {
	struct View;

	struct ProbeOrbFrame {
		// As `PassClip::OfScene` gives it.
		PassClip ViewProjection;
		core::Vector3 Eye;
		// What a mirror ball shows for the sky, which its picture leaves out.
		glm::vec3 Sky{0.0f};
		// xy depth texels per target pixel, z 1 when there is a depth to test.
		glm::vec4 Depth{0.0f};
		SDL_GPUTexture *SceneDepth = nullptr;
		SDL_GPUSampler *DepthSampler = nullptr;
	};

	class ProbeOrbs {
	  public:
		static bool Any(const View &view);

		// @param image The format of the image they go over.
		bool Ensure(RendererAccess::Impl &state, SDL_GPUTextureFormat image);

		// Draws them into an open pass, the farthest box first.
		//
		// @return The draws made.
		uint32_t Draw(
			RendererAccess::Impl &state,
			SDL_GPUCommandBuffer *command,
			SDL_GPURenderPass *pass,
			SDL_GPUTextureFormat image,
			const View &view,
			const ProbeOrbFrame &frame
		) const;

	  private:
		TargetPipeline Pipeline;
		bool Tried = false;
	};
}
