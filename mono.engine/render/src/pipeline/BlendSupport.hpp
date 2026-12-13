#pragma once

// Which colour formats a device draws into and cannot blend with, a question
// SDL_GPU has no call for.

#include <engine/graph/RenderGraph.hpp>

#include <SDL3/SDL_gpu.h>

#include <vector>

namespace engine::render {

	// Asks the Vulkan driver. Empty on every other backend, and on a Vulkan
	// device that does not hand out its native handles.
	//
	// @param device The initialised device.
	// @return Colour formats whose blending the driver does not support.
	std::vector<graph::ResourceFormat> UnblendableFormats(SDL_GPUDevice *device);
}
