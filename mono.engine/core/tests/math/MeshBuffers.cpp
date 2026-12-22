// Mesh work over packed streams, and the `Into` shapes.
//
// Each function gets one worked case and its refusal. The digest case pins the
// output bytes over a fixed mesh: those constants are the cross-platform claim,
// so a platform or compiler that rounds differently fails here by name.

#include <engine/core/math/MeshBuffers.hpp>
#include <engine/core/math/Streams.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

TEST_SUITE_ID("engine.core.math.meshbuffers")
TEST_TIER("fast")

namespace mk = engine::core::math::streams;
namespace mb = engine::core::math::mesh;

namespace {
	template <typename T> engine::core::math::Bytes Span(std::vector<T> &values) {
		return {reinterpret_cast<std::byte *>(values.data()), values.size() * sizeof(T)};
	}

	uint64_t Fnv(const std::vector<float> &values) {
		uint64_t hash = 1469598103934665603ull;
		const auto *bytes = reinterpret_cast<const unsigned char *>(values.data());
		for (size_t i = 0; i < values.size() * 4; ++i)
			hash = (hash ^ bytes[i]) * 1099511628211ull;
		return hash;
	}

	// A `side` x `side` grid of vertices with a fixed bump, two triangles per
	// cell, and its CSR 4-neighbourhood.
	struct Grid {
		uint32_t Count = 0;
		std::vector<float> Positions;
		std::vector<uint32_t> Triangles, Offsets, Neighbours;
	};

	Grid MakeGrid(uint32_t side) {
		Grid grid;
		grid.Count = side * side;
		for (uint32_t y = 0; y < side; ++y) {
			for (uint32_t x = 0; x < side; ++x) {
				const float fx = float(x) * 0.01f, fy = float(y) * 0.01f;
				grid.Positions.insert(grid.Positions.end(), {fx, fy, float((x * 7 + y * 13) % 17) * 0.001f});
			}
		}
		for (uint32_t y = 0; y + 1 < side; ++y) {
			for (uint32_t x = 0; x + 1 < side; ++x) {
				const uint32_t a = y * side + x, b = a + 1, c = a + side, d = c + 1;
				grid.Triangles.insert(grid.Triangles.end(), {a, b, c, b, d, c});
			}
		}
		grid.Offsets.push_back(0);
		for (uint32_t y = 0; y < side; ++y) {
			for (uint32_t x = 0; x < side; ++x) {
				const uint32_t v = y * side + x;
				if (x > 0) grid.Neighbours.push_back(v - 1);
				if (x + 1 < side) grid.Neighbours.push_back(v + 1);
				if (y > 0) grid.Neighbours.push_back(v - side);
				if (y + 1 < side) grid.Neighbours.push_back(v + side);
				grid.Offsets.push_back(uint32_t(grid.Neighbours.size()));
			}
		}
		return grid;
	}
}

TEST_CASE("Skin blends up to four matrices and refuses a missing one", "[math][meshbuffers]") {
	// Matrix 0 is identity, matrix 1 translates by (10, 0, 0).
	std::vector<float> matrices = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 1, 0, 0, 10, 0, 1, 0, 0, 0, 0, 1, 0};
	std::vector<float> input = {1, 2, 3}, out(3), weights = {0.5f, 0.5f, 0, 0};
	std::vector<uint16_t> indices = {0, 1, 0, 0};
	CHECK(mb::Skin(Span(out), Span(input), Span(matrices), Span(indices), Span(weights), 1));
	CHECK(out == std::vector<float>{6, 2, 3});

	// A zero weight may name anything; a nonzero one may not.
	indices = {0, 1, 9, 0};
	CHECK(mb::Skin(Span(out), Span(input), Span(matrices), Span(indices), Span(weights), 1));
	weights = {0.5f, 0.25f, 0.25f, 0};
	out = {7, 7, 7};
	CHECK_FALSE(mb::Skin(Span(out), Span(input), Span(matrices), Span(indices), Span(weights), 1));
	CHECK(out == std::vector<float>{7, 7, 7});
}

