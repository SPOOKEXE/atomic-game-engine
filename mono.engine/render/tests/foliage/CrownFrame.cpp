// Where the map of the crowns lies while an eye goes over flat and round ground.

#include "foliage/CrownFrame.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>

#include <array>
#include <cmath>

using namespace engine;
using namespace engine::render;

TEST_SUITE_ID("engine.render.crown-frame")

namespace {
	core::Vector3 Of(const glm::dvec3 &at) {
		return {float(at.x), float(at.y), float(at.z)};
	}

	// A body whose ground touches the world's zero where `up` is the way up.
	scene::PlanetSet::Body Ball(const glm::dvec3 &up, double radius) {
		const glm::dvec3 middle = up * -radius;
		return {{middle.x, middle.y, middle.z}, {.Radius = float(radius)}};
	}
}

TEST_CASE("the map of crowns lies along X and Z in a flat world", "[render][foliage]") {
	const core::Vector3 eye{1'234.5f, 17.0f, -87.0f};
	const CrownStand stand = CrownStandOf(nullptr, eye, {});
	const CrownFrame frame = CrownFrameOf(stand, eye);
	CHECK(frame.Window == glm::vec4(1'248.0f - 256.0f, -96.0f - 256.0f, 1.0f / 512.0f, 17.0f));
	CHECK(frame.Origin == glm::vec4(0.0f));
	CHECK(CrownPlace(frame, {3.0f, 4.0f, 5.0f}) == glm::vec3(3.0f, 4.0f, 5.0f));
	CHECK(CrownStandOf(nullptr, eye + core::Vector3{10.0f, 50.0f, 6.0f}, stand) == stand);
	CHECK(CrownStandOf(nullptr, eye + core::Vector3{20.0f, 0.0f, 0.0f}, stand) != stand);
}

TEST_CASE("the map of crowns goes over a round body by whole steps", "[render][foliage][planet]") {
	const std::array ups{
		glm::dvec3(0, 1, 0),
		glm::dvec3(0, -1, 0),
		glm::dvec3(1, 0, 0),
		glm::normalize(glm::dvec3(-0.74, 0.54, 0.4))
	};
	for (const double radius : {1'000'000.0, 10'000.0, 300.0})
		for (const glm::dvec3 &top : ups) {
			INFO("radius " << radius << ", up " << top.x << " " << top.y << " " << top.z);
			const scene::PlanetSet::Body body = Ball(top, radius);
			const glm::dvec3 middle(body.Middle[0], body.Middle[1], body.Middle[2]);
			glm::dvec3 up = top;
			glm::dvec3 ahead = glm::normalize(glm::cross(top, glm::dvec3(0.31, 0.2, 0.93)));
			CrownStand stand = CrownStandOf(&body, Of(middle + up * (radius + 2.0)), {});
			CHECK(glm::dot(stand.Up, up) == Catch::Approx(1.0));
			CHECK(std::abs(glm::dot(stand.Up, stand.Across)) < 1e-9);
			int moves = 0;
			double most = 0.0, apart = 0.0, high = 0.0;
			glm::dvec3 set = up;
			for (int stride = 0; stride < 1'500; ++stride) {
				// 1.3 m over the ground, in a wide bend, now higher and now lower.
				const double angle = 1.3 / radius;
				const glm::dvec3 next = up * std::cos(angle) + ahead * std::sin(angle);
				ahead = glm::normalize(ahead - next * glm::dot(ahead, next));
				ahead = glm::angleAxis(0.004, next) * ahead;
				up = glm::normalize(next);
				const double over = 3.0 + 2.0 * std::sin(stride * 0.05);
				const core::Vector3 eye = Of(middle + up * (radius + over));
				const CrownStand now = CrownStandOf(&body, eye, stand);
				const CrownFrame frame = CrownFrameOf(now, eye);
				if (now != stand) {
					++moves;
					// The eye went on by a step at least, and what stands near it falls on the same
					// places of the texels.
					CHECK(glm::length(up - set) * radius > CROWN_STEP * 0.95);
					const CrownFrame before = CrownFrameOf(stand, eye);
					for (const glm::dvec2 aside : {glm::dvec2(0, 0), {20, 5}, {-15, 18}}) {
						const glm::dvec3 way =
							glm::normalize(up + (ahead * aside.x + glm::cross(ahead, up) * aside.y) / radius);
						const glm::vec3 tree(middle + way * (radius + 9.0));
						const glm::vec3 shift = CrownPlace(frame, tree) - CrownPlace(before, tree);
						for (const float gone : {shift.x, shift.z})
							apart = std::max(
								apart, double(std::abs(gone - std::round(gone / CROWN_STEP) * CROWN_STEP))
							);
						high = std::max(high, std::abs(CrownPlace(frame, tree).y - 9.0));
					}
					set = now.Up;
					stand = now;
				}
				const glm::vec3 at = CrownPlace(frame, glm::vec3(eye.X, eye.Y, eye.Z));
				most = std::max({most, double(std::abs(at.x)), double(std::abs(at.z))});
				high = std::max(high, double(std::abs(at.y - frame.Window.w)));
			}
			INFO(moves << " moves, eye " << most << " off, texels " << apart << " off, heights " << high);
			CHECK(moves > 20);
			CHECK(most < CROWN_STEP * 1.05);
			// A bend of the ground of some hundred metres takes the texels along with it.
			if (radius >= 10'000.0) CHECK(apart < (radius > 100'000.0 ? 0.15 : 0.3));
			CHECK(high < 0.15);

			// The world's zero goes on: the same ground lies in the same place of the map.
			const core::Vector3 eye = Of(middle + up * (radius + 2.0));
			scene::PlanetSet::Body moved = body;
			for (int axis = 0; axis < 3; ++axis)
				moved.Middle[size_t(axis)] += 512.0;
			const CrownStand after = CrownStandOf(&moved, eye + core::Vector3{512, 512, 512}, stand);
			CHECK(after.Up == stand.Up);
			CHECK(after.Across == stand.Across);
			CHECK(after != stand);

			// The other side of the body begins a map of its own, and lies outside of this one or far
			// below it.
			const core::Vector3 other = Of(middle - up * (radius + 2.0));
			CHECK(glm::dot(CrownStandOf(&body, other, stand).Up, up) < -0.99);
		}
}
