#pragma once

// What a picture that the renderer drew holds, for a test that looks at it.

#include <engine/assets/Texture.hpp>
#include <engine/core/Name.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/resources/TextureTable.hpp>

#include <SDL3/SDL_gpu.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>

namespace texturepicture {
	// Waits for the GPU. RGBA from the top left, or no pixels when there is no such texture.
	inline engine::assets::TextureData Read(engine::render::Renderer &renderer, engine::core::Name name) {
		engine::assets::TextureData out;
		auto *texture = static_cast<SDL_GPUTexture *>(renderer.TextureHandle(name));
		SDL_GPUDevice *device = static_cast<SDL_GPUDevice *>(renderer.Backend().Device);
		uint32_t width = 0, height = 0;
		if (texture == nullptr || device == nullptr || !renderer.TextureSize(name, width, height) ||
			width == 0)
			return out;
		SDL_GPUTransferBufferCreateInfo info{};
		info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
		info.size = width * height * 4;
		SDL_GPUTransferBuffer *transfer = SDL_CreateGPUTransferBuffer(device, &info);
		SDL_GPUCommandBuffer *command = SDL_AcquireGPUCommandBuffer(device);
		SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);
		SDL_GPUTextureRegion region{};
		region.texture = texture;
		region.w = width;
		region.h = height;
		region.d = 1;
		SDL_GPUTextureTransferInfo destination{};
		destination.transfer_buffer = transfer;
		destination.pixels_per_row = width;
		destination.rows_per_layer = height;
		SDL_DownloadFromGPUTexture(copy, &region, &destination);
		SDL_EndGPUCopyPass(copy);
		SDL_GPUFence *fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
		SDL_WaitForGPUFences(device, true, &fence, 1);
		SDL_ReleaseGPUFence(device, fence);
		const auto format = static_cast<SDL_GPUTextureFormat>(renderer.Backend().ColourFormat);
		const bool bgra = format == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM ||
						  format == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM_SRGB;
		out.Width = width;
		out.Height = height;
		out.Pixels.resize(size_t(width) * height * 4);
		if (const auto *mapped =
				static_cast<const std::byte *>(SDL_MapGPUTransferBuffer(device, transfer, false))) {
			std::memcpy(out.Pixels.data(), mapped, out.Pixels.size());
			SDL_UnmapGPUTransferBuffer(device, transfer);
		}
		SDL_ReleaseGPUTransferBuffer(device, transfer);
		if (bgra)
			for (size_t at = 0; at < out.Pixels.size(); at += 4)
				std::swap(out.Pixels[at], out.Pixels[at + 2]);
		return out;
	}
}
