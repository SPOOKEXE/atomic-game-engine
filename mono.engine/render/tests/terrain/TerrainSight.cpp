// Which chunks of the ground an eye sees, asked of blocks, against a look at each chunk.

#include "terrain/TerrainSight.hpp"

#include <engine/core/Random.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

using namespace engine;
using namespace engine::render;

TEST_SUITE_ID("engine.render.terrainsight");

TEST_CASE("the ground an eye sees is found from blocks as from every chunk", "[render][terrain]") {
	uint32_t drawn = 0;
	const auto draw = [&](float low, float high) {
		return low + (high - low) * float(core::Random::Bits(drawn++, 0x51647) % 100'000) / 100'000.0f;
	};
	// Three rings of ground round a far-off place, each twice as coarse as the one inside,
	// with hills that reach over several heights.
	const float voxel = 1.0f;
	const std::array<int32_t, 2> middle{31'250, -15'625};
	std::vector<TerrainSight::Place> places;
	for (int level = 0; level < 3; ++level)
		for (int x = -12; x < 12; ++x)
			for (int z = -12; z < 12; ++z) {
				if (level > 0 && x >= -6 && x < 6 && z >= -6 && z < 6) continue;
				const int tall = drawn % 7 == 0 ? 2 : 1;
				for (int y = 0; y < tall; ++y) {
					TerrainSight::Place place;
					place.Key = {
						(middle[0] >> level) + x,
						y - (level == 0 ? 1 : 0),
						(middle[1] >> level) + z,
						uint8_t(level)
					};
					const float side = 32.0f * float(1 << level) * voxel;
					place.Bounds = core::AABB(
						{0.0f, draw(0.0f, side * 0.4f), 0.0f}, {side, draw(side * 0.5f, side), side}
					);
					places.push_back(place);
				}
			}
	// Nearest first, as a set comes.
	const auto far = [&](const TerrainSight::Place &place) {
		const auto corner = scene::TerrainChunkCorner(place.Key, voxel);
		const double x = corner[0] - middle[0] * 32.0, z = corner[2] - middle[1] * 32.0;
		return x * x + z * z;
	};
	std::ranges::stable_sort(places, {}, far);
	TerrainSight sight;
	sight.Hold(places, voxel);

	uint64_t looked = 0, whole = 0, found = 0;
	for (int trial = 0; trial < 400; ++trial) {
		const std::array<double, 3> eye{
			middle[0] * 32.0 + draw(-600.0f, 600.0f),
			draw(-20.0f, 200.0f),
			middle[1] * 32.0 + draw(-600.0f, 600.0f)
		};
		// An eye that sees to a far plane, or a map of the sun without ends.
		const bool sun = trial % 2 == 1;
		const glm::vec3 way(draw(-1.0f, 1.0f), draw(-1.0f, 0.2f), draw(-1.0f, 1.0f));
		const float reach = draw(40.0f, 900.0f);
		const glm::mat4 lens =
			sun ? glm::ortho(-reach, reach, -reach, reach, 1.0f, 500.0f)
				: glm::perspective(glm::radians(draw(20.0f, 90.0f)), 1.6f, 0.1f, draw(200.0f, 4'000.0f));
		const glm::mat4 view = lens * glm::lookAt(glm::vec3(0.0f), way, glm::vec3(0.0f, 1.0f, 0.0f));
		const TerrainSight::Planes planes = TerrainSight::PlanesOf(view, !sun);

		std::vector<uint32_t> expected;
		for (uint32_t index = 0; index < places.size(); ++index) {
			const TerrainSight::Box box = sight.BoxOf(index, eye);
			const bool seen = std::ranges::all_of(planes, [&](const glm::vec4 &plane) {
				// The corner furthest along the plane.
				float most = plane.w;
				for (int axis = 0; axis < 3; ++axis)
					most += std::max(plane[axis] * box[0][axis], plane[axis] * box[1][axis]);
				return most >= 0.0f;
			});
			if (seen) expected.push_back(index);
		}
		std::vector<uint32_t> seen;
		looked += sight.See(planes, eye, seen);
		whole += places.size();
		found += seen.size();
		std::ranges::sort(seen);
		CHECK(std::ranges::adjacent_find(seen) == seen.end());
		// The two sums round apart, so a chunk that only touches a plane may differ.
		std::vector<uint32_t> apart;
		std::ranges::set_symmetric_difference(seen, expected, std::back_inserter(apart));
		for (const uint32_t index : apart) {
			const TerrainSight::Box box = sight.BoxOf(index, eye);
			float edge = 1e30f;
			for (const glm::vec4 &plane : planes) {
				float most = plane.w;
				for (int axis = 0; axis < 3; ++axis)
					most += std::max(plane[axis] * box[0][axis], plane[axis] * box[1][axis]);
				edge = std::min(edge, std::abs(most));
			}
			CHECK(edge < 1e-3f);
		}
	}
	CHECK(found > 50'000);
	CHECK(looked * 3 < whole);
}