TEST_CASE("Normals face the winding and a weld shares one across a seam", "[math][meshbuffers]") {
	// Two triangles in z = 0, the second using a duplicate of vertex 1 (vertex 3)
	// and tilted up so the two disagree until welded.
	std::vector<float> positions = {0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 1, 1, 1};
	std::vector<uint32_t> triangles = {0, 1, 2, 3, 4, 2};
	std::vector<float> out(15);
	CHECK(mb::Normals(Span(out), Span(positions), Span(triangles), std::nullopt, 5));
	CHECK(out[0] == 0.0f);
	CHECK(out[2] == 1.0f);
	CHECK(out[3 * 3 + 2] != out[1 * 3 + 2]);

	std::vector<uint32_t> weld = {0, 1, 2, 1, 4};
	CHECK(mb::Normals(Span(out), Span(positions), Span(triangles), Span(weld), 5));
	CHECK(std::memcmp(&out[3], &out[9], 12) == 0);

	triangles.push_back(0);
	CHECK_FALSE(mb::Normals(Span(out), Span(positions), Span(triangles), std::nullopt, 5));
}

TEST_CASE("Smooth relaxes toward neighbours and a zero mask pins", "[math][meshbuffers]") {
	// A three-vertex line with the middle one lifted.
	std::vector<float> positions = {0, 0, 0, 1, 1, 0, 2, 0, 0}, out(9);
	std::vector<uint32_t> offsets = {0, 1, 3, 4}, neighbours = {1, 0, 2, 1};
	std::vector<float> mask = {0, 1, 0};
	CHECK(mb::Smooth(Span(out), Span(positions), Span(offsets), Span(neighbours), Span(mask), 1, 0.5f));
	CHECK(out == std::vector<float>{0, 0, 0, 1, 0.5f, 0, 2, 0, 0});

	// In place, and the iteration cap.
	CHECK(mb::Smooth(Span(positions), Span(positions), Span(offsets), Span(neighbours), Span(mask), 2, 1.0f));
	CHECK(positions[4] == 0.0f);
	CHECK_FALSE(
		mb::Smooth(
			Span(out),
			Span(positions),
			Span(offsets),
			Span(neighbours),
			std::nullopt,
			mb::MAX_SMOOTH_ITERATIONS + 1,
			1.0f
		)
	);
	neighbours[0] = 3;
	CHECK_FALSE(
		mb::Smooth(Span(out), Span(positions), Span(offsets), Span(neighbours), std::nullopt, 1, 1.0f)
	);
}

TEST_CASE("Depth measures to the nearest other surface and skips started vertices", "[math][meshbuffers]") {
	// Two unit squares 0.5 apart: the top faces up, the bottom faces down.
	std::vector<float> positions = {0, 1,	 0, 1, 1,	 0, 0, 1,	 1, 1, 1,	 1,
									0, 0.5f, 0, 1, 0.5f, 0, 0, 0.5f, 1, 1, 0.5f, 1};
	std::vector<float> normals = {0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, -1, 0, 0, -1, 0, 0, -1, 0, 0, -1, 0};
	std::vector<uint32_t> triangles = {0, 2, 1, 1, 2, 3, 4, 5, 6, 5, 7, 6};
	std::vector<float> starts(8, 0.0f), depth(8);
	starts[3] = 4.0f;
	REQUIRE(
		mb::Depth(
			Span(depth), Span(positions), Span(normals), Span(triangles), 4, 8, Span(starts), 4.0, 2.0, 0.02
		)
	);
	// A top corner: in 0.02, then 0.48 to the bottom square, plus the inset.
	CHECK(std::abs(depth[0] - 0.5f) < 1e-5f);
	// A bottom corner faces down, so its inward ray rises to the top square.
	CHECK(std::abs(depth[4] - 0.5f) < 1e-5f);
	// Started at the limit: no march.
	CHECK(depth[3] == float(4.0 + 0.02));
	triangles[11] = 8;
	CHECK_FALSE(
		mb::Depth(
			Span(depth), Span(positions), Span(normals), Span(triangles), 4, 8, Span(starts), 4.0, 2.0, 0.02
		)
	);
}

