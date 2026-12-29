#include "resources/DeviceShaders.hpp"

namespace engine::render {
	void AdaptDevice(SDL_PropertiesID) {}

	SDL_GPUShader *CreateDeviceShader(SDL_GPUDevice *device, const SDL_GPUShaderCreateInfo &info) {
		return SDL_CreateGPUShader(device, &info);
	}

	SDL_GPUComputePipeline *
	CreateDeviceCompute(SDL_GPUDevice *device, const SDL_GPUComputePipelineCreateInfo &info) {
		return SDL_CreateGPUComputePipeline(device, &info);
	}
}
