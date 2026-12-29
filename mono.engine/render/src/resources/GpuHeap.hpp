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

	// As `CreateTexture` and `ReleaseTexture`, for render targets whose size
	// follows a view: one given up waits in a `TargetPool` for the next that asks
	// for the same shape. What a target taken holds is anything, as with a new one.
	//@{
	SDL_GPUTexture *TakeTarget(SDL_GPUDevice *device, const SDL_GPUTextureCreateInfo *info);
	void ParkTarget(SDL_GPUDevice *device, SDL_GPUTexture *texture);
	//@}
	// Tells the device's pool that a frame begins, and releases what has waited too long.
	// For every batch of commands, presented or not: without it the pool gives nothing out
	// again and only fills up.
	void AgeTargets(SDL_GPUDevice *device);
	// Releases everything in the device's pool. Before the device goes.
	void ReleaseParkedTargets(SDL_GPUDevice *device);

	GpuMemoryStatistics MemoryStatistics(SDL_GPUDevice *device);
	// Live bytes per CPU heap tag open at creation, largest first.
	std::vector<GpuMemoryTag> MemoryByTag(SDL_GPUDevice *device);
	void ForgetDevice(SDL_GPUDevice *device);
}
