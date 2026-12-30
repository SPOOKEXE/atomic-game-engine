#pragma once

// What every use of `path-common.glsl` hands the device: the camera's rays, the
// world's light, and the sky image's brightness to aim by. `PathTracer` and
// `RayLighting` are its two users.

#include "RayScene.hpp"
#include "RendererAccess.hpp"
#include "sky/AirModel.hpp"

#include <SDL3/SDL_gpu.h>
#include <glm/vec4.hpp>

#include <bit>
#include <cstdint>

namespace engine::render {
	// `TraceValues` in path-common.glsl.
	struct TraceUniforms {
		glm::vec4 Eye{0.0f}, Right{0.0f}, Up{0.0f}, Forward{0.0f};
		// `ToSun.w` is the tangent of the sun's radius, zero for a point.
		glm::vec4 ToSun{0.0f}, Sun{0.0f}, Ambient{0.0f}, Outdoor{0.0f};
		// Width, height, first sample and seed.
		glm::uvec4 Size{0u};
		// Samples, most bounces, local lights and emitters.
		glm::uvec4 Counts{0u};
		glm::vec4 Values{0.0f};
		// Probes along each way of their grid and tiles in a row, or a last of 0 for a camera.
		glm::uvec4 Probes{0u};
		PlaceRows Place;
	};

	// The size of a buffer of sky shares, which `ray-environment.glsl` lays out.
	inline constexpr uint32_t SKY_SHARES_ACROSS = 64, SKY_SHARES_DOWN = 32;
	inline constexpr uint32_t SKY_SHARE_BYTES =
		(SKY_SHARES_ACROSS * SKY_SHARES_DOWN + SKY_SHARES_DOWN + 1) * 4;

	inline uint64_t MixTrace(uint64_t hash, uint64_t value) {
		hash ^= value + 0x9E3779B97F4A7C15ull + (hash << 6) + (hash >> 2);
		return hash * 0xBF58476D1CE4E5B9ull;
	}
	inline uint64_t MixTrace(uint64_t hash, const glm::vec4 &value) {
		for (int axis = 0; axis < 4; ++axis)
			hash = MixTrace(hash, std::bit_cast<uint32_t>(value[axis]));
		return hash;
	}

	// The camera rays and the light every surface gets. `Eye.w` is one where the rays
	// start at the eye, and zero where they are parallel: `Right` and `Up` then move
	// where one starts and not where it goes. False for a camera without a projection,
	// or a picture past any sensible size.
	bool DescribeTrace(const View &view, uint32_t width, uint32_t height, TraceUniforms &out);

	// Writes the scene's lights and the seed into `uniforms`.
	void CountTraceLights(TraceUniforms &uniforms, const RayScene &scene, uint32_t bounces, uint32_t seed);

	// What a sky or cloud image shows this frame, or 1 for none.
	uint64_t SkySignatureOf(
		const RendererAccess::Impl &state, SDL_GPUCommandBuffer *command, SDL_GPUTexture *environment
	);

	// Measures the sky image's brightness into `shares`, in two dispatches.
	void RecordSkyShares(
		RayTraceState &rays, SDL_GPUCommandBuffer *command, SDL_GPUTexture *sky, SDL_GPUBuffer *shares
	);

	// Builds the pass `RecordSkyShares` runs. False when the device refused.
	bool LoadSkyShares(RendererAccess::Impl &state, RayTraceState &rays);
}
