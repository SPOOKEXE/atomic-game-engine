// Draw order: fewer transformed vertices, the same triangles.

#include <engine/assets/MeshOptimize.hpp>
#include <engine/core/Random.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

TEST_SUITE_ID("engine.assets.mesh-optimize")
TEST_DEPENDS("engine.assets.mesh")

using engine::assets::MeshData;
using engine::assets::MeshVertex;
using engine::assets::OptimizeMesh;
using engine::assets::VertexCacheMissRatio;

namespace {
	// A ball of `side` by `side` quads whose triangles are shuffled, which is the
	// order an exporter that hashes its faces writes.
	MeshData ShuffledBall(uint32_t side) {
		MeshData mesh;
		for (uint32_t row = 0; row <= side; row++)
			for (uint32_t column = 0; column <= side; column++) {
				const float up = 3.14159265f * static_cast<float>(row) / static_cast<float>(side);
				const float round = 6.2831853f * static_cast<float>(column) / static_cast<float>(side);
				MeshVertex vertex{};
				vertex.Position[0] = vertex.Normal[0] = std::sin(up) * std::cos(round);
				vertex.Position[1] = vertex.Normal[1] = std::cos(up);
				vertex.Position[2] = vertex.Normal[2] = std::sin(up) * std::sin(round);
				vertex.TexCoord[0] = static_cast<float>(column);
				vertex.TexCoord[1] = static_cast<float>(row);
				mesh.Vertices.push_back(vertex);
			}
		std::vector<std::array<uint32_t, 3>> triangles;
		for (uint32_t row = 0; row < side; row++)
			for (uint32_t column = 0; column < side; column++) {
				const uint32_t at = row * (side + 1) + column;
				triangles.push_back({at, at + 1, at + side + 1});
				triangles.push_back({at + 1, at + side + 2, at + side + 1});
			}
		for (uint32_t at = static_cast<uint32_t>(triangles.size()) - 1; at > 0; at--)
			std::swap(triangles[at], triangles[engine::core::Random::Bits(at, 3) % (at + 1)]);
		for (const auto &triangle : triangles)
			mesh.Indices.insert(mesh.Indices.end(), triangle.begin(), triangle.end());
		return mesh;
	}

	// Every triangle of a stretch by its corners' own values, turned so that its
	// lowest corner leads, which keeps the winding.
	std::vector<std::array<float, 6>> Triangles(const MeshData &mesh, size_t first, size_t count) {
		std::vector<std::array<float, 6>> out;
		for (size_t at = first; at < first + count; at += 3) {
			std::array<std::array<float, 2>, 3> corners{};
			for (size_t corner = 0; corner < 3; corner++) {
				const MeshVertex &vertex = mesh.Vertices[mesh.Indices[at + corner]];
				corners[corner] = {vertex.TexCoord[0], vertex.TexCoord[1]};
			}
			std::rotate(corners.begin(), std::min_element(corners.begin(), corners.end()), corners.end());
			out.push_back(
				{corners[0][0], corners[0][1], corners[1][0], corners[1][1], corners[2][0], corners[2][1]}
			);
		}
		std::sort(out.begin(), out.end());
		return out;
	}
}

