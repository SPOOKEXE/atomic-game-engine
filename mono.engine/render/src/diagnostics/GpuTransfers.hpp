#pragma once

// Every CPU to GPU copy, GPU to CPU readback and CPU wait on the device in
// this module goes through these, so `core::GpuTraffic` sees each one under
// the label of the system that made it.
//
// Each is the SDL call plus one `GpuTraffic::Record`, which is a relaxed load
// while the GPU Traffic panel is closed. A wait reads the clock only while
// recording, so a closed panel adds no syscall to a fence wait. A frame recorded
// for the `render` hook family adds the bytes to its counts as well.
//
// Texture copies take their byte count from the caller: an SDL region names a
// texture and an extent but not a format, and the caller sized the transfer
// buffer it copies from.
#include "pipeline/RenderCounters.hpp"

#include <engine/core/GpuTraffic.hpp>

#include <SDL3/SDL_gpu.h>

#include <chrono>
#include <cstdint>
#include <string_view>

namespace engine::render::gpu {
	// Reports one copy to the traffic panel and to the frame being recorded.
	inline void RecordCopy(std::string_view label, core::GpuTransfer kind, uint64_t bytes) {
		core::GpuTraffic::Record(label, kind, bytes);
		if (RenderCounts *const counts = detail::ActiveCounts)
			(kind == core::GpuTransfer::Upload ? counts->UploadedBytes : counts->DownloadedBytes) += bytes;
	}

	inline void UploadBuffer(
		SDL_GPUCopyPass *copy,
		const SDL_GPUTransferBufferLocation *source,
		const SDL_GPUBufferRegion *destination,
		bool cycle,
		std::string_view label
	) {
		SDL_UploadToGPUBuffer(copy, source, destination, cycle);
		RecordCopy(label, core::GpuTransfer::Upload, destination->size);
	}

	inline void UploadTexture(
		SDL_GPUCopyPass *copy,
		const SDL_GPUTextureTransferInfo *source,
		const SDL_GPUTextureRegion *destination,
		bool cycle,
		uint64_t bytes,
		std::string_view label
	) {
		SDL_UploadToGPUTexture(copy, source, destination, cycle);
		RecordCopy(label, core::GpuTransfer::Upload, bytes);
	}

	inline void DownloadBuffer(
		SDL_GPUCopyPass *copy,
		const SDL_GPUBufferRegion *source,
		const SDL_GPUTransferBufferLocation *destination,
		std::string_view label
	) {
		SDL_DownloadFromGPUBuffer(copy, source, destination);
		RecordCopy(label, core::GpuTransfer::Download, source->size);
	}

	inline void DownloadTexture(
		SDL_GPUCopyPass *copy,
		const SDL_GPUTextureRegion *source,
		const SDL_GPUTextureTransferInfo *destination,
		uint64_t bytes,
		std::string_view label
	) {
		SDL_DownloadFromGPUTexture(copy, source, destination);
		RecordCopy(label, core::GpuTransfer::Download, bytes);
	}

	// Runs `wait`, a call that blocks the CPU on the device, and records it
	// as a stall with its duration. Returns what `wait` returned.
	template <typename Wait> auto RecordWait(std::string_view label, Wait &&wait) {
		if (!core::GpuTraffic::IsEnabled()) return wait();
		const auto start = std::chrono::steady_clock::now();
		auto result = wait();
		const auto elapsed = std::chrono::steady_clock::now() - start;
		core::GpuTraffic::Record(
			label,
			core::GpuTransfer::Wait,
			static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count())
		);
		return result;
	}

	// `SDL_WaitForGPUFences` as a recorded stall. A fence already seen
	// signalled by `SDL_QueryGPUFence` is a retire rather than a stall, and
	// those call SDL directly so the panel does not count them.
	inline bool WaitForFences(
		SDL_GPUDevice *device, bool waitAll, SDL_GPUFence *const *fences, Uint32 count, std::string_view label
	) {
		return RecordWait(label, [&] { return SDL_WaitForGPUFences(device, waitAll, fences, count); });
	}

	// `SDL_WaitForGPUIdle` as a recorded stall.
	inline bool WaitForIdle(SDL_GPUDevice *device, std::string_view label) {
		return RecordWait(label, [&] { return SDL_WaitForGPUIdle(device); });
	}
}