TEST_CASE("every kernel writes the same bytes on every platform", "[math][meshbuffers]") {
	const Grid grid = MakeGrid(160);
	std::vector<float> positions = grid.Positions;
	std::vector<uint32_t> triangles = grid.Triangles, offsets = grid.Offsets, neighbours = grid.Neighbours;

	// Built with no multiply-add, so this file's own contraction cannot
	// change the inputs.
	std::vector<float> delta(positions.size()), weights(grid.Count);
	for (size_t i = 0; i < delta.size(); ++i)
		delta[i] = float(int(i % 101) - 50) / 4096.0f;
	for (size_t v = 0; v < weights.size(); ++v)
		weights[v] = float(v % 37) / 36.0f;

	std::vector<float> blended = positions;
	REQUIRE(mk::Axpy(Span(blended), 0.37f, Span(delta), uint32_t(delta.size())));
	REQUIRE(mk::WeightedAxpy(Span(blended), Span(weights), Span(delta), grid.Count, 3));

	std::vector<float> matrices = {0.9f, 0.1f, 0, 0.2f, -0.1f, 0.95f, 0.05f, 0,	   0, 0, 1.1f, -0.3f,
								   1,	 0,	   0, 0,	0,	   1,	  0,	 0.5f, 0, 0, 1,	   0};
	std::vector<uint16_t> skinIndices(size_t(grid.Count) * 4);
	std::vector<float> skinWeights(size_t(grid.Count) * 4);
	for (size_t v = 0; v < grid.Count; ++v) {
		skinIndices[v * 4] = 0;
		skinIndices[v * 4 + 1] = 1;
		skinWeights[v * 4] = weights[v];
		skinWeights[v * 4 + 1] = 1.0f - weights[v];
	}
	std::vector<float> skinned(positions.size());
	REQUIRE(
		mb::Skin(
			Span(skinned), Span(blended), Span(matrices), Span(skinIndices), Span(skinWeights), grid.Count
		)
	);

	std::vector<float> normals(positions.size());
	REQUIRE(mb::Normals(Span(normals), Span(skinned), Span(triangles), std::nullopt, grid.Count));

	std::vector<float> relaxed(positions.size());
	REQUIRE(
		mb::Smooth(Span(relaxed), Span(skinned), Span(offsets), Span(neighbours), Span(weights), 4, 0.5f)
	);

	CHECK(Fnv(blended) == 0x7aac34c2522c47dcull);
	CHECK(Fnv(skinned) == 0x91c94e5dd0c8762cull);
	CHECK(Fnv(normals) == 0xca8aec165b9d77c5ull);
	CHECK(Fnv(relaxed) == 0xd021e91a6e0be3f6ull);
}

