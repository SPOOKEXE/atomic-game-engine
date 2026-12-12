// The `Triangle` math and trees, called directly.
//
// Each region of the closest-point case gets a point, the ray cast gets both
// faces, and the tree answers are checked against a brute-force pass over the
// same triangles.

#include <engine/core/Geometry.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstring>
#include <optional>
#include <vector>

TEST_SUITE_ID("engine.core.geometry")
TEST_TIER("fast")

namespace geo = engine::core::geometry;
using Catch::Approx;
using engine::core::Vector3;

namespace {
	const Vector3 A{0, 0, 0}, B{1, 0, 0}, C{0, 1, 0};

	template <typename T> geo::ConstBytes Span(const std::vector<T> &values) {
		return {reinterpret_cast<const std::byte *>(values.data()), values.size() * sizeof(T)};
	}

	// A bumpy `side` x `side` grid in the xz plane, two triangles per cell.
	struct Grid {
		std::vector<float> Positions;
		std::vector<uint32_t> Triangles;
		uint32_t Count() const {
			return uint32_t(Triangles.size() / 3);
		}
		Vector3 Corner(uint32_t t, uint32_t k) const {
			const uint32_t v = Triangles[t * 3 + k];
			return {Positions[v * 3], Positions[v * 3 + 1], Positions[v * 3 + 2]};
		}
	};

	Grid MakeGrid(uint32_t side) {
		Grid grid;
		for (uint32_t z = 0; z < side; ++z)
			for (uint32_t x = 0; x < side; ++x)
				grid.Positions.insert(
					grid.Positions.end(), {float(x), float((x * 7 + z * 13) % 5) * 0.1f, float(z)}
				);
		for (uint32_t z = 0; z + 1 < side; ++z) {
			for (uint32_t x = 0; x + 1 < side; ++x) {
				const uint32_t a = z * side + x, b = a + 1, c = a + side, d = c + 1;
				grid.Triangles.insert(grid.Triangles.end(), {a, c, b, b, c, d});
			}
		}
		return grid;
	}
}

TEST_CASE("the closest point lands in the right region of the triangle", "[geometry]") {
	auto weights = [](Vector3 p) { return geo::ClosestBarycentric(p, A, B, C); };
	CHECK(weights({-1, -1, 0}).A == 1.0f);
	CHECK(weights({2, -0.5f, 0}).B == 1.0f);
	CHECK(weights({-0.5f, 2, 0}).C == 1.0f);
	const geo::Barycentric edge = weights({0.5f, -1, 3});
	CHECK(edge.A == Approx(0.5f));
	CHECK(edge.B == Approx(0.5f));
	CHECK(edge.C == 0.0f);
	const geo::Barycentric inside = weights({0.25f, 0.25f, 4});
	CHECK(inside.A == Approx(0.5f));
	CHECK(inside.B == Approx(0.25f));
	CHECK(inside.C == Approx(0.25f));
	const Vector3 point = geo::Evaluate(A, B, C, inside);
	CHECK(point.X == Approx(0.25f));
	CHECK(point.Z == 0.0f);
}

TEST_CASE("a one-sided ray sees only the front face", "[geometry]") {
	CHECK(geo::Normal(A, B, C).Z == Approx(1.0f));
	CHECK(geo::Area(A, B, C) == Approx(0.5f));
	const auto front = geo::Raycast({0.2f, 0.2f, 5}, {0, 0, -1}, A, B, C, INFINITY, false);
	REQUIRE(front);
	CHECK(front->Distance == Approx(5.0f));
	CHECK(front->Weights.B == Approx(0.2f));
	CHECK_FALSE(geo::Raycast({0.2f, 0.2f, -5}, {0, 0, 1}, A, B, C, INFINITY, false));
	CHECK(geo::Raycast({0.2f, 0.2f, -5}, {0, 0, 1}, A, B, C, INFINITY, true));
	CHECK_FALSE(geo::Raycast({0.2f, 0.2f, 5}, {0, 0, -1}, A, B, C, 4.0f, true));
}

