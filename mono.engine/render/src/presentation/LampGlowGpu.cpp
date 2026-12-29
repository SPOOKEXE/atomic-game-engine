#include "presentation/LampGlowGpu.hpp"

#include "diagnostics/GpuTransfers.hpp"
#include "resources/GpuHeap.hpp"

#include <cstring>

namespace engine::render {
	bool LampGlowGpu::Upload(
		SDL_GPUDevice *device,
		SDL_GPUCommandBuffer *command,
		const std::shared_ptr<const LampGlow> &glow,
		uint64_t &uploadedBytes
	) {
		if (glow == nullptr || glow == Resident) return true;
		constexpr uint32_t BYTES = uint32_t(LampGlow::COUNT * sizeof(uint32_t));
		if (glow->Light.size() != LampGlow::COUNT) return false;
		if (Buffer == nullptr) {
			SDL_GPUBufferCreateInfo buffer{};
			buffer.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
			buffer.size = BYTES;
			Buffer = gpu::CreateBuffer(device, &buffer);
		}
		if (Transfer == nullptr) {
			SDL_GPUTransferBufferCreateInfo transfer{};
			transfer.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
			transfer.size = BYTES;
			Transfer = gpu::CreateTransferBuffer(device, &transfer);
		}
		if (Buffer == nullptr || Transfer == nullptr) return false;
		// Cycled: two views of one frame each send their own.
		void *mapped = SDL_MapGPUTransferBuffer(device, Transfer, true);
		if (mapped == nullptr) return false;
		std::memcpy(mapped, glow->Light.data(), BYTES);
		SDL_UnmapGPUTransferBuffer(device, Transfer);
		SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);
		if (copy == nullptr) return false;
		const SDL_GPUTransferBufferLocation source{Transfer, 0};
		const SDL_GPUBufferRegion destination{Buffer, 0, BYTES};
		gpu::UploadBuffer(copy, &source, &destination, true, "lamp glow");
		SDL_EndGPUCopyPass(copy);
		Resident = glow;
		uploadedBytes += BYTES;
		return true;
	}

	void LampGlowGpu::Release(SDL_GPUDevice *device) {
		if (Buffer != nullptr) gpu::ReleaseBuffer(device, Buffer);
		if (Transfer != nullptr) gpu::ReleaseTransferBuffer(device, Transfer);
		*this = {};
	}
}
