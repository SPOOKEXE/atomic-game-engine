// Reading a union's CSGMDL mesh in each version Roblox writes.
//
// The fixtures are written here field by field, for the reason
// `RobloxModel.cpp` gives: the layout is what is under test, and a builder can
// say "now claim one more vertex than there are bytes for" without hex edits.
// The writer is deliberately dumb and checks nothing the reader checks.

#include <engine/bake/RobloxUnion.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.bake.robloxunion")

using Catch::Approx;
using engine::bake::ReadRobloxUnionMesh;
using engine::bake::RobloxMesh;

namespace {
	constexpr std::array<uint8_t, 31> OBFUSCATION = {
		86, 46, 110, 88,  49, 32, 48, 4, 52, 105, 12, 119, 12, 1, 94,  0,
		26, 96, 55,	 105, 29, 82, 43, 7, 79, 36,  89, 101, 83, 4, 122,
	};

	struct Writer {
		std::vector<uint8_t> Bytes;
		void Byte(uint8_t v) {
			Bytes.push_back(v);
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
		void Vector(float x, float y, float z) {
			Real(x);
			Real(y);
			Real(z);
		}
		void Header(uint32_t version) {
			for (char c : std::string("CSGMDL"))
				Byte(static_cast<uint8_t>(c));
			Word(version);
		}
		// XORs bytes [0, end) with the format's cycle.
		void Obfuscate(size_t end) {
			for (size_t i = 0; i < end && i < Bytes.size(); ++i)
				Bytes[i] ^= OBFUSCATION[i % OBFUSCATION.size()];
		}
		std::span<const std::byte> Span() const {
			return std::as_bytes(std::span(Bytes));
		}
	};

	// A unit square in the XY plane: four vertices, two triangles.
	constexpr float SQUARE[4][3] = {{-0.5f, -0.5f, 0}, {0.5f, -0.5f, 0}, {0.5f, 0.5f, 0}, {-0.5f, 0.5f, 0}};
	constexpr uint32_t SQUARE_INDICES[6] = {0, 1, 2, 0, 2, 3};

	Writer Version2(uint32_t version, uint32_t stride = 84) {
		Writer w;
		w.Header(version);
		for (int i = 0; i < 32; ++i)
			w.Byte('a'); // hash
		w.Word(4);
		w.Word(stride);
		for (int v = 0; v < 4; ++v) {
			w.Vector(SQUARE[v][0], SQUARE[v][1], SQUARE[v][2]);
			w.Vector(0, 0, 1);
			w.Byte(255);
			w.Byte(static_cast<uint8_t>(v * 50));
			w.Byte(0);
			w.Byte(255);
			w.Word(3); // face id
			w.Real(static_cast<float>(v));
			w.Real(0.25f);
			for (int i = 0; i < 44; ++i)
				w.Byte(0); // tangent and zeroed spans
		}
		w.Word(6);
		for (uint32_t index : SQUARE_INDICES)
			w.Word(index);
		if (version == 4) {
			w.Word(2);
			w.Word(7);
			w.Word(9);
		}
		w.Obfuscate(w.Bytes.size());
		return w;
	}

	// Appends one delta in version 5's index coding.
	void Delta(Writer &w, int32_t d) {
		if (d >= 0 && d < 64)
			w.Byte(static_cast<uint8_t>(d));
		else if (d < 0 && d >= -64)
			w.Byte(static_cast<uint8_t>(d + 128));
		else {
			const uint32_t v = static_cast<uint32_t>(d) & 0x7FFFFFu;
			w.Byte(static_cast<uint8_t>(0x80 | (v >> 16)));
			w.Byte(static_cast<uint8_t>((v >> 8) & 0xFF));
			w.Byte(static_cast<uint8_t>(v & 0xFF));
		}
	}