TEST_CASE("a tree answers what a pass over every triangle answers", "[geometry]") {
	const Grid grid = MakeGrid(24);
	const auto tree = geo::BuildTree(Span(grid.Positions), Span(grid.Triangles), grid.Count());
	REQUIRE(tree);
	const geo::ConstBytes bytes(tree->data(), tree->size());
	REQUIRE(geo::IsTree(bytes));
	CHECK(geo::TreeTriangleCount(bytes) == grid.Count());

	for (int i = 0; i < 40; ++i) {
		const Vector3 origin{float(i % 23) + 0.37f, 3.0f, float(i * 7 % 23) + 0.61f};
		const Vector3 direction{0.05f * float(i % 3), -1.0f, 0.03f};
		std::optional<float> best;
		for (uint32_t t = 0; t < grid.Count(); ++t) {
			const auto hit = geo::Raycast(
				origin, direction, grid.Corner(t, 0), grid.Corner(t, 1), grid.Corner(t, 2), INFINITY, true
			);
			if (hit && (!best || hit->Distance < *best)) best = hit->Distance;
		}
		const auto hit = geo::CastTree(bytes, origin, direction, INFINITY, true);
		REQUIRE(hit.has_value() == best.has_value());
		if (hit) CHECK(hit->Distance == Approx(*best));

		const Vector3 probe{float(i % 25) - 0.5f, 1.5f, float(i * 5 % 25) - 0.5f};
		float nearest = INFINITY;
		for (uint32_t t = 0; t < grid.Count(); ++t) {
			const Vector3 a = grid.Corner(t, 0), b = grid.Corner(t, 1), c = grid.Corner(t, 2);
			const Vector3 q = geo::Evaluate(a, b, c, geo::ClosestBarycentric(probe, a, b, c));
			nearest = std::min(nearest, std::sqrt((q - probe).MagnitudeSquared()));
		}
		const auto closest = geo::NearestInTree(bytes, probe, INFINITY);
		REQUIRE(closest);
		CHECK(closest->Distance == Approx(nearest));
	}
}

TEST_CASE("a cast through stacked surfaces returns every hit nearest first", "[geometry]") {
	const std::vector<float> positions{0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 2, 1, 0, 2, 0, 1, 2};
	const std::vector<uint32_t> triangles{3, 4, 5, 0, 1, 2};
	const auto tree = geo::BuildTree(Span(positions), Span(triangles), 2);
	REQUIRE(tree);
	const geo::ConstBytes bytes(tree->data(), tree->size());
	const auto hits = geo::CastTreeAll(bytes, {0.2f, 0.2f, 5}, {0, 0, -1}, INFINITY, true);
	REQUIRE(hits.size() == 2);
	CHECK(hits[0].Triangle == 0);
	CHECK(hits[0].Distance == Approx(3.0f));
	CHECK(hits[1].Triangle == 1);
}

TEST_CASE("a tree refuses bad indices and an edited tree is not a tree", "[geometry]") {
	const std::vector<float> positions{0, 0, 0, 1, 0, 0, 0, 1, 0};
	CHECK_FALSE(geo::BuildTree(Span(positions), Span(std::vector<uint32_t>{0, 1, 3}), 1));
	CHECK_FALSE(geo::BuildTree(Span(positions), Span(std::vector<uint32_t>{0, 1, 2}), 2));
	auto tree = geo::BuildTree(Span(positions), Span(std::vector<uint32_t>{0, 1, 2}), 1);
	REQUIRE(tree);
	const uint32_t wild = 99;
	std::memcpy(tree->data() + 12 + 24, &wild, 4);
	CHECK_FALSE(geo::IsTree({tree->data(), tree->size()}));
	CHECK_FALSE(geo::IsTree({tree->data(), 8}));
}
