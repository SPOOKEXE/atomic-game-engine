#include "resources/RowStream.hpp"

#include "diagnostics/GpuTransfers.hpp"
#include "diagnostics/SubmissionTimings.hpp"
#include "resources/GpuHeap.hpp"

#include <engine/core/Log.hpp>

#include <algorithm>
#include <cstring>
#include <utility>

namespace engine::render {
	void RowStream::Release() {
		if (Buffer != nullptr) gpu::ReleaseBuffer(Device, std::exchange(Buffer, nullptr));
		if (Transfer != nullptr) gpu::ReleaseTransferBuffer(Device, std::exchange(Transfer, nullptr));
		Capacity = 0;
	}

	bool RowStream::Reserve(SDL_GPUDevice *device, uint32_t rows) {
		if (rows <= Capacity) return true;
		const uint32_t held = Capacity;
		Release();
		Device = device;
		Capacity = std::max(rows, held * 2);
		SDL_GPUBufferCreateInfo buffer{};
		buffer.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
		buffer.size = Capacity * uint32_t(sizeof(uint32_t));
		Buffer = gpu::CreateBuffer(Device, &buffer);
		SDL_GPUTransferBufferCreateInfo transfer{};
		transfer.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
		transfer.size = buffer.size;
		Transfer = gpu::CreateTransferBuffer(Device, &transfer);
		if (Buffer != nullptr && Transfer != nullptr) return true;
		ENGINE_ERROR("row stream: a buffer of {} rows: {}", Capacity, SDL_GetError());
		Release();
		return false;
	}

	bool RowStream::Fill(SDL_GPUDevice *device, std::span<const uint32_t> rows) {
		if (rows.empty() || !Reserve(device, uint32_t(rows.size()))) return false;
		void *const mapped = SDL_MapGPUTransferBuffer(Device, Transfer, true);
		if (mapped == nullptr) return false;
		std::memcpy(mapped, rows.data(), rows.size_bytes());
		SDL_UnmapGPUTransferBuffer(Device, Transfer);
		return true;
	}

	bool RowStream::Copy(SDL_GPUCommandBuffer *command, std::span<const uint32_t> rows) {
		SDL_GPUCopyPass *const copy = SDL_BeginGPUCopyPass(command);
		if (copy == nullptr) return false;
		const SDL_GPUTransferBufferLocation from{Transfer, 0};
		const SDL_GPUBufferRegion to{Buffer, 0, uint32_t(rows.size_bytes())};
		gpu::UploadBuffer(copy, &from, &to, true, "row stream");
		SDL_EndGPUCopyPass(copy);
		return true;
	}

	SDL_GPUBuffer *RowStream::Send(SDL_GPUDevice *device, std::span<const uint32_t> rows) {
		if (!Fill(device, rows)) return nullptr;
		SDL_GPUCommandBuffer *const command = SDL_AcquireGPUCommandBuffer(Device);
		if (command == nullptr) return nullptr;
		SubmissionRange timing(Device, command, "gpu row upload");
		const bool copied = Copy(command, rows);
		timing.End();
		return SDL_SubmitGPUCommandBuffer(command) && copied ? Buffer : nullptr;
	}

	SDL_GPUBuffer *
	RowStream::Send(SDL_GPUDevice *device, SDL_GPUCommandBuffer *command, std::span<const uint32_t> rows) {
		return Fill(device, rows) && Copy(command, rows) ? Buffer : nullptr;
	}
}
