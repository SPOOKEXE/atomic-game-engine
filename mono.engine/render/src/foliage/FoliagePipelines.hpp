#pragma once

// What plants are drawn with, and the making of it, which a player's frames do not wait for.
//
// @tier L12 · client

#include "RendererAccess.hpp"
#include "pipeline/AheadPipelines.hpp"
#include "pipeline/ShaderBuild.hpp"
#include "pipeline/TargetPipelines.hpp"

#include <SDL3/SDL_gpu.h>

namespace engine::render {
	// The light and the thickness of the crowns above a place, see CrownCover.cpp.
	inline constexpr SDL_GPUTextureFormat CROWN_FORMAT = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;

	// Writes the map of crowns into the rows that shaders read.
	inline constexpr ComputeShape CROWN_ROWS_COPY{"crown-rows.comp", 1, 0, 0, 1, 64};

	// Once for every world.
	struct FoliagePipelines {
		TargetPipeline Surface, Shadow, Motion, Picture;
		TargetPipeline ImpostorSurface, ImpostorShadow, ImpostorMotion, ImpostorPicture, ImpostorBake;
		TargetPipeline CrownCover, CrownClosed;
	};

	// The making of them. It stays where it is until they are taken.
	struct FoliageBuild {
		explicit FoliageBuild(const RendererAccess::Impl &state);
		FoliageBuild(const FoliageBuild &) = delete;
		FoliageBuild &operator=(const FoliageBuild &) = delete;

		FoliagePipelines Made;
		ShaderBuild Build;
	};
}
