#pragma once

// The water bodies that rays meet: lakes, ponds and the open sea, as `path-water.glsl`
// reads them.
//
// Water has no triangles in a `RayScene`. A ray asks each of these few bodies where it goes in
// and out, and `Follow` keeps the body in its pile of clear things like any glass. The rows are
// those the rasteriser draws the water from, so both show the same waves and colours.
//
// Rivers and simulated cells are not among them: their surface is no plane.
//
// @tier L12 · client

#include "RenderTypes.hpp"
#include "water/WaterGpu.hpp"

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <array>
#include <cstdint>

namespace engine::render {
	struct View;

	// Bodies one picture's rays meet, `MOST_WATERS` in path-water.glsl.
	inline constexpr size_t MOST_RAY_WATERS = 6;

	// One body, `HeldWater` in path-water.glsl.
	struct RayWater {
		// The middle of the surface at rest, and metres to the bed. The sea has none.
		glm::vec4 Place{0.0f};
		// Its X axis over X and Z, then its Z axis.
		glm::vec4 Axes{1.0f, 0.0f, 0.0f, 1.0f};
		// Half its size over those, metres its waves fade over near its edge, and its `WaterKind`.
		glm::vec4 Extent{0.0f};
		// Nepers a metre of red, green and blue, and those of light scattered back.
		glm::vec4 Lost{0.0f};
		// The colour of that light, and how many waves it has.
		glm::vec4 Colour{0.0f};
		// The wind over X and Z, how strong its ripples are, and its roughness.
		glm::vec4 Wind{0.0f};
		// The current over X and Z.
		glm::vec4 Flow{0.0f};
	};

	// `Waters` in path-water.glsl.
	struct RayWaters {
		// How many there are.
		glm::uvec4 Counts{0u};
		// The water clock, and rain over 10 mm/h.
		glm::vec4 Clock{0.0f};
		std::array<RayWater, MOST_RAY_WATERS> Bodies{};
		std::array<WaterWaveRow, MOST_RAY_WATERS * scene::MAX_WATER_WAVES> Waves{};
	};
	// SDL hands a program no more than this of one uniform block on some devices.
	static_assert(sizeof(RayWaters) <= 4096);

	// The bodies of `set` that rays round `eye` are the most likely to meet: those that look
	// largest from there.
	RayWaters PackRayWaters(const WaterSet &set, const glm::vec3 &eye);

	// The same for the world a view shows, none where it has no water.
	RayWaters RayWatersOf(const RendererAccess::Impl &state, const View &view);

	// Whether rays meet every body of water in a view's world, or it has none. They go by rivers.
	bool RaysMeetAllWater(const RendererAccess::Impl &state, const View &view);

	// The level bodies of `set`, or none without it, in which the grains of a surface do not flash
	// for an eye at `eye`. The sea is not among them, see `SeaHeight`.
	QuietWater QuietWaterOf(const WaterSet *set, const glm::vec3 &eye);

	// The same number for water that differs only by how far its waves, its ripples and the wind
	// have moved on. A picture that builds up over frames shows it as it was when it began.
	uint64_t StillWaterKey(const RayWaters &waters);

	// The uniform block `path-water.glsl` reads them from, in every program that follows paths.
	inline constexpr uint32_t RAY_WATER_BLOCK = 2;
}