TEST_CASE("the Into shapes fill the sizes the header promises", "[math][meshbuffers]") {
	const auto bytes = [](auto &values) { return std::as_writable_bytes(std::span(values)); };
	const auto outward = [](const std::vector<double> &p, const std::vector<uint32_t> &t) {
		double volume = 0;
		for (size_t i = 0; i + 2 < t.size(); i += 3) {
			const double *a = &p[t[i] * 3], *b = &p[t[i + 1] * 3], *c = &p[t[i + 2] * 3];
			volume += (a[0] * (b[1] * c[2] - b[2] * c[1]) + a[1] * (b[2] * c[0] - b[0] * c[2]) +
					   a[2] * (b[0] * c[1] - b[1] * c[0])) /
					  6;
		}
		return volume;
	};

	std::vector<double> path{0, 0, 0, 0, 1, 0, 0, 2, 0}, tube(3 * 8 * 3);
	std::vector<uint32_t> bands(2 * 8 * 6);
	REQUIRE(mb::TubeInto(bytes(tube), bytes(path), 3, 0.5, 1.0, 8, false));
	REQUIRE(mb::BandsInto(bytes(bands), 3, 8, false));
	CHECK(std::abs(std::hypot(tube[0], tube[2]) - 0.5) < 1e-12);
	CHECK(*std::max_element(bands.begin(), bands.end()) == 23);
	CHECK_FALSE(mb::TubeInto(bytes(tube), bytes(path), 4, 0.5, 1.0, 8, false));
	CHECK_FALSE(mb::BandsInto(bytes(bands), 3, 8, true));

	std::vector<double> profile{1, 0, 1, 1}, lathe(2 * 8 * 3);
	REQUIRE(mb::LatheInto(bytes(lathe), bytes(profile), 2, 8, 0, 5, 0));
	CHECK(lathe[1] == 5.0);
	CHECK_FALSE(mb::LatheInto(bytes(lathe), bytes(profile), 3, 8, 0, 0, 0));

	std::vector<double> loop{1, 0, 0, 0, 1, 0, -1, 0, 0, 0, -1, 0}, cap((2 * 4 + 1) * 3);
	std::vector<uint32_t> fan(6 * 4 + 3 * 4);
	REQUIRE(mb::CapInto(bytes(cap), bytes(fan), bytes(loop), 4, 0.5, 2, false));
	CHECK(std::abs(std::abs(cap[8 * 3 + 2]) - 0.5) < 1e-9);
	CHECK_FALSE(mb::CapInto(bytes(cap), bytes(fan), bytes(loop), 4, 0.5, 3, false));

	std::vector<double> stitched(2 * 6 * 3);
	CHECK(mb::StitchInto(bytes(stitched), bytes(loop), 4, bytes(loop), 4, 6));
	CHECK_FALSE(mb::StitchInto(bytes(stitched), bytes(loop), 5, bytes(loop), 4, 6));

	// A tetrahedron keeps its volume when split, and doubles when mirrored or
	// merged with itself.
	std::vector<double> solid{0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1};
	std::vector<uint32_t> faces{0, 2, 1, 0, 1, 3, 0, 3, 2, 1, 2, 3};
	const double volume = outward(solid, faces);
	REQUIRE(volume > 0);
	std::vector<double> split((4 + 12) * 3);
	std::vector<uint32_t> finer(48);
	REQUIRE(mb::SubdivideInto(bytes(split), bytes(finer), bytes(solid), 4, bytes(faces), 12) == 10);
	CHECK(std::abs(outward(split, finer) - volume) < 1e-12);
	CHECK(mb::SubdivideInto(bytes(split), bytes(finer), bytes(solid), 5, bytes(faces), 12) == -1);
	std::vector<double> twice(8 * 3);
	std::vector<uint32_t> both(24);
	REQUIRE(mb::MirrorInto(bytes(twice), bytes(both), bytes(solid), 4, bytes(faces), 12));
	CHECK(std::abs(outward(twice, both) - 2 * volume) < 1e-12);
	REQUIRE(
		mb::MergeInto(
			bytes(twice), bytes(both), bytes(solid), 4, bytes(faces), 12, bytes(solid), 4, bytes(faces), 12
		)
	);
	CHECK(std::abs(outward(twice, both) - 2 * volume) < 1e-12);
	CHECK_FALSE(
		mb::MergeInto(
			bytes(twice), bytes(both), bytes(solid), 4, bytes(faces), 12, bytes(solid), 5, bytes(faces), 12
		)
	);
}

