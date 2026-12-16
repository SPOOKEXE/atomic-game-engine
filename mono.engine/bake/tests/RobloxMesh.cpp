// Reading Roblox `.mesh` files in each version a place's parts name.
//
// Fixtures are written field by field, as `RobloxUnion.cpp` writes its own:
// the layout is what is under test.

#include <engine/bake/RobloxMesh.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.bake.robloxmesh")

using Catch::Approx;
using engine::bake::ReadRobloxMesh;
using engine::bake::RobloxMesh;

namespace {
	struct Writer {
		std::string Bytes;
		void Byte(uint8_t v) {
			Bytes.push_back(static_cast<char>(v));
		}
		void Half(uint16_t v) {
			Byte(v & 0xFF);
			Byte(v >> 8);
		}
		void Word(uint32_t v) {
			Half(v & 0xFFFF);
			Half(v >> 16);
		}
		void Real(float v) {
			uint32_t bits = 0;
			std::memcpy(&bits, &v, sizeof bits);
			Word(bits);
		}
		std::span<const std::byte> Span() const {
			return std::as_bytes(std::span(Bytes.data(), Bytes.size()));
		}
	};

	// Two triangles over four vertices of a unit square; with levels of
	// detail, a third triangle that only the second level draws.
	void Vertices(Writer &w, uint32_t vertexSize) {
		const float corners[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
		for (const auto &c : corners) {
			w.Real(c[0]);
			w.Real(c[1]);
			w.Real(0);
			w.Real(0);
			w.Real(0);
			w.Real(1);
			w.Real(c[0]);
			w.Real(c[1]);
			w.Word(0); // tangent
			if (vertexSize == 40) {
				w.Byte(10);
				w.Byte(20);
				w.Byte(30);
				w.Byte(255);
			}
		}
	}
	void Faces(Writer &w, uint32_t count) {
		const uint32_t indices[9] = {0, 1, 2, 0, 2, 3, 1, 2, 3};
		for (uint32_t i = 0; i < count * 3; ++i)
			w.Word(indices[i]);
	}

	Writer Version2(uint8_t vertexSize) {
		Writer w;
		w.Bytes = "version 2.00\n";
		w.Half(12);
		w.Byte(vertexSize);
		w.Byte(12);
		w.Word(4);
		w.Word(2);
		Vertices(w, vertexSize);
		Faces(w, 2);
		return w;
	}

	// Three faces; the first level of detail is faces [0, 2).
	Writer Version3() {
		Writer w;
		w.Bytes = "version 3.00\n";
		w.Half(16);
		w.Byte(40);
		w.Byte(12);
		w.Half(4);
		w.Half(3);
		w.Word(4);
		w.Word(3);
		Vertices(w, 40);
		Faces(w, 3);
		w.Word(0);
		w.Word(2);
		w.Word(3);
		return w;
	}

	// Skinned by two bones, through one subset that lists them in reverse.
	Writer Version4() {
		Writer w;
		w.Bytes = "version 4.00\n";
		w.Half(24);
		w.Half(0);
		w.Word(4);
		w.Word(2);
		w.Half(0);
		w.Half(2);
		w.Word(9);
		w.Half(1);
		w.Byte(0);
		w.Byte(0);
		Vertices(w, 40);
		for (int vertex = 0; vertex < 4; ++vertex) {
			for (const uint8_t bone : {0, 1, 0, 0})
				w.Byte(bone);
			for (const uint8_t weight : {200, 55, 0, 0})
				w.Byte(weight);
		}
		Faces(w, 2);
		for (const auto &[name, parent] : {std::pair{0u, 0xFFFF}, std::pair{5u, 0}}) {
			w.Word(name);
			w.Half(static_cast<uint16_t>(parent));
			for (int i = 0; i < 54; ++i)
				w.Byte(0);
		}
		w.Bytes += std::string("Root\0Tail", 9);
		for (const uint32_t range : {0u, 2u, 0u, 4u, 2u})
			w.Word(range);
		w.Half(1);
		for (int i = 0; i < 25; ++i)
			w.Half(0);
		return w;
	}
}

TEST_CASE("a version 1 text mesh comes back halved for 1.00 with V flipped", "[bake][roblox][mesh]") {
	Writer w;
	w.Bytes = "version 1.00\n1\n[2,0,0][0,0,1][0,0.25,0][0,2,0][0,0,1][0,0,0][0,0,2][0,0,1][0,0,0]";
	RobloxMesh mesh;
	std::string failure;
	REQUIRE(ReadRobloxMesh(w.Span(), mesh, failure));
	CHECK(mesh.Version == 100);
	REQUIRE(mesh.Positions.size() == 3);
	CHECK(mesh.Positions[0].X == Approx(1.0f));
	CHECK(mesh.UVs[0].Y == Approx(0.75f));
	CHECK(mesh.Indices == std::vector<uint32_t>{0, 1, 2});

	w.Bytes[11] = '1'; // 1.01 is drawn at the size it states
	REQUIRE(ReadRobloxMesh(w.Span(), mesh, failure));
	CHECK(mesh.Positions[0].X == Approx(2.0f));
}

TEST_CASE("a version 2 mesh reads both vertex sizes", "[bake][roblox][mesh]") {
	RobloxMesh mesh;
	std::string failure;
	REQUIRE(ReadRobloxMesh(Version2(40).Span(), mesh, failure));
	CHECK(mesh.Version == 200);
	REQUIRE(mesh.Positions.size() == 4);
	CHECK(mesh.Positions[2].Y == Approx(1.0f));
	CHECK(mesh.Normals[0].Z == Approx(1.0f));
	CHECK(mesh.Colours[0].G == Approx(20 / 255.0f));
	CHECK(mesh.Indices == std::vector<uint32_t>{0, 1, 2, 0, 2, 3});

	REQUIRE(ReadRobloxMesh(Version2(36).Span(), mesh, failure));
	CHECK(mesh.Colours[0].G == Approx(1.0f));
	CHECK(mesh.UVs[1].X == Approx(1.0f));
}

TEST_CASE("a mesh with levels of detail keeps only the first", "[bake][roblox][mesh]") {
	RobloxMesh mesh;
	std::string failure;
	REQUIRE(ReadRobloxMesh(Version3().Span(), mesh, failure));
	CHECK(mesh.Indices.size() == 6);
}

TEST_CASE("a skinned version 4 mesh names its bones through its subset", "[bake][roblox][mesh]") {
	RobloxMesh mesh;
	std::string failure;
	REQUIRE(ReadRobloxMesh(Version4().Span(), mesh, failure));
	CHECK(mesh.Version == 400);
	REQUIRE(mesh.Bones.size() == 2);
	CHECK(mesh.Bones[1].Name == "Tail");
	CHECK(mesh.Bones[1].Parent == 0);
	REQUIRE(mesh.Joints.size() == 4);
	CHECK(mesh.Joints[3][0] == 1);
	CHECK(mesh.Joints[3][1] == 0);
	CHECK(mesh.Weights[3][0] == 200);
	CHECK(mesh.Indices == std::vector<uint32_t>{0, 1, 2, 0, 2, 3});
}

TEST_CASE("a malformed or truncated mesh is refused", "[bake][roblox][mesh]") {
	for (const Writer &whole : {Version2(40), Version3(), Version4()}) {
		for (size_t length = 0; length < whole.Bytes.size(); ++length) {
			RobloxMesh mesh;
			std::string failure;
			CAPTURE(length);
			CHECK_FALSE(ReadRobloxMesh(whole.Span().first(length), mesh, failure));
		}
	}
	RobloxMesh mesh;
	std::string failure;
	Writer future;
	future.Bytes = "version 7.00\nCOREMESH";
	CHECK_FALSE(ReadRobloxMesh(future.Span(), mesh, failure));
	CHECK(failure.find("7.00") != std::string::npos);
	Writer outOfRange = Version2(40);
	outOfRange.Bytes[outOfRange.Bytes.size() - 4] = 9; // last index names vertex 9 of 4
	CHECK_FALSE(ReadRobloxMesh(outOfRange.Span(), mesh, failure));
	Writer text;
	text.Bytes = "version 1.01\n1000000\n[0,0,0]";
	CHECK_FALSE(ReadRobloxMesh(text.Span(), mesh, failure));
}
