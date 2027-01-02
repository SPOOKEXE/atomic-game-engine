#include "RayCache.hpp"

#include "RendererState.hpp"
#include "TraceInputs.hpp"
#include "resources/GpuHeap.hpp"

#include <engine/core/Profiling.hpp>

#include <glm/geometric.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <cmath>

namespace engine::render {
	namespace {
		// The most paths an average counts as, and the frames a cell that nothing comes by keeps
		// its place.
		constexpr uint32_t SETTLED_PATHS = 32, LONGEST_REST = 60;
		// The same while the lights change, and for how long after. A cell of a large room gets one
		// path in a few frames: with fewer than this its light is a blotch for as long as one lamp
		// moves, and below `CACHE_ENOUGH` of `path-common.glsl` nobody may use it at all.
		constexpr uint32_t RESTLESS_PATHS = 12, RESTLESS_FRAMES = 16;
		// Paths in one frame that say enough without the ones before, while the lights change.
		constexpr uint32_t ENOUGH_AT_ONCE = 4;
		// The most paths an average counts as right after still lights changed or the table was
		// emptied, so that what was found first does not hold the rest back.
		constexpr uint32_t FRESH_PATHS = 2, FRESH_FRAMES = 16;
		// A sun that creeps over the sky changes nothing one would see from frame to frame.
		constexpr float SEEN_CHANGE = 0.03f;
		constexpr uint32_t SETTLE_GROUP = 64, FILL_GROUP = 8;

		struct SettleUniforms {
			glm::uvec4 Limits{0u};
		};
		struct FillUniforms {
			glm::vec4 Scene{0.0f}, Jitter{0.0f};
		};

		// Whether the lights are not what they were, after which they are what counts.
		bool LightsChanged(const RayScene &scene, const TraceUniforms &trace, RayCache &cache) {
			const auto bright = [](const glm::vec4 &colour) { return colour.r + colour.g + colour.b; };
			const float sun = bright(trace.Sun * trace.Place.SunHere());
			const std::array now{
				sun * trace.ToSun.y,
				sun * (trace.ToSun.x + trace.ToSun.z),
				bright(trace.Ambient) + bright(trace.Outdoor),
				scene.EmitterPower
			};
			bool changed = cache.LightChanges != scene.LightChanges;
			for (size_t light = 0; light < now.size(); ++light)
				changed |= std::abs(now[light] - cache.Lights[light]) >
						   SEEN_CHANGE * std::max(std::abs(now[light]), std::abs(cache.Lights[light]));
			if (!changed) return false;
			cache.Lights = now;
			cache.LightChanges = scene.LightChanges;
			return true;
		}

		// Averages what the last frame's paths brought, or empties the table.
		bool Settle(
			const RayTraceState &rays,
			SDL_GPUCommandBuffer *command,
			const RayCache &cache,
			bool empties,
			uint32_t &dispatches
		) {
			SDL_GPUStorageBufferReadWriteBinding cells{};
			cells.buffer = cache.Cells;
			SDL_GPUComputePass *const pass = SDL_BeginGPUComputePass(command, nullptr, 0, &cells, 1);
			if (pass == nullptr) return false;
			const uint32_t paths = cache.Fresh > 0		? FRESH_PATHS
								   : cache.Restless > 0 ? RESTLESS_PATHS
														: SETTLED_PATHS;
			const SettleUniforms uniforms{
				{empties ? 1u : 0u, paths, LONGEST_REST, cache.Restless > 0 ? ENOUGH_AT_ONCE : 0u}
			};
			SDL_BindGPUComputePipeline(pass, rays.CacheSettlePipeline);
			SDL_PushGPUComputeUniformData(command, 0, &uniforms, sizeof(uniforms));
			SDL_DispatchGPUCompute(pass, RAY_CACHE_CELLS / SETTLE_GROUP, 1, 1);
			SDL_EndGPUComputePass(pass);
			++dispatches;
			return true;
		}

