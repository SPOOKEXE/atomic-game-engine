// Quantised mesh geometry: how close it comes back, and what it refuses.

#include "MeshPacking.hpp"

#include <engine/core/Random.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

TEST_SUITE_ID("engine.assets.mesh-packing")
TEST_DEPENDS("engine.assets.mesh")

using engine::assets::MeshData;
using engine::assets::MeshVertex;
using engine::assets::detail::PackGeometry;
using engine::assets::detail::UnpackGeometry;
using engine::core::ByteReader;
using engine::core::ByteWriter;
using engine::core::Random;

namespace {
	MeshData Cloud(uint32_t vertices, bool jointed, float texcoordRange) {
		MeshData mesh;
		mesh.JointCount = jointed ? 256 : 0;
		for (uint32_t at = 0; at < vertices; at++) {
			MeshVertex vertex{};
			float length = 0.0f;
			for (uint32_t axis = 0; axis < 3; axis++) {
				vertex.Position[axis] = Random::Range(at, axis, -3.0f, 5.0f + static_cast<float>(axis));
				vertex.Normal[axis] = Random::Range(at, 10 + axis, -1.0f, 1.0f);
				length += vertex.Normal[axis] * vertex.Normal[axis];
			}
			for (float &axis : vertex.Normal)
				axis /= std::sqrt(length);
			vertex.TexCoord[0] = Random::Range(at, 20, -texcoordRange, texcoordRange);
			vertex.TexCoord[1] = Random::Range(at, 21, 0.0f, 1.0f);
			if (jointed && at % 3 != 0) {
				vertex.Joints[0] = static_cast<uint16_t>(Random::Bits(at, 30) % 256);
				vertex.Joints[1] = static_cast<uint16_t>(Random::Bits(at, 31) % 256);
				vertex.Weights[0] = static_cast<uint16_t>(1 + Random::Bits(at, 32) % 65534);
				vertex.Weights[1] = static_cast<uint16_t>(65535 - vertex.Weights[0]);
			}
			mesh.Vertices.push_back(vertex);
		}
		for (uint32_t at = 0; at < vertices * 6; at++)
			mesh.Indices.push_back(Random::Bits(at, 40) % vertices);
		return mesh;
	}

	std::vector<std::byte> Packed(const MeshData &mesh) {
		ByteWriter writer;
		PackGeometry(writer, mesh);
		return writer.TakeBytes();
	}
}

TEST_CASE("packed geometry comes back within half a step", "[assets][mesh]") {
	for (const bool jointed : {false, true})
		for (const float range : {1.0f, 100.0f}) {
			INFO("jointed " << jointed << " range " << range);
			const MeshData mesh = Cloud(999, jointed, range);
			REQUIRE(mesh.IsValid());
			const std::vector<std::byte> bytes = Packed(mesh);
			ByteReader reader(bytes);
			MeshData read;
			REQUIRE(UnpackGeometry(reader, 999, 999 * 6, read));
			CHECK(reader.AtEnd());
			CHECK(read.Indices == mesh.Indices);
			// The box is 8 to 10 units a side.
			float place = 0.0f, turn = 1.0f, coordinate = 0.0f;
			bool held = true;
			for (size_t at = 0; at < mesh.Vertices.size(); at++) {
				const MeshVertex &a = mesh.Vertices[at];
				const MeshVertex &b = read.Vertices[at];
				float dot = 0.0f;
				for (int axis = 0; axis < 3; axis++) {
					place = std::max(place, std::abs(a.Position[axis] - b.Position[axis]));
					dot += a.Normal[axis] * b.Normal[axis];
				}
				turn = std::min(turn, dot);
				coordinate = std::max(coordinate, std::abs(a.TexCoord[0] - b.TexCoord[0]));
				held = held && std::equal(a.Weights, a.Weights + 4, b.Weights);
				for (int influence = 0; influence < 4; influence++)
					held = held && (a.Weights[influence] == 0 || a.Joints[influence] == b.Joints[influence]);
			}
			CHECK(place <= 10.0f / 65535.0f * 0.5f + 1e-6f);
			CHECK(turn > 0.9999999f - 1e-6f);
			// A wide sheet keeps its floats.
			CHECK(coordinate <= (range > 8.0f ? 0.0f : 2.0f / 65535.0f * 0.5f + 1e-6f));
			CHECK(held);
			CHECK(Packed(read).size() == bytes.size());
		}
}

TEST_CASE("flat, single-point and unlit meshes survive packing", "[assets][mesh]") {
	MeshData mesh;
	mesh.Vertices.resize(3);
	for (MeshVertex &vertex : mesh.Vertices)
		vertex.Position[1] = 4.5f;
	mesh.Vertices[1].Position[0] = 1.0f;
	mesh.Vertices[2].Normal[2] = -1.0f;
	mesh.Indices = {0, 1, 2, 2, 1, 0};
	const std::vector<std::byte> bytes = Packed(mesh);
	ByteReader reader(bytes);
	MeshData read;
	REQUIRE(UnpackGeometry(reader, 3, 6, read));
	CHECK(read.Vertices[0].Position[1] == 4.5f);
	CHECK(read.Vertices[1].Position[0] == 1.0f);
	CHECK(read.Vertices[0].Normal[0] == 0.0f);
	CHECK(read.Vertices[0].Normal[1] == 0.0f);
	CHECK(read.Vertices[0].Normal[2] == 0.0f);
	CHECK(read.Vertices[2].Normal[2] == -1.0f);
	CHECK(read.Indices == mesh.Indices);
}

TEST_CASE("damaged packed geometry never leaves an index past the vertices", "[assets][mesh]") {
	const MeshData mesh = Cloud(24, true, 1.0f);
	const std::vector<std::byte> whole = Packed(mesh);
	for (size_t size = 0; size < whole.size(); size++) {
		ByteReader reader{std::span(whole).first(size)};
		MeshData read;
		REQUIRE_FALSE(UnpackGeometry(reader, 24, 144, read));
	}
	for (uint32_t round = 0; round < 20'000; round++) {
		std::vector<std::byte> bytes = whole;
		for (uint32_t place = 0; place < 1 + round % 3; place++)
			bytes[Random::Bits(round, place) % bytes.size()] =
				static_cast<std::byte>(Random::Bits(round, 50 + place));
		ByteReader reader(bytes);
		MeshData read;
		if (!UnpackGeometry(reader, 24, 144, read)) continue;
		REQUIRE(std::all_of(read.Indices.begin(), read.Indices.end(), [](uint32_t index) {
			return index < 24;
		}));
	}
	// Counts far past the bytes cost a comparison.
	ByteReader reader(whole);
	MeshData read;
	CHECK_FALSE(UnpackGeometry(reader, 4'000'000, 16'000'000, read));
	CHECK(read.Vertices.empty());
}
