#include "TerrainWoods.hpp"

#include "diagnostics/GpuTransfers.hpp"
#include "resources/GpuHeap.hpp"

#include <engine/core/Log.hpp>
#include <engine/scene/planets/PlanetGround.hpp>

#include <algorithm>
#include <cstring>
#include <utility>

namespace engine::render {
	namespace {
		using scene::FarWoods;

		// `WOOD_GROWS` of `terrain-woods.glsl`.
		constexpr float GROWS = 0.55f;

		SDL_GPUTexture *
		MakePages(SDL_GPUDevice *device, SDL_GPUCommandBuffer *command, const FarWoods &woods) {
			SDL_GPUTextureCreateInfo info{};
			info.type = SDL_GPU_TEXTURETYPE_3D;
			info.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
			info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
			info.width = FarWoods::WARMTHS;
			info.height = FarWoods::DAMPS;
			info.layer_count_or_depth = FarWoods::WATERS * FarWoods::PAGES;
			info.num_levels = 1;
			info.sample_count = SDL_GPU_SAMPLECOUNT_1;
			SDL_GPUTexture *const made = gpu::CreateTexture(device, &info);
			SDL_GPUTransferBufferCreateInfo room{};
			room.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
			room.size = uint32_t(FarWoods::PAGE * FarWoods::PAGES * 4);
			SDL_GPUTransferBuffer *const staging = gpu::CreateTransferBuffer(device, &room);
			void *const mapped = made != nullptr && staging != nullptr
									 ? SDL_MapGPUTransferBuffer(device, staging, false)
									 : nullptr;
			SDL_GPUCopyPass *copy = nullptr;
			if (mapped != nullptr) {
				std::memcpy(mapped, woods.Pages->data(), room.size);
				SDL_UnmapGPUTransferBuffer(device, staging);
				copy = SDL_BeginGPUCopyPass(command);
			}
			if (copy != nullptr) {
				SDL_GPUTextureTransferInfo from{};
				from.transfer_buffer = staging;
				from.pixels_per_row = info.width;
				from.rows_per_layer = info.height;
				SDL_GPUTextureRegion region{};
				region.texture = made;
				region.w = info.width;
				region.h = info.height;
				region.d = info.layer_count_or_depth;
				gpu::UploadTexture(copy, &from, &region, false, room.size, "far woods");
				SDL_EndGPUCopyPass(copy);
			}
			if (staging != nullptr) gpu::ReleaseTransferBuffer(device, staging);
			if (copy != nullptr) return made;
			ENGINE_WARN("terrain: no table of the woods far off: {}", SDL_GetError());
			if (made != nullptr) gpu::ReleaseTexture(device, made);
			return nullptr;
		}
	}

	TerrainWoodsUniforms TerrainWoodsFor(
		const FarWoods *woods,
		const scene::RoundGround *round,
		const scene::PlanetPlace &eye,
		float focalPixels,
		const glm::vec3 &sun
	) {
		TerrainWoodsUniforms out;
		if (woods == nullptr || woods->From <= 0.0f || round == nullptr || round->Bodies().empty())
			return out;
		const float to = std::max(WOODS_CROWNED_TO, woods->From * 2.0f);
		out.Eye = {focalPixels, woods->From, to, WOODS_SHELL};
		out.Shift = {
			float(woods->Shift[0]),
			float(woods->Shift[1]),
			float(woods->Shift[2]),
			round->Nearest(eye).Land->Planet().HasSea ? 1.0f : 0.0f
		};
		out.Table = {
			FarWoods::COLDEST,
			1.0f / (FarWoods::WARMEST - FarWoods::COLDEST),
			1.0f / FarWoods::HIGHEST,
			1.0f / std::max(woods->Stands, 0.01f)
		};
		out.Sun = glm::vec4(sun, 0.0f);
		out.Low = {woods->GrassTo, woods->ShrubsTo, 0.0f, 0.0f};
		return out;
	}

	bool
	TerrainMayHaveCrowns(const TerrainWoodsUniforms &woods, const glm::vec3 &low, const glm::vec3 &high) {
		if (woods.Eye.y <= 0.0f) return false;
		const glm::vec3 nearest = glm::clamp(glm::vec3(0.0f), low, high);
		const glm::vec3 furthest = glm::max(glm::abs(low), glm::abs(high));
		// The shell lies over the box.
		return glm::length(nearest) < woods.Eye.z + woods.Eye.w &&
			   glm::length(furthest) + woods.Eye.w > woods.Eye.y * GROWS;
	}

	SDL_GPUTexture *TerrainWoodPages::Get(
		SDL_GPUDevice *device, SDL_GPUCommandBuffer *command, const FarWoods &woods, uint64_t frame
	) {
		auto held = std::ranges::find(Tables, woods.Signature, &Held::Signature);
		if (held == Tables.end())
			held = Tables.insert(held, {woods.Signature, frame, MakePages(device, command, woods)});
		held->Seen = frame;
		return held->Pages;
	}

	void TerrainWoodPages::Sweep(SDL_GPUDevice *device, uint64_t frame, uint64_t kept) {
		std::erase_if(Tables, [&](Held &held) {
			if (held.Seen + kept >= frame) return false;
			if (held.Pages != nullptr) gpu::ReleaseTexture(device, std::exchange(held.Pages, nullptr));
			return true;
		});
	}

	void TerrainWoodPages::Release(SDL_GPUDevice *device) {
		for (Held &held : Tables)
			if (held.Pages != nullptr) gpu::ReleaseTexture(device, std::exchange(held.Pages, nullptr));
		Tables.clear();
	}
}
