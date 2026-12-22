// The shape types' layout is checked by `static_assert` in the header, so an
// array of them reads straight out of packed bytes. This is that round trip.

#include <engine/core/math/Shapes.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cstring>

TEST_SUITE_ID("engine.core.math.shapes")
TEST_TIER("fast")

namespace math = engine::core::math;
using engine::core::Vector3;

TEST_CASE("packed floats read back as shapes", "[math][shapes]") {
	float words[18];
	for (int i = 0; i < 18; ++i)
		words[i] = float(i);
	math::Triangle triangles[2];
	std::memcpy(triangles, words, sizeof(triangles));
	CHECK(triangles[0].B == Vector3{3, 4, 5});
	CHECK(triangles[1].C == Vector3{15, 16, 17});
	math::Sphere sphere;
	std::memcpy(static_cast<void *>(&sphere), words + 1, sizeof(sphere));
	CHECK(sphere.Centre == Vector3{1, 2, 3});
	CHECK(sphere.Radius == 4.0f);
	math::Plane plane;
	std::memcpy(&plane, words, sizeof(plane));
	CHECK(plane.Normal == Vector3{3, 4, 5});
	CHECK(math::Barycentric{}.A == 1.0f);
}
