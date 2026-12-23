#pragma once

#include <SDL3/SDL_gpu.h>

namespace engine::render {
	// Which way the depth of a scene runs. `scene-depth.glsl` tells the shaders the same, and the
	// two change together.
	//
	// Every pass that tests, clears or biases the depth of a scene takes it from here. Shadow maps,
	// the rain map and the images an impostor is made of run from 0 at the eye to 1 by themselves
	// and use `OwnDepth`, also where their pipeline starts as a copy of a scene's.
	struct SceneDepth {
		static constexpr SDL_GPUCompareOp NEARER = SDL_GPU_COMPAREOP_LESS;
		static constexpr SDL_GPUCompareOp NEARER_OR_SAME = SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
		static constexpr SDL_GPUCompareOp FARTHER_OR_SAME = SDL_GPU_COMPAREOP_GREATER_OR_EQUAL;
		// What the depth is cleared to: the farthest there is.
		static constexpr float EMPTY = 1.0f;
		// The `Mode` of `hzb-reduce.comp` that keeps the farthest of a scene's depths.
		static constexpr int KEEP_FARTHEST = 0;

		// Pulls a surface that is drawn again over itself a little nearer the eye, because
		// another shader rounds the same vertex otherwise.
		static constexpr void PullNearer(SDL_GPURasterizerState &state) {
			state.enable_depth_bias = true;
			state.depth_bias_constant_factor = -4.0f;
			state.depth_bias_slope_factor = -1.0f;
		}
	};

	// The depth of a picture that is no scene.
	struct OwnDepth {
		static constexpr SDL_GPUCompareOp NEARER = SDL_GPU_COMPAREOP_LESS;
		static constexpr float EMPTY = 1.0f;
	};
}
