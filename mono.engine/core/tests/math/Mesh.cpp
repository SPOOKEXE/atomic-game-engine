// Geometry nodes: each operation's vertex and triangle counts, that its faces
// point outward, that welding and mirroring join what they should, and that
// scattering is spread by area and repeatable.

#include <engine/core/math/Mesh.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <vector>

TEST_SUITE_ID("engine.core.math.mesh")
TEST_DEPENDS("engine.core.math.triangletree")
TEST_TIER("fast")

namespace ops = engine::core::math::mesh;
using Catch::Approx;
using engine::core::Vector3;

namespace {
	// The signed volume: positive when every face points outward.
	float Volume(const ops::Mesh &mesh) {
		float v = 0.0f;
		for (size_t t = 0; t + 2 < mesh.Indices.size(); t += 3) {
			const Vector3 &a = mesh.Positions[mesh.Indices[t]], &b = mesh.Positions[mesh.Indices[t + 1]],
						  &c = mesh.Positions[mesh.Indices[t + 2]];
			v += a.Dot(b.Cross(c)) / 6.0f;
		}
		return v;
	}

	std::vector<Vector3> Circle(int n, float radius, float y) {
		std::vector<Vector3> out;
		for (int i = 0; i < n; ++i) {
			const float a = 2.0f * 3.14159265f * float(i) / float(n);
			out.emplace_back(radius * std::cos(a), y, -radius * std::sin(a));
		}
		return out;
	}
}

TEST_CASE("a tube and a lathe build rings and bands", "[math][mesh]") {
	const std::vector<Vector3> path{{0, 0, 0}, {0, 1, 0}, {0, 2, 0}};
	const ops::Mesh tube = ops::Tube(path, 0.5f, 8, false);
	CHECK(tube.Positions.size() == 24);
	CHECK(tube.Indices.size() == 2 * 8 * 6);
	CHECK(engine::core::math::Validate(tube.View()) == engine::core::math::MeshFault::None);
	CHECK(
		std::sqrt(tube.Positions[3].X * tube.Positions[3].X + tube.Positions[3].Z * tube.Positions[3].Z) ==
		Approx(0.5f)
	);
	const ops::Mesh lathe = ops::Lathe(std::vector<Vector3>{{1, 0, 0}, {1, 1, 0}}, 12);
	CHECK(lathe.Positions.size() == 24);
	CHECK(engine::core::math::Validate(lathe.View()) == engine::core::math::MeshFault::None);
}

TEST_CASE("caps close a lathed cylinder into an outward-facing solid", "[math][mesh]") {
	const ops::Mesh side = ops::Lathe(std::vector<Vector3>{{1, 0, 0}, {1, 1, 0}}, 32);
	std::vector<Vector3> bottom = Circle(32, 1, 0), top = Circle(32, 1, 1);
	std::reverse(bottom.begin(), bottom.end());
	const ops::Mesh solid =
		ops::Weld(ops::Merge(ops::Merge(side, ops::Cap(top, 0)), ops::Cap(bottom, 0)), 1e-4f);
	// pi * r^2 * h, less a little for the 32-gon.
	CHECK(std::abs(Volume(solid)) == Approx(3.14159f).epsilon(0.02));
	CHECK(Volume(solid) > 0.0f);
}

TEST_CASE("stitch resamples, subdivide quadruples, mirror welds the seam", "[math][mesh]") {
	const ops::Mesh band = ops::Stitch(Circle(6, 1, 0), Circle(9, 1, 1));
	CHECK(band.Positions.size() == 18);
	const ops::Mesh quad{{{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}}, {0, 1, 2, 0, 2, 3}};
	const ops::Mesh finer = ops::Subdivide(quad);
	CHECK(finer.Indices.size() == 24);
	CHECK(finer.Positions.size() == 9);
	const ops::Mesh half{{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}}, {0, 1, 2}};
	const ops::Mesh whole = ops::Mirror(half, 0);
	CHECK(whole.Positions.size() == 4);
	CHECK(whole.Indices.size() == 6);
}

TEST_CASE("scattered points follow area and repeat for a seed", "[math][mesh]") {
	// A big triangle and a small one, nine times the area apart.
	const ops::Mesh mesh{
		{{0, 0, 0}, {3, 0, 0}, {0, 3, 0}, {10, 0, 0}, {11, 0, 0}, {10, 1, 0}}, {0, 1, 2, 3, 4, 5}
	};
	const auto points = ops::Scatter(mesh, 1000, 7);
	REQUIRE(points.size() == 1000);
	size_t big = 0;
	for (const auto &p : points) {
		big += p.Triangle == 0 ? 1 : 0;
		CHECK(p.Weights.A + p.Weights.B + p.Weights.C == Approx(1));
		CHECK(p.Weights.A >= 0.0f);
	}
	CHECK(big > 850);
	CHECK(big < 950);
	const auto again = ops::Scatter(mesh, 1000, 7);
	CHECK(again[500].Triangle == points[500].Triangle);
	CHECK(again[500].Weights.B == points[500].Weights.B);
}

TEST_CASE("normal sums weigh faces by area and gather at a weld", "[math][mesh]") {
	const std::vector<Vector3> positions{{0, 0, 0}, {2, 0, 0}, {0, 2, 0}, {0, 0, 0}, {0, 1, 0}, {0, 0, 1}};
	const std::vector<uint32_t> indices{0, 1, 2, 3, 4, 5, 0, 1, 99};
	const std::vector<Vector3> apart = ops::NormalSums(positions, indices);
	CHECK(apart[0] == Vector3{0, 0, 4});
	CHECK(apart[3] == Vector3{1, 0, 0});
	const std::vector<uint32_t> weld{0, 1, 2, 0, 4, 5};
	const std::vector<Vector3> joined = ops::NormalSums(positions, indices, weld);
	CHECK(joined[0] == Vector3{1, 0, 4});
	CHECK(joined[3] == Vector3{});
}
