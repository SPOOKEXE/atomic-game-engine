// The packed triangle tree: its answers against a brute-force pass over the same
// triangles, every hit in order, and what it refuses.

#include <engine/core/math/Raycast.hpp>
#include <engine/core/math/TriangleTree.hpp>
#include <engine/core/math/Triangles.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstring>
#include <optional>
#include <vector>

TEST_SUITE_ID("engine.core.math.triangletree")
TEST_TIER("fast")

namespace math = engine::core::math;
namespace tree = engine::core::math::tree;
using Catch::Approx;
using engine::core::Vector3;

namespace {
	template <typename T> math::ConstBytes Span(const std::vector<T> &values) {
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
		math::Triangle At(uint32_t t) const {
			return {Corner(t, 0), Corner(t, 1), Corner(t, 2)};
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

TEST_CASE("a tree answers what a pass over every triangle answers", "[math][tree]") {
	const Grid grid = MakeGrid(24);
	const auto built = tree::Build(Span(grid.Positions), Span(grid.Triangles), grid.Count());
	REQUIRE(built);
	const math::ConstBytes bytes(built->data(), built->size());
	REQUIRE(tree::IsTree(bytes));
	CHECK(tree::TriangleCount(bytes) == grid.Count());

	// The same mesh asked without its tree.
	math::MeshView mesh;
	mesh.Positions = Span(grid.Positions);
	mesh.VertexCount = uint32_t(grid.Positions.size() / 3);
	mesh.Indices = Span(grid.Triangles);
	mesh.IndexCount = grid.Count() * 3;

	for (int i = 0; i < 40; ++i) {
		const Vector3 origin{float(i % 23) + 0.37f, 3.0f, float(i * 7 % 23) + 0.61f};
		const Vector3 direction{0.05f * float(i % 3), -1.0f, 0.03f};
		std::optional<float> best;
		for (uint32_t t = 0; t < grid.Count(); ++t) {
			const auto hit = math::raycast::Triangle({origin, direction}, grid.At(t), INFINITY, true);
			if (hit && (!best || hit->Distance < *best)) best = hit->Distance;
		}
		const auto hit = tree::Cast(bytes, origin, direction, INFINITY, true);
		REQUIRE(hit.has_value() == best.has_value());
		if (hit) CHECK(hit->Distance == Approx(*best));
		const auto plain = tree::Cast(mesh, origin, direction, INFINITY, true);
		REQUIRE(plain.has_value() == hit.has_value());
		if (plain) CHECK(plain->Distance == hit->Distance);
		CHECK(
			tree::CastAll(mesh, origin, direction, INFINITY, true).size() ==
			tree::CastAll(bytes, origin, direction, INFINITY, true).size()
		);

		const Vector3 probe{float(i % 25) - 0.5f, 1.5f, float(i * 5 % 25) - 0.5f};
		float nearest = INFINITY;
		for (uint32_t t = 0; t < grid.Count(); ++t) {
			const Vector3 q = math::triangles::ClosestPoint(probe, grid.At(t));
			nearest = std::min(nearest, std::sqrt((q - probe).MagnitudeSquared()));
		}
		const auto closest = tree::Closest(bytes, probe, INFINITY);
		REQUIRE(closest);
		CHECK(closest->Distance == Approx(nearest));
		const auto plainClosest = tree::Closest(mesh, probe, INFINITY);
		REQUIRE(plainClosest);
		CHECK(plainClosest->Distance == closest->Distance);
	}
}

TEST_CASE("a cast through stacked surfaces returns every hit nearest first", "[math][tree]") {
	const std::vector<float> positions{0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 2, 1, 0, 2, 0, 1, 2};
	const std::vector<uint32_t> triangles{3, 4, 5, 0, 1, 2};
	const auto built = tree::Build(Span(positions), Span(triangles), 2);
	REQUIRE(built);
	const math::ConstBytes bytes(built->data(), built->size());
	const auto hits = tree::CastAll(bytes, {0.2f, 0.2f, 5}, {0, 0, -1}, INFINITY, true);
	REQUIRE(hits.size() == 2);
	CHECK(hits[0].Triangle == 0);
	CHECK(hits[0].Distance == Approx(3.0f));
	CHECK(hits[1].Triangle == 1);
}

TEST_CASE("a tree refuses bad indices and an edited tree is not a tree", "[math][tree]") {
	const std::vector<float> positions{0, 0, 0, 1, 0, 0, 0, 1, 0};
	CHECK_FALSE(tree::Build(Span(positions), Span(std::vector<uint32_t>{0, 1, 3}), 1));
	CHECK_FALSE(tree::Build(Span(positions), Span(std::vector<uint32_t>{0, 1, 2}), 2));
	auto built = tree::Build(Span(positions), Span(std::vector<uint32_t>{0, 1, 2}), 1);
	REQUIRE(built);
	const uint32_t wild = 99;
	std::memcpy(built->data() + 12 + 24, &wild, 4);
	CHECK_FALSE(tree::IsTree({built->data(), built->size()}));
	CHECK_FALSE(tree::IsTree({built->data(), 8}));
}

TEST_CASE("an edited tree whose nodes share children is not a tree", "[math][tree]") {
	// Every node names the next two, so a walk would visit Fibonacci(200) of them.
	constexpr uint32_t NODES = 200;
	std::vector<std::byte> bytes(12 + NODES * 32 + 4 + 36);
	const uint32_t header[3] = {0x31545254u, 1, NODES};
	std::memcpy(bytes.data(), header, 12);
	for (uint32_t node = 0; node < NODES; ++node) {
		const float box[6] = {-1e9f, -1e9f, -1e9f, 1e9f, 1e9f, 1e9f};
		const bool leaf = node + 2 >= NODES;
		const uint32_t links[2] = {leaf ? 0 : node + 1, leaf ? 1u : 0u};
		std::memcpy(bytes.data() + 12 + node * 32, box, 24);
		std::memcpy(bytes.data() + 12 + node * 32 + 24, links, 8);
	}
	CHECK_FALSE(tree::IsTree(bytes));
}
