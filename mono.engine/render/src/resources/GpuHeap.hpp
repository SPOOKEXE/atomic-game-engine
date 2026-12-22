#pragma once

#include <engine/core/ChannelLayout.hpp>
#include <engine/render/FrameResult.hpp>

#include <SDL3/SDL_gpu.h>

#include <vector>

namespace engine::render::gpu {
	SDL_GPUBuffer *CreateBuffer(SDL_GPUDevice *device, const SDL_GPUBufferCreateInfo *info);
	void ReleaseBuffer(SDL_GPUDevice *device, SDL_GPUBuffer *buffer);

	SDL_GPUTransferBuffer *
	CreateTransferBuffer(SDL_GPUDevice *device, const SDL_GPUTransferBufferCreateInfo *info);
	void ReleaseTransferBuffer(SDL_GPUDevice *device, SDL_GPUTransferBuffer *buffer);

	SDL_GPUTexture *CreateTexture(SDL_GPUDevice *device, const SDL_GPUTextureCreateInfo *info);
	// A texture whose sampled view spreads its stored components by `layout`. Copies, render
	// targets and storage writes still see the stored components.
	SDL_GPUTexture *CreateTexture(
		SDL_GPUDevice *device, const SDL_GPUTextureCreateInfo *info, const core::ChannelLayout &layout
	);
	void ReleaseTexture(SDL_GPUDevice *device, SDL_GPUTexture *texture);

	GpuMemoryStatistics MemoryStatistics(SDL_GPUDevice *device);
	// Live bytes per CPU heap tag open at creation, largest first.
	std::vector<GpuMemoryTag> MemoryByTag(SDL_GPUDevice *device);
	void ForgetDevice(SDL_GPUDevice *device);
}
