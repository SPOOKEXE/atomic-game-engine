// A mesh read in place: every position and index type, strides and offsets, and
// each reason a layout or an index is refused.

#include <engine/core/math/Mesh.hpp>
#include <engine/core/math/MeshView.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cstring>
#include <set>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.core.math.meshview")
TEST_TIER("fast")

namespace math = engine::core::math;
using engine::core::Vector3;
using math::MeshFault;
using math::MeshView;

TEST_CASE("every layout reads the same mesh", "[math][meshview]") {
	const std::vector<Vector3> positions{{0, 0, 0}, {1, 2, 3}, {4, 5, 6}};
	const std::vector<uint32_t> indices{2, 1, 0};
	const MeshView packed = math::ViewOf(positions, indices);
	REQUIRE(math::Validate(packed) == MeshFault::None);
	CHECK(packed.TriangleCount() == 1);

	// f64 positions 32 bytes apart and u16 indices, in one buffer.
	std::vector<std::byte> blob(8 + 3 * 32 + 6);
	for (size_t v = 0; v < 3; ++v) {
		const double wide[3] = {positions[v].X, positions[v].Y, positions[v].Z};
		std::memcpy(blob.data() + 8 + v * 32, wide, 24);
	}
	const uint16_t narrow[3] = {2, 1, 0};
	std::memcpy(blob.data() + 8 + 96, narrow, 6);
	MeshView mixed;
	mixed.Positions = mixed.Indices = blob;
	mixed.PositionOffset = 8;
	mixed.PositionStride = 32;
	mixed.VertexCount = 3;
	mixed.PositionFormat = math::PositionType::F64;
	mixed.IndexOffset = 8 + 96;
	mixed.IndexCount = 3;
	mixed.IndexFormat = math::IndexType::U16;
	REQUIRE(math::Validate(mixed) == MeshFault::None);

	const math::mesh::Mesh a = math::mesh::FromView(packed), b = math::mesh::FromView(mixed);
	CHECK(a.Positions == positions);
	CHECK(b.Positions == positions);
	CHECK(a.Indices == b.Indices);
	CHECK(math::IsBufferCompatible(MeshView{}));
}

TEST_CASE("a refused mesh says why", "[math][meshview]") {
	const std::vector<Vector3> positions{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}};
	const std::vector<uint32_t> indices{0, 1, 3};
	const MeshView good = math::ViewOf(positions, indices);
	// The layout fits, so only the pass over the indices finds the bad one.
	CHECK(math::IsBufferCompatible(good));
	CHECK(math::Validate(good) == MeshFault::IndexOutOfRange);

	MeshView view = good;
	view.IndexCount = 2;
	CHECK(math::CheckLayout(view) == MeshFault::PartialTriangle);
	view = good;
	view.PositionStride = 8;
	CHECK(math::CheckLayout(view) == MeshFault::StrideTooSmall);
	view = good;
	view.VertexCount = 4;
	CHECK(math::CheckLayout(view) == MeshFault::PositionsTooShort);
	view = good;
	view.PositionOffset = ~uint64_t(0);
	CHECK(math::CheckLayout(view) == MeshFault::PositionsTooShort);
	view = good;
	view.VertexCount = view.PositionStride = ~uint32_t(0);
	CHECK(math::CheckLayout(view) == MeshFault::PositionsTooShort);
	view = good;
	view.IndexCount = 6;
	CHECK(math::CheckLayout(view) == MeshFault::IndicesTooShort);
	CHECK_FALSE(math::IsBufferCompatible(view));

	std::set<std::string> sentences;
	for (int fault = 0; fault <= int(MeshFault::IndexOutOfRange); ++fault)
		sentences.emplace(math::Describe(MeshFault(fault)));
	CHECK(sentences.size() == size_t(MeshFault::IndexOutOfRange) + 1);
}
