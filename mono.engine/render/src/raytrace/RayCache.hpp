#pragma once

// Light kept by place in the world (R08), which lets the paths of `RayLighting` end early.
//
// Most of what a path costs is spent past the second surface it meets, on light too spread out
// to show where it came from. So a view keeps the light that falls on small cubes of space, as
// `ray-cache.glsl` lays them out. Each frame a fixed number of paths adds to it, whatever the
// picture's size, and the picture's own paths end at the first cube that is known. Light in it
// comes off any number of surfaces, since its paths end in it too.
//
// The place and not the pixel is what is known, so a camera that turns or cuts finds the light
// of the room ready. The reference picture never looks at it: `path-trace.comp` has no code to.
//
// @tier L12 · client

#include "RayScene.hpp"
#include "RendererAccess.hpp"

#include <SDL3/SDL_gpu.h>
#include <glm/vec2.hpp>

#include <array>
#include <cstdint>

namespace engine::render {
	// `CACHE_CELLS` cells of ten words. It never grows: with no room left, paths go on as they
	// would without it.
	inline constexpr uint32_t RAY_CACHE_CELLS = 262'144;
	inline constexpr uint32_t RAY_CACHE_BYTES = RAY_CACHE_CELLS * 10 * 4;
	// Paths a frame that look for light to keep, across and down the picture.
	inline constexpr uint32_t RAY_CACHE_ACROSS = 192, RAY_CACHE_DOWN = 192;

	struct TraceUniforms;

	// What one view keeps.
	struct RayCache {
		SDL_GPUBuffer *Cells = nullptr;
		uint32_t Bytes = 0;
		// The rays' scene its light is of, whose change empties it.
		uint64_t Scene = 0;
		// The lights as they were when they last changed by enough to see, and how many frames
		// more its averages are kept short for it.
		std::array<float, 4> Lights{};
		uint64_t LightChanges = 0;
		uint32_t Restless = 0;
		// Frames more they are kept shorter still, after a change of lights that had been at rest.
		uint32_t Fresh = 0;
		// Frames more its paths are followed whole, since those that end at other cells would bring
		// the old light back. An empty table has none, and fills faster without.
		uint32_t Whole = 0;
	};

	// The picture whose surfaces most of the paths start at.
	struct RayCacheFill {
		uint32_t Width = 0, Height = 0;
		// Where the sky begins, along the camera's axis.
		float Far = 0.0f;
		glm::vec2 Jitter{0.0f};
	};

	// Whether `PrepareRayCache` answers without a long wait. If not, its slow program is on its way.
	bool RayCacheReady(RendererAccess::Impl &state);

	// Brings every cell up to what the last frame's paths found. Afterwards `Cells` is what the
	// programs of `RayLighting` bind: the whole table, or for a view that keeps no light just
	// enough to bind.
	//
	// @param trace What the view's rays get this frame.
	// @return False when the device refused a program or the memory.
	bool PrepareRayCache(
		RendererAccess::Impl &state,
		const RayScene &scene,
		SDL_GPUCommandBuffer *command,
		const TraceUniforms &trace,
		RayCache &cache,
		bool keeps,
		uint32_t &dispatches
	);

	// Sends this frame's paths, in the pass of the view's own rays: neither waits for the other,
	// and what these find is there for the next frame.
	//
	// @param pass Has `Cells` to write, and the samplers and buffers of `ray-lighting.glsl` bound.
	void FillRayCache(
		RayTraceState &rays,
		SDL_GPUCommandBuffer *command,
		SDL_GPUComputePass *pass,
		const RayCacheFill &fill,
		TraceUniforms trace,
		const RayCache &cache,
		uint32_t &dispatches
	);

	void ReleaseRayCache(SDL_GPUDevice *device, RayCache &cache);
}