TEST_CASE("an optimized mesh reuses vertices and keeps every triangle in its run", "[assets][mesh]") {
	MeshData mesh = ShuffledBall(48);
	const size_t half = mesh.Indices.size() / 2 / 3 * 3;
	mesh.Submeshes.resize(2);
	mesh.Submeshes[0] = {0, static_cast<uint32_t>(half), "a", "", {1, 1, 1, 1}};
	mesh.Submeshes[1] = {
		static_cast<uint32_t>(half), static_cast<uint32_t>(mesh.Indices.size() - half), "b", "", {1, 1, 1, 1}
	};
	// Nothing uses this one.
	mesh.Vertices.push_back(MeshVertex{{9, 9, 9}, {0, 1, 0}, {-1, -1}});
	mesh.Morphs.push_back({"smile", 0.0f, {{5, {1, 0, 0}, {}}, {77, {0, 1, 0}, {}}}});
	mesh.Attributes[0].resize(mesh.Vertices.size());
	for (size_t at = 0; at < mesh.Vertices.size(); at++)
		mesh.Attributes[0][at][0] = mesh.Vertices[at].TexCoord[0];
	mesh.ComputeBounds();
	REQUIRE(mesh.IsValid());

	MeshData made = mesh;
	REQUIRE(OptimizeMesh(made));
	REQUIRE(made.IsValid());
	CHECK(made.Vertices.size() == mesh.Vertices.size() - 1);
	CHECK(made.Maximum.X <= 1.0f);
	CHECK(Triangles(made, 0, half) == Triangles(mesh, 0, half));
	CHECK(
		Triangles(made, half, mesh.Indices.size() - half) == Triangles(mesh, half, mesh.Indices.size() - half)
	);

	// A shuffled ball misses nearly every corner. A whole one drawn well misses
	// about two in three, and these are halves with holes in them.
	CHECK(VertexCacheMissRatio(mesh.Indices, mesh.Vertices.size()) > 2.5f);
	CHECK(VertexCacheMissRatio(made.Indices, made.Vertices.size()) < 1.4f);

	// Vertices are met in order.
	uint32_t next = 0;
	for (const uint32_t index : made.Indices) {
		REQUIRE(index <= next);
		next = std::max(next, index + 1);
	}
	// What belongs to a vertex went with it.
	for (size_t at = 0; at < made.Vertices.size(); at++)
		REQUIRE(made.Attributes[0][at][0] == made.Vertices[at].TexCoord[0]);
	for (const auto &delta : made.Morphs[0].Deltas) {
		const uint32_t was = delta.Position[0] == 1.0f ? 5 : 77;
		CHECK(made.Vertices[delta.Vertex].TexCoord[0] == mesh.Vertices[was].TexCoord[0]);
		CHECK(made.Vertices[delta.Vertex].TexCoord[1] == mesh.Vertices[was].TexCoord[1]);
	}

	MeshData again = mesh;
	REQUIRE(OptimizeMesh(again));
	CHECK(again.Indices == made.Indices);

	MeshData whole = ShuffledBall(48);
	REQUIRE(OptimizeMesh(whole));
	CHECK(VertexCacheMissRatio(whole.Indices, whole.Vertices.size()) < 0.8f);
}

TEST_CASE("the outside of a shape is drawn before what it hides", "[assets][mesh]") {
	// A small ball inside a large one, the small one first.
	MeshData mesh = ShuffledBall(16);
	const MeshData outer = ShuffledBall(16);
	for (MeshVertex &vertex : mesh.Vertices) {
		for (float &axis : vertex.Position)
			axis *= 0.25f;
		vertex.TexCoord[0] += 100.0f;
	}
	const uint32_t base = static_cast<uint32_t>(mesh.Vertices.size());
	mesh.Vertices.insert(mesh.Vertices.end(), outer.Vertices.begin(), outer.Vertices.end());
	for (const uint32_t index : outer.Indices)
		mesh.Indices.push_back(base + index);
	REQUIRE(OptimizeMesh(mesh));
	// Only the slivers at the poles, which cover nothing, may trail behind.
	size_t late = 0;
	for (size_t at = 0; at < mesh.Indices.size() / 2; at++)
		late += mesh.Vertices[mesh.Indices[at]].TexCoord[0] >= 100.0f ? 1 : 0;
	CHECK(late < mesh.Indices.size() / 20);
}

TEST_CASE("runs that share triangles keep their order, and a broken mesh is left alone", "[assets][mesh]") {
	MeshData mesh = ShuffledBall(8);
	mesh.Submeshes.resize(2);
	mesh.Submeshes[0].IndexCount = 60;
	mesh.Submeshes[1].FirstIndex = 30;
	mesh.Submeshes[1].IndexCount = 60;
	const MeshData before = mesh;
	REQUIRE(OptimizeMesh(mesh));
	for (size_t at = 0; at < mesh.Indices.size(); at++)
		REQUIRE(
			mesh.Vertices[mesh.Indices[at]].TexCoord[0] == before.Vertices[before.Indices[at]].TexCoord[0]
		);

	mesh.Indices[0] = 100000;
	const std::vector<uint32_t> broken = mesh.Indices;
	CHECK_FALSE(OptimizeMesh(mesh));
	CHECK(mesh.Indices == broken);
}
