#pragma once

// Rows of plain bytes a pass rebuilds on the CPU and its shaders read back from a
// storage buffer, such as adornments and projected decals.
//
// One `RowStaging` serves any number of `RowBuffer`s: it is cycled on every
// upload, so two views of one frame do not write over each other's copy.

#include "GpuHeap.hpp"
#include "diagnostics/GpuTransfers.hpp"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>

namespace engine::render {

	// A device buffer that grows by doubling and never shrinks.
	struct RowBuffer {
		SDL_GPUBuffer *Buffer = nullptr;
		uint32_t Capacity = 0;

		void Release(SDL_GPUDevice *device) {
			if (Buffer != nullptr) gpu::ReleaseBuffer(device, Buffer);
			*this = {};
		}
	};

	// The upload memory in front of them.
	struct RowStaging {
		SDL_GPUTransferBuffer *Transfer = nullptr;
		uint32_t Capacity = 0;

		void Release(SDL_GPUDevice *device) {
			if (Transfer != nullptr) gpu::ReleaseTransferBuffer(device, Transfer);
			*this = {};
		}

		// Replaces what `into` holds, growing both buffers when they are too small.
		// Opens a copy pass, so no other pass may be open on `command`.
		//
		// @param rows  At least one byte.
		// @param label What the traffic panel calls the copy.
		// @return `false` when the device refused, with `SDL_GetError` set.
		bool Upload(
			SDL_GPUDevice *device,
			SDL_GPUCommandBuffer *command,
			RowBuffer &into,
			std::span<const std::byte> rows,
			std::string_view label
		) {
			constexpr uint32_t SMALLEST = 4096;
			const uint32_t bytes = static_cast<uint32_t>(rows.size());
			const uint32_t room = std::bit_ceil(std::max(bytes, SMALLEST));
			if (into.Capacity < bytes) {
				into.Release(device);
				SDL_GPUBufferCreateInfo info{};
				info.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
				info.size = room;
				into.Buffer = gpu::CreateBuffer(device, &info);
				if (into.Buffer == nullptr) return false;
				into.Capacity = room;
			}
			if (Capacity < bytes) {
				Release(device);
				SDL_GPUTransferBufferCreateInfo info{};
				info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
				info.size = room;
				Transfer = gpu::CreateTransferBuffer(device, &info);
				if (Transfer == nullptr) return false;
				Capacity = room;
			}
			void *const mapped = SDL_MapGPUTransferBuffer(device, Transfer, true);
			if (mapped == nullptr) return false;
			std::memcpy(mapped, rows.data(), bytes);
			SDL_UnmapGPUTransferBuffer(device, Transfer);
			SDL_GPUCopyPass *const copy = SDL_BeginGPUCopyPass(command);
			if (copy == nullptr) return false;
			const SDL_GPUTransferBufferLocation source{Transfer, 0};
			const SDL_GPUBufferRegion destination{into.Buffer, 0, bytes};
			gpu::UploadBuffer(copy, &source, &destination, true, label);
			SDL_EndGPUCopyPass(copy);
			return true;
		}
	};
}