		// Holds a table of `bytes`, and forgets what one of another size had.
		bool Hold(RendererAccess::Impl &state, RayCache &cache, uint32_t bytes) {
			if (cache.Cells != nullptr && cache.Bytes == bytes) return true;
			ReleaseRayCache(state.Device, cache);
			SDL_GPUBufferCreateInfo info{};
			info.size = bytes;
			info.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
			cache.Cells = gpu::CreateBuffer(state.Device, &info);
			cache.Bytes = cache.Cells != nullptr ? bytes : 0;
			return cache.Cells != nullptr;
		}
	}

	bool RayCacheReady(RendererAccess::Impl &state) {
		return RaysOf(state).CacheFillPipeline != nullptr ||
			   state.ComputeReady({"ray-cache-fill.comp", 7, 8, 0, 1, FILL_GROUP, FILL_GROUP, 4});
	}

	bool PrepareRayCache(
		RendererAccess::Impl &state,
		const RayScene &scene,
		SDL_GPUCommandBuffer *command,
		const TraceUniforms &trace,
		RayCache &cache,
		bool keeps,
		uint32_t &dispatches
	) {
		constexpr uint32_t LEAST_TO_BIND = 256;
		if (!Hold(state, cache, keeps ? RAY_CACHE_BYTES : LEAST_TO_BIND)) return false;
		if (!keeps) return true;
		ENGINE_PROFILE_CAT("ray light cache", core::ProfileCategory::Render);
		RayTraceState &rays = RaysOf(state);
		if (rays.CacheFillPipeline == nullptr)
			rays.CacheFillPipeline =
				state.LoadComputePipeline("ray-cache-fill.comp", 7, 8, 0, 1, FILL_GROUP, FILL_GROUP, 4);
		if (rays.CacheSettlePipeline == nullptr)
			rays.CacheSettlePipeline =
				state.LoadComputePipeline("ray-cache-settle.comp", 0, 0, 0, 1, SETTLE_GROUP, 1, 1);
		if (rays.CacheFillPipeline == nullptr || rays.CacheSettlePipeline == nullptr) return false;
		const bool empties = cache.Scene != scene.Serial;
		cache.Scene = scene.Serial;
		cache.Whole = cache.Whole > 0 ? cache.Whole - 1 : 0;
		cache.Fresh = cache.Fresh > 0 ? cache.Fresh - 1 : 0;
		if (LightsChanged(scene, trace, cache) || empties) {
			if (cache.Restless == 0 || empties) cache.Fresh = FRESH_FRAMES;
			// Not again and again for a lamp that keeps moving: whole paths end at the bounce
			// limit, and the light past it would be missing for as long.
			if (cache.Restless == 0 && !empties) cache.Whole = RESTLESS_FRAMES;
			cache.Restless = RESTLESS_FRAMES;
		} else if (cache.Restless > 0)
			--cache.Restless;
		return Settle(rays, command, cache, empties, dispatches);
	}

	void FillRayCache(
		RayTraceState &rays,
		SDL_GPUCommandBuffer *command,
		SDL_GPUComputePass *pass,
		const RayCacheFill &fill,
		TraceUniforms trace,
		const RayCache &cache,
		uint32_t &dispatches
	) {
		SDL_BindGPUComputePipeline(pass, rays.CacheFillPipeline);
		const FillUniforms uniforms{
			{float(fill.Width),
			 float(fill.Height),
			 fill.Far,
			 2.0f * glm::length(glm::vec3(trace.Up)) / float(fill.Height)},
			{fill.Jitter, cache.Whole > 0 ? 1.0f : 0.0f, 0.0f}
		};
		trace.Size.x = RAY_CACHE_ACROSS;
		trace.Size.y = RAY_CACHE_DOWN;
		trace.Counts.x = 1;
		SDL_PushGPUComputeUniformData(command, 0, &trace, sizeof(trace));
		SDL_PushGPUComputeUniformData(command, 1, &uniforms, sizeof(uniforms));
		SDL_DispatchGPUCompute(pass, RAY_CACHE_ACROSS / FILL_GROUP, RAY_CACHE_DOWN / FILL_GROUP, 1);
		++dispatches;
	}

	void ReleaseRayCache(SDL_GPUDevice *device, RayCache &cache) {
		if (cache.Cells != nullptr) gpu::ReleaseBuffer(device, cache.Cells);
		cache = {};
	}
}
