// Where the picture that water mirrors holds anything solid, on the device. A mirrored ray over
// open sky asks it instead of marching. See `water-solids.glsl`.

#include "../diagnostics/GpuTransfers.hpp"
#include "../resources/GpuHeap.hpp"
#include "RoundSea.hpp"
#include "WaterGpu.hpp"

#include <engine/core/Profiling.hpp>

#include <glm/vec2.hpp>
#include <glm/vec4.hpp>

namespace engine::render {
	namespace {
		// `SOLID_TILES` of `water-solids.glsl`.
		constexpr glm::uvec2 SOLID_TILES{64, 36};
	}

	uint32_t WaterResources::FindSolids(
		SDL_GPUCommandBuffer *command,
		SDL_GPUTexture *depth,
		SDL_GPUSampler *nearest,
		float farPlane,
		const SeabedRows &bed
	) {
		SolidsKnown = false;
		if (CountSolids == nullptr) return 0;
		ENGINE_PROFILE_CAT("water solids", core::ProfileCategory::Render);
		if (Solids == nullptr) {
			SDL_GPUBufferCreateInfo info{};
			info.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ |
						 SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE |
						 SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
			info.size = uint32_t(sizeof(uint32_t)) * (1 + (SOLID_TILES.x + 1) * (SOLID_TILES.y + 1));
			Solids = gpu::CreateBuffer(Device, &info);
			if (Solids == nullptr) return 0;
		}
		// A pass for each turn, since the second reads what the first wrote.
		for (const bool adds : {false, true}) {
			// An earlier picture of the frame may still be read from the last ones.
			const SDL_GPUStorageBufferReadWriteBinding written{Solids, !adds, 0, 0, 0};
			SDL_GPUComputePass *const pass = SDL_BeginGPUComputePass(command, nullptr, 0, &written, 1);
			if (pass == nullptr) return 0;
			SDL_BindGPUComputePipeline(pass, CountSolids);
			const SDL_GPUTextureSamplerBinding read{depth, nearest};
			SDL_BindGPUComputeSamplers(pass, 0, &read, 1);
			// `ReflectedAlong` takes the same share of the far plane for the sky.
			const struct {
				glm::vec4 Row;
				SeabedRows Bed;
			} step{{farPlane * 0.99f, adds ? 1.0f : 0.0f, 0.0f, 0.0f}, bed};
			SDL_PushGPUComputeUniformData(command, 0, &step, sizeof(step));
			SDL_DispatchGPUCompute(pass, adds ? 1 : SOLID_TILES.y, 1, 1);
			SDL_EndGPUComputePass(pass);
		}
		SolidsKnown = true;
		return 2;
	}
}