TEST_CASE("rows of triangles answer the nearest and the facing", "[math][meshbuffers]") {
	namespace triangles = engine::core::math::triangles;
	const std::vector<double> rows{0, 0, 0, 1, 0, 0, 0, 1, 0, 7, 0, 0, 5, 1, 0, 5, 0, 1, 5, 9};
	const auto near = triangles::NearestInRows(std::as_bytes(std::span(rows)), 2, 10, 0.2, 0.2, 4, 4);
	REQUIRE(near);
	CHECK((*near)[2] == 5.0);
	CHECK((*near)[3] == 9.0);
	CHECK_FALSE(triangles::NearestInRows(std::as_bytes(std::span(rows)), 3, 10, 0, 0, 0, 4));
	CHECK_FALSE(triangles::NearestInRows(std::as_bytes(std::span(rows)), 2, 9, 0, 0, 0, 4));

	std::vector<std::byte> mesh(36 + 12 + 3);
	const float positions[9] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
	const uint32_t corners[3] = {0, 1, 2};
	std::memcpy(mesh.data(), positions, 36);
	std::memcpy(mesh.data() + 36, corners, 12);
	const std::vector<std::byte> selected{std::byte{1}};
	const std::vector<double> values{2.5, 0, 0};
	const triangles::GroupedMesh streams{0, 36, 1, 48};
	const auto facing =
		triangles::Facing(mesh, streams, selected, std::as_bytes(std::span(values)), 0, 0, 1, 0);
	REQUIRE(facing);
	REQUIRE(facing->size() == 11);
	CHECK((*facing)[9] == 2.5);
	CHECK((*facing)[10] == 0.5);
	CHECK(triangles::Facing(mesh, streams, selected, std::as_bytes(std::span(values)), 0, 0, -1, 0)->empty());
	CHECK_FALSE(triangles::Facing(mesh, streams, selected, {}, 0, 0, 1, 0));
}

TEST_CASE("sizes that wrap and buffers that are their own indices stay in bounds", "[math][meshbuffers]") {
	// 2^31 rings of 2^31 sides ask for a multiple of 2^64 bytes.
	std::vector<uint32_t> small(6);
	CHECK_FALSE(mb::BandsInto(Span(small), 1u << 31, 1u << 31, true));
	std::vector<double> row(10);
	CHECK_FALSE(
		engine::core::math::triangles::NearestInRows(Span(row), 1u << 31, 1u << 30, 0, 0, 0, 1).has_value()
	);

	// The bone indices sit where the first vertex is written.
	std::vector<float> shared(6, 0.0f), input = {9e9f, 9e9f, 9e9f, 9e9f, 9e9f, 9e9f};
	std::vector<float> matrices = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0}, weights = {1, 0, 0, 0, 1, 0, 0, 0};
	CHECK(mb::Skin(Span(shared), Span(input), Span(matrices), Span(shared), Span(weights), 2));
	CHECK(shared == input);

	// So do the welds.
	std::vector<float> positions = {0, 0, 0, 1, 0, 0, 0, 1, 0}, normals(9, 0.0f);
	std::vector<uint32_t> triangle = {0, 1, 2};
	CHECK(mb::Normals(Span(normals), Span(positions), Span(triangle), Span(normals), 3));
	CHECK(normals == std::vector<float>{0, 0, 1, 0, 0, 1, 0, 0, 1});
}

TEST_CASE("Depth refuses a march or a grid without an end", "[math][meshbuffers]") {
	std::vector<float> positions = {0, 0, 0, 1, 0, 0, 0, 0, 1}, normals = {0, 1, 0, 0, 1, 0, 0, 1, 0};
	std::vector<uint32_t> triangles = {0, 1, 2};
	std::vector<float> starts(3, 0.0f), depth(3);
	const auto run = [&](double limit, double cell) {
		return mb::Depth(
			Span(depth), Span(positions), Span(normals), Span(triangles), 1, 3, Span(starts), limit, cell, 0.0
		);
	};
	CHECK(run(4.0, 0.5));
	CHECK_FALSE(run(INFINITY, 0.5));
	CHECK_FALSE(run(4.0, 1e-300));
	CHECK_FALSE(run(0.001, 1e-6));
	starts[1] = -1e30f;
	CHECK_FALSE(run(4.0, 0.5));
}
