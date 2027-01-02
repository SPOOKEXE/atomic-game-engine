// Where rivers stop being water and become paint: the rule the shaders share, read here as
// C++, at every width a river has and every `Detail` a ground may be set to.

#include "terrain/TerrainRivers.hpp"
#include "water/WaterGpu.hpp"

#include <engine/scene/terrain/RiverNetwork.hpp>
#include <engine/scene/terrain/TerrainSurface.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <glm/common.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include <algorithm>

namespace {
	namespace shader {
		using namespace glm;
#include "../../../resources/shaders/river-switch.glsl"
	}
}

using namespace engine;
using namespace engine::render;

TEST_SUITE_ID("engine.render.riverswitch");

TEST_CASE("a river is paint before it stops being water, at every width and detail", "[render][terrain]") {
	CHECK(shader::RIVER_SWITCH_LAST == RIVER_SWITCH_LAST);
	// How many metres of the way have neither or too little, both whole, a step in one of
	// them, or a bed the ground no longer holds and no paint yet.
	size_t bare = 0, twice = 0, steps = 0, buried = 0, late = 0, places = 0;
	for (const float detail : {1.0f, 1.5f, 3.0f, 6.0f, 16.0f}) {
		const float perMetre = scene::RiverSwitchMetres(detail);
		for (float width = 0.4f; width < 200.0f; width *= 1.13f) {
			glm::vec2 before(0.0f, 1.0f);
			for (float share = 0.0f; share < 1.3f; share += 0.004f) {
				const float away = share * std::min(width * perMetre, RIVER_SWITCH_LAST);
				const glm::vec2 at = shader::RiverSwitch(width, {0.3f * away, -0.6f * away, -away}, perMetre);
				++places;
				bare += 1.0f - (1.0f - at.x) * (1.0f - at.y) < 0.99f ? 1 : 0;
				twice += at.x > 0.999f && at.y > 0.999f ? 1 : 0;
				steps +=
					at.x < before.x || at.y > before.y || at.x - before.x > 0.04f || before.y - at.y > 0.05f
						? 1
						: 0;
				// The widest cell the ground has there. Up to seven eighths of the width it
				// still holds the bed.
				const float cell = away / (float(scene::TERRAIN_CHUNK_CELLS) * detail);
				buried += cell > 0.875f * width && at.x <= 0.0f ? 1 : 0;
				late += away >= OCEAN_REACH_METRES && at.y > 0.0f ? 1 : 0;
				before = at;
			}
			INFO("width " << width << ", detail " << detail);
			// Whole paint and no water left at the end.
			CHECK(before == glm::vec2(1.0f, 0.0f));
		}
	}
	INFO(
		places << " places: " << bare << " bare, " << twice << " twice, " << steps << " steps, " << buried
			   << " buried, " << late << " late"
	);
	CHECK(bare == 0);
	CHECK(twice == 0);
	CHECK(steps == 0);
	CHECK(buried == 0);
	CHECK(late == 0);
	// Ground without painted rivers keeps its water, however far off.
	CHECK(shader::RiverSwitch(3.0f, {4000.0f, 0.0f, 0.0f}, 0.0f) == glm::vec2(0.0f, 1.0f));
}
