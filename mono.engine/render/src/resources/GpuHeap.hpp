#pragma once

#include <engine/core/ChannelLayout.hpp>
#include <engine/core/MemoryGraph.hpp>
#include <engine/render/FrameResult.hpp>

#include <SDL3/SDL_gpu.h>

#include <vector>

namespace engine::render::gpu {
	SDL_GPUBuffer *CreateBuffer(SDL_GPUDevice *device, const SDL_GPUBufferCreateInfo *info);
	void ReleaseBuffer(SDL_GPUDevice *device, SDL_GPUBuffer *buffer);

	// Upload buffers of a few megabytes at most wait in a `StagingPool` when released, for the
	// next that asks for about as many bytes, as each new one costs the driver an allocation.
	// So one may be larger than asked for, and holds anything until it is written. Readback
	// buffers are always new.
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
	// Tells the device's pools, of targets and of upload buffers, that a frame begins, and
	// releases what has waited too long. For every batch of commands, presented or not:
	// without it the pools give nothing out again and only fill up.
	void AgeTargets(SDL_GPUDevice *device);
	// Releases everything in the device's pools. Before the device goes.
	void ReleaseParkedTargets(SDL_GPUDevice *device);

	GpuMemoryStatistics MemoryStatistics(SDL_GPUDevice *device);
	// Live bytes per CPU heap tag open at creation, largest first.
	std::vector<GpuMemoryTag> MemoryByTag(SDL_GPUDevice *device);
	// See `render::AddGpuMemory`.
	void AddMemoryRows(SDL_GPUDevice *device, bool precise, std::vector<core::MemoryRow> &rows);
	void ForgetDevice(SDL_GPUDevice *device);
}
