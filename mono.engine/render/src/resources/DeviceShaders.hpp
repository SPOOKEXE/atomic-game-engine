#pragma once

// The device the renderer opens, and the shaders it makes on it.
//
// The engine compiles every shader to SPIR-V and describes it by `ShaderBinary`. A platform whose
// device is another one, or takes another language, says so here and nowhere else.
//
// Private to `render`.
//
// @tier L12 · client

#include <SDL3/SDL_gpu.h>

namespace engine::render {
	// The last word on the properties a device is created with, which describe Vulkan.
	void AdaptDevice(SDL_PropertiesID properties);

	// `SDL_CreateGPUShader` and `SDL_CreateGPUComputePipeline` for words of this engine's. Null
	// with the reason in `SDL_GetError`, as those answer.
	//
	// @threadsafe
	//@{
	SDL_GPUShader *CreateDeviceShader(SDL_GPUDevice *device, const SDL_GPUShaderCreateInfo &info);
	SDL_GPUComputePipeline *
	CreateDeviceCompute(SDL_GPUDevice *device, const SDL_GPUComputePipelineCreateInfo &info);
	//@}
}
