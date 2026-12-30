#pragma once

// Which layers cover a place of a round body, worked out for the corners rays meet.
//
// The drawn ground asks `terrain-weights.glsl` at each pixel. A ray that did would make every
// path traced program several times as long, also in worlds without ground. So the pieces rays meet
// have the answer at their corners, and a ray only adds colours up.

#include <engine/core/types/Vector3.hpp>
#include <engine/scene/terrain/RoundGround.hpp>

#include <glm/vec2.hpp>

#include <array>
#include <cstdint>
#include <span>

namespace engine::render {
	struct TerrainRuleRow;

	struct RoundCover {
		// The three that cover most, the largest first. Their shares add up to one.
		std::array<uint8_t, 3> Ids{};
		std::array<float, 3> Shares{1.0f, 0.0f, 0.0f};
		// The largest layer that starts at a distance, and how much it covers once it shows.
		uint8_t FarId = 0;
		float FarShare = 0.0f;
		// How light and how cold its patches are, 0 to 1.
		float Patches = 0.5f, Wide = 0.5f;
	};

	// As `TerrainWeightsWide` of `terrain-weights.glsl` says it of a place no road, river or tree is
	// at.
	//
	// @param rows    Those of `TerrainRulesFor`, as many as there are layers.
	// @param place   From the world's zero, in metres.
	// @param normal  Of length one.
	// @param width   Metres to the next place that is asked for. Bumps it cannot show are left out.
	// @param painted The layer somebody painted there, or anything past the last one.
	// @threadsafe
	RoundCover RoundCoverAt(
		std::span<const TerrainRuleRow> rows,
		const scene::RoundGround &round,
		const scene::PlanetPlace &place,
		const core::Vector3 &normal,
		float width,
		uint32_t painted
	);

	// As `ray-ground.glsl` has it in the texture coordinate of a corner: whole numbers under 2^24,
	// which a float holds. Shares are a 63rd off at most.
	glm::vec2 PackRoundCover(const RoundCover &cover);
}