	// `vertices` positions on a line, and the index list `indices` coded as
	// deltas, with markers [0, lod0, all].
	Writer Version5(uint16_t vertices, const std::vector<uint32_t> &indices, uint32_t lod0) {
		Writer w;
		w.Header(5);
		w.Half(vertices);
		for (uint16_t i = 0; i < vertices; ++i)
			w.Vector(static_cast<float>(i), 0, 0);
		w.Half(vertices);
		w.Word(vertices * 6u);
		for (uint16_t i = 0; i < vertices; ++i) {
			w.Half(32767);
			w.Half(65534);
			w.Half(0);
		} // (0, 1, -1)
		w.Half(vertices);
		for (uint16_t i = 0; i < vertices; ++i) {
			w.Byte(10);
			w.Byte(20);
			w.Byte(30);
			w.Byte(255);
		}
		w.Half(vertices);
		for (uint16_t i = 0; i < vertices; ++i)
			w.Byte(2);
		w.Half(vertices);
		for (uint16_t i = 0; i < vertices; ++i) {
			w.Real(0.5f);
			w.Real(static_cast<float>(i));
		}
		w.Half(vertices);
		w.Word(vertices * 6u);
		for (uint16_t i = 0; i < vertices; ++i) {
			w.Half(0);
			w.Half(0);
			w.Half(0);
		}
		Writer deltas;
		int64_t previous = 0;
		for (uint32_t index : indices) {
			Delta(deltas, static_cast<int32_t>(static_cast<int64_t>(index) - previous));
			previous = index;
		}
		w.Word(static_cast<uint32_t>(indices.size()));
		w.Word(static_cast<uint32_t>(deltas.Bytes.size()));
		w.Bytes.insert(w.Bytes.end(), deltas.Bytes.begin(), deltas.Bytes.end());
		w.Byte(3);
		w.Word(0);
		w.Word(lod0);
		w.Word(static_cast<uint32_t>(indices.size()));
		w.Obfuscate(10);
		return w;
	}
}

TEST_CASE("a version 2 union mesh comes back as its vertices and triangles", "[bake][roblox][union]") {
	const Writer w = Version2(2);
	RobloxMesh mesh;
	std::string failure;
	REQUIRE(ReadRobloxUnionMesh(w.Span(), mesh, failure));
	CHECK(mesh.Version == 2);
	REQUIRE(mesh.Positions.size() == 4);
	CHECK(mesh.Positions[2].X == Approx(0.5f));
	CHECK(mesh.Positions[2].Y == Approx(0.5f));
	CHECK(mesh.Normals[0].Z == Approx(1.0f));
	CHECK(mesh.Colours[1].G == Approx(50 / 255.0f));
	CHECK(mesh.Alphas[3] == Approx(1.0f));
	CHECK(mesh.UVs[3].X == Approx(3.0f));
	CHECK(mesh.UVs[3].Y == Approx(0.25f));
	CHECK(mesh.Indices == std::vector<uint32_t>(std::begin(SQUARE_INDICES), std::end(SQUARE_INDICES)));
}

TEST_CASE("a version 4 union mesh reads past its trailing list", "[bake][roblox][union]") {
	const Writer w = Version2(4);
	RobloxMesh mesh;
	std::string failure;
	REQUIRE(ReadRobloxUnionMesh(w.Span(), mesh, failure));
	CHECK(mesh.Version == 4);
	CHECK(mesh.Indices.size() == 6);
}

TEST_CASE(
	"a version 5 union mesh decodes every delta width and keeps the first level", "[bake][roblox][union]"
) {
	// 300 vertices; the jumps from 1 to 290 and back need the three-byte form,
	// 290 to 250 the one-byte negative form.
	const std::vector<uint32_t> indices = {0, 1, 290, 250, 251, 2, 3, 4, 5};
	const Writer w = Version5(300, indices, 6);
	RobloxMesh mesh;
	std::string failure;
	REQUIRE(ReadRobloxUnionMesh(w.Span(), mesh, failure));
	CHECK(mesh.Version == 5);
	CHECK(mesh.Indices == std::vector<uint32_t>{0, 1, 290, 250, 251, 2});
	REQUIRE(mesh.Positions.size() == 300);
	CHECK(mesh.Positions[290].X == Approx(290.0f));
	CHECK(mesh.Normals[0].X == Approx(0.0f));
	CHECK(mesh.Normals[0].Y == Approx(1.0f));
	CHECK(mesh.Normals[0].Z == Approx(-1.0f));
	CHECK(mesh.Colours[0].B == Approx(30 / 255.0f));
	CHECK(mesh.UVs[7].Y == Approx(7.0f));
}

TEST_CASE("a truncated union mesh is refused at every length", "[bake][roblox][union]") {
	for (const Writer &whole : {Version2(2), Version2(4), Version5(300, {0, 1, 290, 250, 251, 2}, 6)}) {
		for (size_t length = 0; length < whole.Bytes.size(); ++length) {
			RobloxMesh mesh;
			std::string failure;
			CAPTURE(length);
			CHECK_FALSE(ReadRobloxUnionMesh(whole.Span().first(length), mesh, failure));
			CHECK(mesh.Positions.empty());
		}
	}
}

TEST_CASE("a union mesh that is malformed rather than short is refused", "[bake][roblox][union]") {
	RobloxMesh mesh;
	std::string failure;
	CHECK_FALSE(ReadRobloxUnionMesh(Version2(2, 80).Span(), mesh, failure));
	CHECK_FALSE(ReadRobloxUnionMesh(Version2(3).Span(), mesh, failure));
	// An index naming the 301st of 300 vertices.
	CHECK_FALSE(ReadRobloxUnionMesh(Version5(300, {0, 1, 300}, 3).Span(), mesh, failure));
	// Not whole triangles.
	CHECK_FALSE(ReadRobloxUnionMesh(Version5(300, {0, 1, 2, 3}, 4).Span(), mesh, failure));
	Writer extra = Version2(2);
	extra.Bytes.push_back(0);
	CHECK_FALSE(ReadRobloxUnionMesh(extra.Span(), mesh, failure));
	CHECK(mesh.Positions.empty());
}
