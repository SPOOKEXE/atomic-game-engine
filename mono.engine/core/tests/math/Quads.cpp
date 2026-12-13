// A quad's two halves agree on its coordinates, and its closest point, normal
// and area cover both.

#include <engine/core/math/Quads.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.core.math.quads")
TEST_DEPENDS("engine.core.math.triangles")
TEST_TIER("fast")

namespace math = engine::core::math;
namespace quads = engine::core::math::quads;
using Catch::Approx;
using engine::core::Vector3;

TEST_CASE("a quad evaluates and finds its closest point", "[math][quads]") {
	const math::Quad quad{{0, 0, 0}, {2, 0, 0}, {2, 4, 0}, {0, 4, 0}};
	CHECK(quads::Evaluate(quad, 1, 0) == quad.B);
	CHECK(quads::Evaluate(quad, 1, 1) == quad.C);
	CHECK(quads::Evaluate(quad, 0, 1) == quad.D);
	for (const Vector3 &p :
		 {Vector3{1.5f, 0.5f, 3}, Vector3{0.5f, 3, -2}, Vector3{9, 9, 1}, Vector3{-1, 2, 0}}) {
		const quads::Nearest found = quads::Closest(p, quad);
		CHECK((quads::Evaluate(quad, found.U, found.V) - found.Position).Magnitude() < 1e-5f);
	}
	CHECK(quads::Closest({1.5f, 0.5f, 3}, quad).Position == Vector3{1.5f, 0.5f, 0});
	CHECK(quads::Closest({9, 9, 1}, quad).Position == quad.C);
	CHECK(quads::Normal(quad) == Vector3{0, 0, 1});
	CHECK(quads::Area(quad) == Approx(8.0f));
}
