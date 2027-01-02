// Reading somebody else's model format.
//
// The three fixtures are hand-built rather than exported, and each carries the
// one thing about its format that is easy to get backwards:
//
// - **The GLB's node is rotated ninety degrees about X.** A reader that ignored
//   node transforms would produce a triangle lying in the wrong plane, which is
//   invisible in a single-mesh test and is why models import on their side.
// - **The PMX is written left-handed.** The conversion mirrors Z, and a mirror
//   flips the winding - so if the triangle comes out facing the same way it went
//   in, the reversal is missing and every model imports inside-out.
// - **The OBJ uses negative indices.** They mean "counting back from here", and
//   a parser that treats them as positive still produces triangles, just the
//   wrong ones.

#include "Sweep.hpp"

#include <engine/assets/Mesh.hpp>
#include <engine/bake/GltfPack.hpp>
#include <engine/bake/Model.hpp>
#include <engine/core/Base64.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.bake.model")

using Catch::Approx;
using engine::assets::MeshVertex;
using engine::bake::FitMesh;
using engine::bake::ImportedModel;
using engine::bake::ReadModel;
using engine::bake::SmoothNormals;

namespace {
	constexpr std::array<uint8_t, 964> GLB_TRIANGLE{
		{0x67, 0x6C, 0x54, 0x46, 0x02, 0x00, 0x00, 0x00, 0xC4, 0x03, 0x00, 0x00, 0x40, 0x03, 0x00, 0x00, 0x4A,
		 0x53, 0x4F, 0x4E, 0x7B, 0x22, 0x61, 0x73, 0x73, 0x65, 0x74, 0x22, 0x3A, 0x7B, 0x22, 0x76, 0x65, 0x72,
		 0x73, 0x69, 0x6F, 0x6E, 0x22, 0x3A, 0x22, 0x32, 0x2E, 0x30, 0x22, 0x7D, 0x2C, 0x22, 0x73, 0x63, 0x65,
		 0x6E, 0x65, 0x22, 0x3A, 0x30, 0x2C, 0x22, 0x73, 0x63, 0x65, 0x6E, 0x65, 0x73, 0x22, 0x3A, 0x5B, 0x7B,
		 0x22, 0x6E, 0x6F, 0x64, 0x65, 0x73, 0x22, 0x3A, 0x5B, 0x30, 0x5D, 0x7D, 0x5D, 0x2C, 0x22, 0x6E, 0x6F,
		 0x64, 0x65, 0x73, 0x22, 0x3A, 0x5B, 0x7B, 0x22, 0x6D, 0x65, 0x73, 0x68, 0x22, 0x3A, 0x30, 0x2C, 0x22,
		 0x72, 0x6F, 0x74, 0x61, 0x74, 0x69, 0x6F, 0x6E, 0x22, 0x3A, 0x5B, 0x30, 0x2E, 0x37, 0x30, 0x37, 0x31,
		 0x30, 0x36, 0x37, 0x38, 0x31, 0x31, 0x38, 0x36, 0x35, 0x34, 0x37, 0x36, 0x2C, 0x30, 0x2C, 0x30, 0x2C,
		 0x30, 0x2E, 0x37, 0x30, 0x37, 0x31, 0x30, 0x36, 0x37, 0x38, 0x31, 0x31, 0x38, 0x36, 0x35, 0x34, 0x37,
		 0x36, 0x5D, 0x7D, 0x5D, 0x2C, 0x22, 0x6D, 0x65, 0x73, 0x68, 0x65, 0x73, 0x22, 0x3A, 0x5B, 0x7B, 0x22,
		 0x70, 0x72, 0x69, 0x6D, 0x69, 0x74, 0x69, 0x76, 0x65, 0x73, 0x22, 0x3A, 0x5B, 0x7B, 0x22, 0x61, 0x74,
		 0x74, 0x72, 0x69, 0x62, 0x75, 0x74, 0x65, 0x73, 0x22, 0x3A, 0x7B, 0x22, 0x50, 0x4F, 0x53, 0x49, 0x54,
		 0x49, 0x4F, 0x4E, 0x22, 0x3A, 0x30, 0x2C, 0x22, 0x4E, 0x4F, 0x52, 0x4D, 0x41, 0x4C, 0x22, 0x3A, 0x31,
		 0x2C, 0x22, 0x54, 0x45, 0x58, 0x43, 0x4F, 0x4F, 0x52, 0x44, 0x5F, 0x30, 0x22, 0x3A, 0x32, 0x7D, 0x2C,
		 0x22, 0x69, 0x6E, 0x64, 0x69, 0x63, 0x65, 0x73, 0x22, 0x3A, 0x33, 0x2C, 0x22, 0x6D, 0x61, 0x74, 0x65,
		 0x72, 0x69, 0x61, 0x6C, 0x22, 0x3A, 0x30, 0x7D, 0x5D, 0x7D, 0x5D, 0x2C, 0x22, 0x6D, 0x61, 0x74, 0x65,
		 0x72, 0x69, 0x61, 0x6C, 0x73, 0x22, 0x3A, 0x5B, 0x7B, 0x22, 0x6E, 0x61, 0x6D, 0x65, 0x22, 0x3A, 0x22,
		 0x70, 0x61, 0x69, 0x6E, 0x74, 0x22, 0x2C, 0x22, 0x70, 0x62, 0x72, 0x4D, 0x65, 0x74, 0x61, 0x6C, 0x6C,
		 0x69, 0x63, 0x52, 0x6F, 0x75, 0x67, 0x68, 0x6E, 0x65, 0x73, 0x73, 0x22, 0x3A, 0x7B, 0x22, 0x62, 0x61,
		 0x73, 0x65, 0x43, 0x6F, 0x6C, 0x6F, 0x72, 0x46, 0x61, 0x63, 0x74, 0x6F, 0x72, 0x22, 0x3A, 0x5B, 0x30,
		 0x2E, 0x32, 0x35, 0x2C, 0x30, 0x2E, 0x35, 0x2C, 0x30, 0x2E, 0x37, 0x35, 0x2C, 0x31, 0x2E, 0x30, 0x5D,
		 0x7D, 0x7D, 0x5D, 0x2C, 0x22, 0x61, 0x63, 0x63, 0x65, 0x73, 0x73, 0x6F, 0x72, 0x73, 0x22, 0x3A, 0x5B,
		 0x7B, 0x22, 0x62, 0x75, 0x66, 0x66, 0x65, 0x72, 0x56, 0x69, 0x65, 0x77, 0x22, 0x3A, 0x30, 0x2C, 0x22,
		 0x63, 0x6F, 0x6D, 0x70, 0x6F, 0x6E, 0x65, 0x6E, 0x74, 0x54, 0x79, 0x70, 0x65, 0x22, 0x3A, 0x35, 0x31,
		 0x32, 0x36, 0x2C, 0x22, 0x63, 0x6F, 0x75, 0x6E, 0x74, 0x22, 0x3A, 0x33, 0x2C, 0x22, 0x74, 0x79, 0x70,
		 0x65, 0x22, 0x3A, 0x22, 0x56, 0x45, 0x43, 0x33, 0x22, 0x7D, 0x2C, 0x7B, 0x22, 0x62, 0x75, 0x66, 0x66,
		 0x65, 0x72, 0x56, 0x69, 0x65, 0x77, 0x22, 0x3A, 0x31, 0x2C, 0x22, 0x63, 0x6F, 0x6D, 0x70, 0x6F, 0x6E,
		 0x65, 0x6E, 0x74, 0x54, 0x79, 0x70, 0x65, 0x22, 0x3A, 0x35, 0x31, 0x32, 0x36, 0x2C, 0x22, 0x63, 0x6F,
		 0x75, 0x6E, 0x74, 0x22, 0x3A, 0x33, 0x2C, 0x22, 0x74, 0x79, 0x70, 0x65, 0x22, 0x3A, 0x22, 0x56, 0x45,
		 0x43, 0x33, 0x22, 0x7D, 0x2C, 0x7B, 0x22, 0x62, 0x75, 0x66, 0x66, 0x65, 0x72, 0x56, 0x69, 0x65, 0x77,
		 0x22, 0x3A, 0x32, 0x2C, 0x22, 0x63, 0x6F, 0x6D, 0x70, 0x6F, 0x6E, 0x65, 0x6E, 0x74, 0x54, 0x79, 0x70,
		 0x65, 0x22, 0x3A, 0x35, 0x31, 0x32, 0x36, 0x2C, 0x22, 0x63, 0x6F, 0x75, 0x6E, 0x74, 0x22, 0x3A, 0x33,
		 0x2C, 0x22, 0x74, 0x79, 0x70, 0x65, 0x22, 0x3A, 0x22, 0x56, 0x45, 0x43, 0x32, 0x22, 0x7D, 0x2C, 0x7B,
		 0x22, 0x62, 0x75, 0x66, 0x66, 0x65, 0x72, 0x56, 0x69, 0x65, 0x77, 0x22, 0x3A, 0x33, 0x2C, 0x22, 0x63,
		 0x6F, 0x6D, 0x70, 0x6F, 0x6E, 0x65, 0x6E, 0x74, 0x54, 0x79, 0x70, 0x65, 0x22, 0x3A, 0x35, 0x31, 0x32,
		 0x33, 0x2C, 0x22, 0x63, 0x6F, 0x75, 0x6E, 0x74, 0x22, 0x3A, 0x33, 0x2C, 0x22, 0x74, 0x79, 0x70, 0x65,
		 0x22, 0x3A, 0x22, 0x53, 0x43, 0x41, 0x4C, 0x41, 0x52, 0x22, 0x7D, 0x5D, 0x2C, 0x22, 0x62, 0x75, 0x66,
		 0x66, 0x65, 0x72, 0x56, 0x69, 0x65, 0x77, 0x73, 0x22, 0x3A, 0x5B, 0x7B, 0x22, 0x62, 0x75, 0x66, 0x66,
		 0x65, 0x72, 0x22, 0x3A, 0x30, 0x2C, 0x22, 0x62, 0x79, 0x74, 0x65, 0x4F, 0x66, 0x66, 0x73, 0x65, 0x74,
		 0x22, 0x3A, 0x30, 0x2C, 0x22, 0x62, 0x79, 0x74, 0x65, 0x4C, 0x65, 0x6E, 0x67, 0x74, 0x68, 0x22, 0x3A,
		 0x33, 0x36, 0x7D, 0x2C, 0x7B, 0x22, 0x62, 0x75, 0x66, 0x66, 0x65, 0x72, 0x22, 0x3A, 0x30, 0x2C, 0x22,
		 0x62, 0x79, 0x74, 0x65, 0x4F, 0x66, 0x66, 0x73, 0x65, 0x74, 0x22, 0x3A, 0x33, 0x36, 0x2C, 0x22, 0x62,
		 0x79, 0x74, 0x65, 0x4C, 0x65, 0x6E, 0x67, 0x74, 0x68, 0x22, 0x3A, 0x33, 0x36, 0x7D, 0x2C, 0x7B, 0x22,
		 0x62, 0x75, 0x66, 0x66, 0x65, 0x72, 0x22, 0x3A, 0x30, 0x2C, 0x22, 0x62, 0x79, 0x74, 0x65, 0x4F, 0x66,
		 0x66, 0x73, 0x65, 0x74, 0x22, 0x3A, 0x37, 0x32, 0x2C, 0x22, 0x62, 0x79, 0x74, 0x65, 0x4C, 0x65, 0x6E,
		 0x67, 0x74, 0x68, 0x22, 0x3A, 0x32, 0x34, 0x7D, 0x2C, 0x7B, 0x22, 0x62, 0x75, 0x66, 0x66, 0x65, 0x72,
		 0x22, 0x3A, 0x30, 0x2C, 0x22, 0x62, 0x79, 0x74, 0x65, 0x4F, 0x66, 0x66, 0x73, 0x65, 0x74, 0x22, 0x3A,
		 0x39, 0x36, 0x2C, 0x22, 0x62, 0x79, 0x74, 0x65, 0x4C, 0x65, 0x6E, 0x67, 0x74, 0x68, 0x22, 0x3A, 0x36,
		 0x7D, 0x5D, 0x2C, 0x22, 0x62, 0x75, 0x66, 0x66, 0x65, 0x72, 0x73, 0x22, 0x3A, 0x5B, 0x7B, 0x22, 0x62,
		 0x79, 0x74, 0x65, 0x4C, 0x65, 0x6E, 0x67, 0x74, 0x68, 0x22, 0x3A, 0x31, 0x30, 0x34, 0x7D, 0x5D, 0x7D,
		 0x20, 0x20, 0x68, 0x00, 0x00, 0x00, 0x42, 0x49, 0x4E, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
		 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x3F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
		 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x3F, 0x00, 0x00, 0x00, 0x00, 0x00,
		 0x00, 0x80, 0x3F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x3F, 0x00, 0x00,
		 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x3F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
		 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x3F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
		 0x00, 0x00, 0x80, 0x3F, 0x00, 0x00, 0x01, 0x00, 0x02, 0x00, 0x00, 0x00}
	};

	constexpr std::array<uint8_t, 347> PMX_TRIANGLE{
		{0x50, 0x4D, 0x58, 0x20, 0x00, 0x00, 0x00, 0x40, 0x08, 0x00, 0x00, 0x02, 0x01, 0x01, 0x01, 0x01, 0x01,
		 0x0A, 0x00, 0x00, 0x00, 0x6D, 0x00, 0x6F, 0x00, 0x64, 0x00, 0x65, 0x00, 0x6C, 0x00, 0x0A, 0x00, 0x00,
		 0x00, 0x6D, 0x00, 0x6F, 0x00, 0x64, 0x00, 0x65, 0x00, 0x6C, 0x00, 0x0E, 0x00, 0x00, 0x00, 0x63, 0x00,
		 0x6F, 0x00, 0x6D, 0x00, 0x6D, 0x00, 0x65, 0x00, 0x6E, 0x00, 0x74, 0x00, 0x0E, 0x00, 0x00, 0x00, 0x63,
		 0x00, 0x6F, 0x00, 0x6D, 0x00, 0x6D, 0x00, 0x65, 0x00, 0x6E, 0x00, 0x74, 0x00, 0x03, 0x00, 0x00, 0x00,
		 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
		 0x00, 0x80, 0x3F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
		 0x00, 0x00, 0x80, 0x3F, 0x00, 0x00, 0x80, 0x3F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
		 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x3F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x3F, 0x00, 0x00,
		 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x3F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
		 0x00, 0x80, 0x3F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x3F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
		 0x00, 0x00, 0x00, 0x00, 0x80, 0x3F, 0x00, 0x00, 0x00, 0x00, 0x80, 0x3F, 0x03, 0x00, 0x00, 0x00, 0x00,
		 0x00, 0x01, 0x00, 0x02, 0x00, 0x01, 0x00, 0x00, 0x00, 0x18, 0x00, 0x00, 0x00, 0x74, 0x00, 0x65, 0x00,
		 0x78, 0x00, 0x5C, 0x00, 0x73, 0x00, 0x6B, 0x00, 0x69, 0x00, 0x6E, 0x00, 0x2E, 0x00, 0x70, 0x00, 0x6E,
		 0x00, 0x67, 0x00, 0x01, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x62, 0x00, 0x6F, 0x00, 0x64, 0x00,
		 0x79, 0x00, 0x08, 0x00, 0x00, 0x00, 0x62, 0x00, 0x6F, 0x00, 0x64, 0x00, 0x79, 0x00, 0xCD, 0xCC, 0x4C,
		 0x3F, 0x9A, 0x99, 0x19, 0x3F, 0xCD, 0xCC, 0xCC, 0x3E, 0x00, 0x00, 0x80, 0x3F, 0x00, 0x00, 0x00, 0x00,
		 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xA0, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00,
		 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
		 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x3F, 0x00, 0x00, 0x80, 0x3F, 0x00, 0xFF, 0x00, 0x01, 0x00, 0x00,
		 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00}
	};

	constexpr std::string_view OBJ_SQUARE =
		R"OBJ(# a square, two triangles, with a material and negative indices
v 0 0 0
v 1 0 0
v 1 0 1
v 0 0 1
vt 0 0
vt 1 0
vt 1 1
vt 0 1
vn 0 1 0
usemtl floor
f 1/1/1 4/4/1 3/3/1
f -4/-4/-1 -2/-2/-1 -3/-3/-1
)OBJ";

	std::span<const std::byte> Bytes(std::span<const uint8_t> raw) {
		return {reinterpret_cast<const std::byte *>(raw.data()), raw.size()};
	}

	std::span<const std::byte> Bytes(std::string_view text) {
		return {reinterpret_cast<const std::byte *>(text.data()), text.size()};
	}

	void AppendWord(std::vector<uint8_t> &bytes, uint32_t value) {
		for (uint32_t shift = 0; shift < 32; shift += 8) {
			bytes.push_back(static_cast<uint8_t>(value >> shift));
		}
	}

	void AppendFloat(std::vector<uint8_t> &bytes, float value) {
		uint32_t word = 0;
		std::memcpy(&word, &value, sizeof(float));
		AppendWord(bytes, word);
	}

	// A `.glb` of `document` and `binary`, each padded to four bytes.
	std::vector<uint8_t> Glb(std::string document, std::vector<uint8_t> binary) {
		while (document.size() % 4 != 0) {
			document.push_back(' ');
		}
		while (binary.size() % 4 != 0) {
			binary.push_back(0);
		}
		std::vector<uint8_t> glb;
		AppendWord(glb, 0x46546C67);
		AppendWord(glb, 2);
		AppendWord(glb, static_cast<uint32_t>(12 + 8 + document.size() + 8 + binary.size()));
		AppendWord(glb, static_cast<uint32_t>(document.size()));
		AppendWord(glb, 0x4E4F534A);
		glb.insert(glb.end(), document.begin(), document.end());
		AppendWord(glb, static_cast<uint32_t>(binary.size()));
		AppendWord(glb, 0x004E4942);
		glb.insert(glb.end(), binary.begin(), binary.end());
		return glb;
	}

	std::vector<uint8_t>
	SkinnedGlb(bool includeWeights = true, uint8_t firstJoint = 0, std::string_view skinJoints = "[1,2]") {
		std::vector<uint8_t> binary;
		for (const float value : std::array<float, 9>{0, 0, 0, 1, 0, 0, 0, 1, 0}) {
			AppendFloat(binary, value);
		}
		for (size_t vertex = 0; vertex < 3; vertex++) {
			binary.insert(binary.end(), {vertex == 0 ? firstJoint : uint8_t{0}, 1, 0, 0});
		}
		for (size_t vertex = 0; vertex < 3; vertex++) {
			for (const float weight : std::array<float, 4>{0.25f, 0.75f, 0.0f, 0.0f}) {
				AppendFloat(binary, weight);
			}
		}
		binary.insert(binary.end(), {0, 0, 1, 0, 2, 0});
		while (binary.size() % 4 != 0) {
			binary.push_back(0);
		}

		const std::string weightAttribute = includeWeights ? R"(,"WEIGHTS_0":2)" : "";
		std::string document = R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],)"
							   R"("nodes":[{"mesh":0,"skin":0},{},{}],"skins":[{"joints":)" +
							   std::string(skinJoints) +
							   R"(}],)"
							   R"("meshes":[{"primitives":[{"attributes":{"POSITION":0,"JOINTS_0":1)" +
							   weightAttribute +
							   R"(},"indices":3}]}],)"
							   R"("accessors":[)"
							   R"({"bufferView":0,"componentType":5126,"count":3,"type":"VEC3"},)"
							   R"({"bufferView":1,"componentType":5121,"count":3,"type":"VEC4"},)"
							   R"({"bufferView":2,"componentType":5126,"count":3,"type":"VEC4"},)"
							   R"({"bufferView":3,"componentType":5123,"count":3,"type":"SCALAR"}],)"
							   R"("bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":36},)"
							   R"({"buffer":0,"byteOffset":36,"byteLength":12},)"
							   R"({"buffer":0,"byteOffset":48,"byteLength":48},)"
							   R"({"buffer":0,"byteOffset":96,"byteLength":6}],)"
							   R"("buffers":[{"byteLength":104}]})";
		return Glb(document, binary);
	}

	// A triangle skinned to a two-joint chain whose skin lists the child
	// first, with names, rest translations and inverse bind matrices.
	std::vector<uint8_t> RiggedGlb() {
		std::vector<uint8_t> binary;
		for (const float value : std::array<float, 9>{0, 0, 0, 1, 0, 0, 0, 1, 0}) {
			AppendFloat(binary, value);
		}
		for (size_t vertex = 0; vertex < 3; vertex++) {
			binary.insert(binary.end(), {0, 1, 0, 0});
		}
		for (size_t vertex = 0; vertex < 3; vertex++) {
			for (const float weight : std::array<float, 4>{0.25f, 0.75f, 0.0f, 0.0f}) {
				AppendFloat(binary, weight);
			}
		}
		binary.insert(binary.end(), {0, 0, 1, 0, 2, 0, 0, 0});
		// Column-major inverse binds: Spine sits at y 1.5, Hips at y 1.
		for (const float y : {-1.5f, -1.0f}) {
			for (const float value : std::array<float, 16>{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, y, 0, 1}) {
				AppendFloat(binary, value);
			}
		}

		std::string document =
			R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0,1]}],)"
			R"("nodes":[{"mesh":0,"skin":0},{"name":"Hips","translation":[0,1,0],"children":[2]},)"
			R"({"name":"Spine","translation":[0,0.5,0]}],)"
			R"("skins":[{"joints":[2,1],"inverseBindMatrices":4}],)"
			R"("meshes":[{"primitives":[{"attributes":{"POSITION":0,"JOINTS_0":1,"WEIGHTS_0":2},"indices":3}]}],)"
			R"("accessors":[)"
			R"({"bufferView":0,"componentType":5126,"count":3,"type":"VEC3"},)"
			R"({"bufferView":1,"componentType":5121,"count":3,"type":"VEC4"},)"
			R"({"bufferView":2,"componentType":5126,"count":3,"type":"VEC4"},)"
			R"({"bufferView":3,"componentType":5123,"count":3,"type":"SCALAR"},)"
			R"({"bufferView":4,"componentType":5126,"count":2,"type":"MAT4"}],)"
			R"("bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":36},)"
			R"({"buffer":0,"byteOffset":36,"byteLength":12},)"
			R"({"buffer":0,"byteOffset":48,"byteLength":48},)"
			R"({"buffer":0,"byteOffset":96,"byteLength":6},)"
			R"({"buffer":0,"byteOffset":104,"byteLength":128}],)"
			R"("buffers":[{"byteLength":232}]})";
		return Glb(document, binary);
	}

	// The triangle and index streams every skin fixture below shares.
	void AppendTriangle(std::vector<uint8_t> &binary) {
		for (const float value : std::array<float, 9>{0, 0, 0, 1, 0, 0, 0, 1, 0}) {
			AppendFloat(binary, value);
		}
	}

	// Six flat joints and two influence sets: u8 joints with float weights,
	// then u16 joints with normalized u8 weights. Vertex 0 spreads a fifth of
	// its weight over set 0 and puts the rest on set 1's joints 4 and 5;
	// vertex 1 weights nothing; vertex 2 is all joint 2.
	std::vector<uint8_t> EightInfluenceGlb() {
		std::vector<uint8_t> binary;
		AppendTriangle(binary);
		binary.insert(binary.end(), {0, 1, 2, 3, 0, 0, 0, 0, 2, 0, 0, 0});
		for (const float weight : std::array<float, 12>{0.05f, 0.05f, 0.05f, 0.05f, 0, 0, 0, 0, 1, 0, 0, 0}) {
			AppendFloat(binary, weight);
		}
		for (const uint16_t joint : std::array<uint16_t, 12>{4, 5, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}) {
			binary.push_back(static_cast<uint8_t>(joint));
			binary.push_back(static_cast<uint8_t>(joint >> 8));
		}
		binary.insert(binary.end(), {128, 77, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0});
		binary.insert(binary.end(), {0, 0, 1, 0, 2, 0});

		const std::string document =
			R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],)"
			R"("nodes":[{"mesh":0,"skin":0},{},{},{},{},{},{}],"skins":[{"joints":[1,2,3,4,5,6]}],)"
			R"("meshes":[{"primitives":[{"attributes":{"POSITION":0,"JOINTS_0":1,"WEIGHTS_0":2,)"
			R"("JOINTS_1":3,"WEIGHTS_1":4},"indices":5}]}],)"
			R"("accessors":[)"
			R"({"bufferView":0,"componentType":5126,"count":3,"type":"VEC3"},)"
			R"({"bufferView":1,"componentType":5121,"count":3,"type":"VEC4"},)"
			R"({"bufferView":2,"componentType":5126,"count":3,"type":"VEC4"},)"
			R"({"bufferView":3,"componentType":5123,"count":3,"type":"VEC4"},)"
			R"({"bufferView":4,"componentType":5121,"normalized":true,"count":3,"type":"VEC4"},)"
			R"({"bufferView":5,"componentType":5123,"count":3,"type":"SCALAR"}],)"
			R"("bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":36},)"
			R"({"buffer":0,"byteOffset":36,"byteLength":12},)"
			R"({"buffer":0,"byteOffset":48,"byteLength":48},)"
			R"({"buffer":0,"byteOffset":96,"byteLength":24},)"
			R"({"buffer":0,"byteOffset":120,"byteLength":12},)"
			R"({"buffer":0,"byteOffset":132,"byteLength":6}],)"
			R"("buffers":[{"byteLength":140}]})";
		return Glb(document, binary);
	}

	// Hips and Spine under a non-joint Armature node turned upright about X
	// and scaled to centimetres, as an FBX-converted rig arrives. The inverse
	// binds are the exact inverses of the joints' scene transforms.
	std::vector<uint8_t> ArmatureGlb() {
		std::vector<uint8_t> binary;
		AppendTriangle(binary);
		binary.insert(binary.end(), {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0});
		for (size_t vertex = 0; vertex < 3; vertex++) {
			for (const float weight : std::array<float, 4>{1, 0, 0, 0}) {
				AppendFloat(binary, weight);
			}
		}
		binary.insert(binary.end(), {0, 0, 1, 0, 2, 0, 0, 0});
		// Column-major: 100 times the transposed turn, then the joint's
		// position brought back to the origin.
		for (const float y : {-100.0f, -150.0f}) {
			for (const float value :
				 std::array<float, 16>{100, 0, 0, 0, 0, 0, -100, 0, 0, 100, 0, 0, 0, y, 0, 1}) {
				AppendFloat(binary, value);
			}
		}

		const std::string document =
			R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0,1]}],)"
			R"("nodes":[{"mesh":0,"skin":0},)"
			R"({"name":"Armature","rotation":[0.70710678,0,0,0.70710678],"scale":[0.01,0.01,0.01],)"
			R"("children":[2]},)"
			R"({"name":"Hips","translation":[0,100,0],"children":[3]},)"
			R"({"name":"Spine","translation":[0,50,0]}],)"
			R"("skins":[{"joints":[2,3],"inverseBindMatrices":4}],)"
			R"("meshes":[{"primitives":[{"attributes":{"POSITION":0,"JOINTS_0":1,"WEIGHTS_0":2},"indices":3}]}],)"
			R"("accessors":[)"
			R"({"bufferView":0,"componentType":5126,"count":3,"type":"VEC3"},)"
			R"({"bufferView":1,"componentType":5121,"count":3,"type":"VEC4"},)"
			R"({"bufferView":2,"componentType":5126,"count":3,"type":"VEC4"},)"
			R"({"bufferView":3,"componentType":5123,"count":3,"type":"SCALAR"},)"
			R"({"bufferView":4,"componentType":5126,"count":2,"type":"MAT4"}],)"
			R"("bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":36},)"
			R"({"buffer":0,"byteOffset":36,"byteLength":12},)"
			R"({"buffer":0,"byteOffset":48,"byteLength":48},)"
			R"({"buffer":0,"byteOffset":96,"byteLength":6},)"
			R"({"buffer":0,"byteOffset":104,"byteLength":128}],)"
			R"("buffers":[{"byteLength":232}]})";
		return Glb(document, binary);
	}

	// A chain of 300 joints, each one unit above its parent, past the 256
	// slot palette. Only joints 0, 7, 150 and 299 carry weight.
	std::vector<uint8_t> LongChainGlb() {
		std::vector<uint8_t> binary;
		AppendTriangle(binary);
		for (const uint16_t joint : std::array<uint16_t, 12>{0, 0, 0, 0, 150, 0, 0, 0, 299, 7, 0, 0}) {
			binary.push_back(static_cast<uint8_t>(joint));
			binary.push_back(static_cast<uint8_t>(joint >> 8));
		}
		for (const float weight : std::array<float, 12>{1, 0, 0, 0, 1, 0, 0, 0, 0.5f, 0.5f, 0, 0}) {
			AppendFloat(binary, weight);
		}
		binary.insert(binary.end(), {0, 0, 1, 0, 2, 0});

		constexpr size_t JOINTS = 300;
		std::string nodes = R"({"mesh":0,"skin":0})";
		std::string joints;
		for (size_t joint = 0; joint < JOINTS; joint++) {
			nodes += R"(,{"name":"B)" + std::to_string(joint) + R"(","translation":[0,1,0])";
			if (joint + 1 < JOINTS) nodes += R"(,"children":[)" + std::to_string(joint + 2) + "]";
			nodes += "}";
			joints += (joint == 0 ? "" : ",") + std::to_string(joint + 1);
		}
		const std::string document =
			R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0,1]}],"nodes":[)" + nodes +
			R"(],"skins":[{"joints":[)" + joints + R"(]}],)" +
			R"("meshes":[{"primitives":[{"attributes":{"POSITION":0,"JOINTS_0":1,"WEIGHTS_0":2},"indices":3}]}],)"
			R"("accessors":[)"
			R"({"bufferView":0,"componentType":5126,"count":3,"type":"VEC3"},)"
			R"({"bufferView":1,"componentType":5123,"count":3,"type":"VEC4"},)"
			R"({"bufferView":2,"componentType":5126,"count":3,"type":"VEC4"},)"
			R"({"bufferView":3,"componentType":5123,"count":3,"type":"SCALAR"}],)"
			R"("bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":36},)"
			R"({"buffer":0,"byteOffset":36,"byteLength":24},)"
			R"({"buffer":0,"byteOffset":60,"byteLength":48},)"
			R"({"buffer":0,"byteOffset":108,"byteLength":6}],)"
			R"("buffers":[{"byteLength":116}]})";
		return Glb(document, binary);
	}

	ImportedModel Imported(std::string_view format, std::span<const std::byte> bytes) {
		ImportedModel model;
		std::string failure;
		REQUIRE(ReadModel(format, bytes, model, failure));
		CHECK(failure.empty());
		REQUIRE(model.Mesh.IsValid());
		return model;
	}

	// The face normal a triangle's winding implies, which is the thing a
	// mirrored import gets wrong.
	std::array<float, 3> FaceNormal(const engine::assets::MeshData &mesh, size_t triangle) {
		const float *a = mesh.Vertices[mesh.Indices[triangle * 3]].Position;
		const float *b = mesh.Vertices[mesh.Indices[triangle * 3 + 1]].Position;
		const float *c = mesh.Vertices[mesh.Indices[triangle * 3 + 2]].Position;

		const float first[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
		const float second[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
		return {
			first[1] * second[2] - first[2] * second[1],
			first[2] * second[0] - first[0] * second[2],
			first[0] * second[1] - first[1] * second[0],
		};
	}
}

TEST_CASE("a glb keeps its node transform, texture coordinates and material colour", "[bake][model]") {
	const ImportedModel model = Imported("a.glb", Bytes(GLB_TRIANGLE));

	REQUIRE(model.Mesh.Vertices.size() == 3);
	REQUIRE(model.Mesh.Indices.size() == 3);

	// The node turns ninety degrees about X, which sends (x, y, z) to
	// (x, -z, y). The third vertex was at (0, 0, 1) and lands at (0, -1, 0).
	CHECK(model.Mesh.Vertices[2].Position[0] == Approx(0.0f).margin(1e-5));
	CHECK(model.Mesh.Vertices[2].Position[1] == Approx(-1.0f).margin(1e-5));
	CHECK(model.Mesh.Vertices[2].Position[2] == Approx(0.0f).margin(1e-5));

	// And the normals turn with it: +Y becomes +Z.
	CHECK(model.Mesh.Vertices[0].Normal[1] == Approx(0.0f).margin(1e-5));
	CHECK(model.Mesh.Vertices[0].Normal[2] == Approx(1.0f).margin(1e-5));

	CHECK(model.Mesh.Vertices[1].TexCoord[0] == Approx(1.0f));
	CHECK(model.Mesh.Vertices[2].TexCoord[1] == Approx(1.0f));

	// The material becomes a submesh with its base colour.
	REQUIRE(model.Mesh.Submeshes.size() == 1);
	CHECK(model.Mesh.Submeshes[0].Material == "paint");
	CHECK(model.Mesh.Submeshes[0].IndexCount == 3);

	// Without this the fox imports as a uniformly tinted blob.
	CHECK(model.Mesh.Submeshes[0].BaseColour[0] == Approx(0.25f));
	CHECK(model.Mesh.Submeshes[0].BaseColour[1] == Approx(0.5f));
	CHECK(model.Mesh.Submeshes[0].BaseColour[2] == Approx(0.75f));
	CHECK(model.Mesh.Submeshes[0].BaseColour[3] == Approx(1.0f));
}

TEST_CASE("a glb keeps normalized skin influences", "[bake][model]") {
	const std::vector<uint8_t> glb = SkinnedGlb();
	const ImportedModel model = Imported("a.glb", Bytes(std::span(glb)));

	CHECK(model.Mesh.JointCount == 2);
	REQUIRE(model.Mesh.Vertices.size() == 3);
	CHECK(model.Mesh.Vertices[0].Joints[0] == 0);
	CHECK(model.Mesh.Vertices[0].Joints[1] == 1);
	CHECK(model.Mesh.Vertices[0].Weights[0] == 16384);
	CHECK(model.Mesh.Vertices[0].Weights[1] == 49151);
}

TEST_CASE("a glb skeleton imports parent first and survives the mesh format", "[bake][model]") {
	const std::vector<uint8_t> glb = RiggedGlb();
	const ImportedModel model = Imported("a.glb", Bytes(std::span(glb)));
	REQUIRE(model.Mesh.Skeleton.size() == 2);
	CHECK(model.Mesh.Skeleton[0].Name == "Hips");
	CHECK(model.Mesh.Skeleton[0].Parent == engine::assets::MeshJoint::NO_PARENT);
	CHECK(model.Mesh.Skeleton[0].Rest.Position.Y == Approx(1.0f));
	CHECK(model.Mesh.Skeleton[0].InverseBind.Position.Y == Approx(-1.0f));
	CHECK(model.Mesh.Skeleton[1].Name == "Spine");
	CHECK(model.Mesh.Skeleton[1].Parent == 0);
	CHECK(model.Mesh.Skeleton[1].Rest.Position.Y == Approx(0.5f));
	CHECK(model.Mesh.Skeleton[1].InverseBind.Position.Y == Approx(-1.5f));
	// The vertex slots follow the reorder: the file's slot 0 was Spine.
	CHECK(model.Mesh.Vertices[0].Joints[0] == 1);
	CHECK(model.Mesh.Vertices[0].Joints[1] == 0);
	CHECK(model.Mesh.Vertices[0].Weights[1] == 49151);

	engine::core::ByteWriter writer;
	REQUIRE(engine::assets::Mesh::Write(writer, model.Mesh));
	engine::core::ByteReader reader(writer.Bytes());
	engine::assets::MeshData read;
	REQUIRE(engine::assets::Mesh::Read(reader, read));
	REQUIRE(read.Skeleton.size() == 2);
	CHECK(read.Skeleton[1].Name == "Spine");
	CHECK(read.Skeleton[1].Parent == 0);
	CHECK(read.Skeleton[1].InverseBind.Position.Y == Approx(-1.5f));
}

namespace {
	// A triangle under a node scaled by two, with a dense target and a sparse
	// one that has no buffer view behind it. `sparseIndex` is the vertex the
	// sparse target moves.
	std::vector<uint8_t> MorphedGlb(uint8_t sparseIndex, std::string_view sparseCount = "1") {
		std::vector<uint8_t> binary;
		AppendTriangle(binary);
		for (size_t vertex = 0; vertex < 3; vertex++) {
			for (const float value : {0.0f, 0.0f, 1.0f})
				AppendFloat(binary, value);
		}
		for (const float value : std::array<float, 9>{0, 0, 0, 0, 0, 0.5f, 0, 0, 0})
			AppendFloat(binary, value);
		for (const float value : std::array<float, 9>{0, 0, 0, 0, 1, 0, 0, 0, 0})
			AppendFloat(binary, value);
		binary.insert(binary.end(), {sparseIndex, 0, 0, 0});
		for (const float value : {0.0f, -1.0f, 0.0f})
			AppendFloat(binary, value);
		const std::string document =
			R"({"asset":{"version":"2.0"},"nodes":[{"mesh":0,"scale":[2,2,2]}],)"
			R"("meshes":[{"extras":{"targetNames":["smile",""]},"weights":[0.5,0],)"
			R"("primitives":[{"attributes":{"POSITION":0,"NORMAL":1},)"
			R"("targets":[{"POSITION":2,"NORMAL":3},{"POSITION":4}]}]}],)"
			R"("accessors":[)"
			R"({"bufferView":0,"componentType":5126,"count":3,"type":"VEC3"},)"
			R"({"bufferView":1,"componentType":5126,"count":3,"type":"VEC3"},)"
			R"({"bufferView":2,"componentType":5126,"count":3,"type":"VEC3"},)"
			R"({"bufferView":3,"componentType":5126,"count":3,"type":"VEC3"},)"
			R"({"componentType":5126,"count":3,"type":"VEC3","sparse":{"count":)" +
			std::string(sparseCount) +
			R"(,"indices":{"bufferView":4,"componentType":5121},"values":{"bufferView":5}}}],)"
			R"("bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":36},)"
			R"({"buffer":0,"byteOffset":36,"byteLength":36},)"
			R"({"buffer":0,"byteOffset":72,"byteLength":36},)"
			R"({"buffer":0,"byteOffset":108,"byteLength":36},)"
			R"({"buffer":0,"byteOffset":144,"byteLength":4},)"
			R"({"buffer":0,"byteOffset":148,"byteLength":12}],)"
			R"("buffers":[{"byteLength":160}]})";
		return Glb(document, binary);
	}
}

TEST_CASE("glb morph targets import dense and sparse, and follow the bake", "[bake][model]") {
	const std::vector<uint8_t> glb = MorphedGlb(2);
	ImportedModel model = Imported("a.glb", Bytes(std::span(glb)));
	REQUIRE(model.Mesh.Morphs.size() == 2);

	const auto &smile = model.Mesh.Morphs[0];
	CHECK(smile.Name == "smile");
	CHECK(smile.DefaultWeight == 0.5f);
	REQUIRE(smile.Deltas.size() == 1);
	CHECK(smile.Deltas[0].Vertex == 1);
	// The node's scale reaches the displacement but not its direction.
	CHECK(smile.Deltas[0].Position[2] == Approx(1.0f));
	// (0, 1, 1) normalised, less the base (0, 0, 1).
	CHECK(smile.Deltas[0].Normal[1] == Approx(std::sqrt(0.5f)));
	CHECK(smile.Deltas[0].Normal[2] == Approx(std::sqrt(0.5f) - 1.0f));

	// The file rests half smiling: vertex 1 at z 0, moved by half of 1.
	CHECK(model.Mesh.Vertices[1].Position[2] == Approx(0.5f));

	const auto &unnamed = model.Mesh.Morphs[1];
	CHECK(unnamed.Name == "morph1");
	REQUIRE(unnamed.Deltas.size() == 1);
	CHECK(unnamed.Deltas[0].Vertex == 2);
	CHECK(unnamed.Deltas[0].Position[1] == Approx(-2.0f));

	// Fitting halves the longest side, 2, so the displacement halves with it.
	REQUIRE(FitMesh(model.Mesh, 1.0f));
	CHECK(model.Mesh.Morphs[1].Deltas[0].Position[1] == Approx(-1.0f));

	// Smoothing turns the faces beside a moved vertex too.
	SmoothNormals(model.Mesh);
	CHECK(model.Mesh.IsValid());
	CHECK(model.Mesh.Morphs[0].Deltas.size() == 3);

	const auto refusal = [](const std::vector<uint8_t> &bytes) {
		ImportedModel out;
		std::string failure;
		CHECK_FALSE(ReadModel("a.glb", Bytes(std::span(bytes)), out, failure));
		return failure;
	};
	CHECK(refusal(MorphedGlb(3)).find("past its accessor") != std::string::npos);
	CHECK(refusal(MorphedGlb(2, "4")).find("past its accessor") != std::string::npos);
	CHECK(refusal(MorphedGlb(2, "3")).find("past the end") != std::string::npos);
}

namespace {
	// Two triangles over one base64 buffer. The two materials share a name, and
	// the second names its image twice and an extension or two.
	std::string DressedGltf() {
		std::vector<uint8_t> binary;
		AppendTriangle(binary);
		const std::string buffer = engine::core::EncodeBase64(std::as_bytes(std::span(binary)));
		const auto primitive = [](const char *material) {
			return std::string(R"({"attributes":{"POSITION":0},"material":)") + material + "}";
		};
		return R"({"asset":{"version":"2.0"},"nodes":[{"mesh":0}],"meshes":[{"name":"crate","primitives":[)" +
			   primitive("0") + "," + primitive("1") + "," + primitive("0") + "," + primitive("2") +
			   R"(,{"mode":1,"attributes":{"POSITION":0}}]}],"materials":[)"
			   R"({"name":"wood"},)"
			   R"({"name":"wood","pbrMetallicRoughness":{"baseColorFactor":[0.5,1,1,1],"metallicFactor":0.25,)"
			   R"("baseColorTexture":{"index":0},"metallicRoughnessTexture":{"index":1}},)"
			   R"("occlusionTexture":{"index":1,"strength":0.5},"normalTexture":{"index":2,"texCoord":1},)"
			   R"("emissiveFactor":[1,0.5,0],"emissiveTexture":{"index":0},"alphaMode":"MASK",)"
			   R"("extensions":{"KHR_materials_emissive_strength":{"emissiveStrength":2},)"
			   R"("KHR_materials_ior":{"ior":1.33},"KHR_materials_transmission":{"transmissionFactor":0.75},)"
			   R"("KHR_materials_diffuse_transmission":{"diffuseTransmissionFactor":0.5,)"
			   R"("diffuseTransmissionTexture":{"index":1}}}},)"
			   R"({"emissiveTexture":{"index":0}}],)"
			   R"("textures":[{"source":0},{"source":1},{"source":2}],)"
			   R"("images":[{"uri":"maps/old%20wood.png"},{"name":"surface","uri":"data:image/png;base64,AAEC"},)"
			   R"({"name":"surface","bufferView":0}],)"
			   R"("accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3"}],)"
			   R"("bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":36}],)"
			   R"("buffers":[{"byteLength":36,"uri":"data:application/octet-stream;base64,)" +
			   buffer + R"("}]})";
	}
}

TEST_CASE("glTF materials come across whole, each under a name of its own", "[bake][model]") {
	const std::string document = DressedGltf();
	const ImportedModel model = Imported("crate.gltf", Bytes(std::string_view(document)));
	REQUIRE(model.Materials.size() == 3);
	REQUIRE(model.Mesh.Submeshes.size() == 4);
	CHECK(model.Mesh.Submeshes[0].Material == "wood");
	CHECK(model.Mesh.Submeshes[1].Material == "wood-2");
	CHECK(model.Mesh.Submeshes[2].Material == "wood");
	CHECK(model.Mesh.Submeshes[3].Material == "material2");
	CHECK(model.Mesh.Submeshes[1].Texture == "maps/old wood.png");
	CHECK(model.Mesh.Submeshes[1].BaseColour[0] == 0.5f);

	// What the format says when a file does not.
	CHECK(model.Materials[0].MetalnessFactor == 1.0f);
	CHECK(model.Materials[0].RoughnessFactor == 1.0f);

	const auto &dressed = model.Materials[1];
	CHECK(dressed.BaseColourMap == "maps/old wood.png");
	CHECK(dressed.MetalnessFactor == 0.25f);
	CHECK(dressed.Roughness.Image == "surface");
	CHECK(dressed.Roughness.Channel == 1);
	CHECK(dressed.Metalness.Image == "surface");
	CHECK(dressed.Metalness.Channel == 2);
	CHECK(dressed.Occlusion.Image == "surface");
	CHECK(dressed.Occlusion.Channel == 0);
	// Two images called the same thing stay two images.
	CHECK(dressed.NormalMap == "surface-2");
	CHECK(dressed.Emissive[0] == 2.0f);
	CHECK(dressed.Emissive[1] == 1.0f);
	CHECK(dressed.EmissiveMap == "maps/old wood.png");
	CHECK(dressed.IndexOfRefraction == 1.33f);
	CHECK(dressed.Transmission == 0.75f);
	CHECK(dressed.DiffuseTransmission == 0.5f);
	CHECK(dressed.DiffuseTransmissionMap.Image == "surface");
	CHECK(dressed.DiffuseTransmissionMap.Channel == 3);
	CHECK(dressed.Alpha == engine::bake::ImportedAlpha::Cutout);
	// A black factor switches its map off.
	CHECK(model.Materials[2].EmissiveMap.empty());

	REQUIRE(model.Embedded.size() == 2);
	CHECK(model.Embedded[0].Name == "surface");
	CHECK(model.Embedded[0].Bytes == std::vector<std::byte>{std::byte{0}, std::byte{1}, std::byte{2}});
	CHECK(model.Embedded[1].Bytes.size() == 36);
	CHECK(model.Textures == std::vector<std::string>{"maps/old wood.png"});

	const auto said = [&model](std::string_view node, std::string_view reason) {
		return std::any_of(model.Notes.begin(), model.Notes.end(), [&](const auto &note) {
			return note.Node == node && note.Reason.find(reason) != std::string::npos;
		});
	};
	CHECK(said("wood-2", "occlusion map has a strength"));
	CHECK(said("wood-2", "second set of coordinates"));
	CHECK(said("crate", "primitive 4 is mode 1"));
	CHECK(model.Notes.size() == 3);
}

TEST_CASE("a damaged glTF material refuses, or imports valid geometry", "[bake][model]") {
	const std::string document = DressedGltf();
	const auto read = [](std::span<const std::byte> bytes) {
		ImportedModel model;
		std::string failure;
		if (ReadModel("crate.gltf", bytes, model, failure))
			CHECK(model.Mesh.IsValid());
		else
			CHECK_FALSE(failure.empty());
	};
	engine::bake::testing::Corrupt(Bytes(std::string_view(document)), 4'000, read);

	// Noise mostly breaks the JSON. These keep it well formed and reach the
	// indices, sizes and offsets behind it.
	for (size_t at = 0; at < document.size(); at++) {
		if (document[at] < '0' || document[at] > '9') continue;
		for (const std::string_view number :
			 {"9", "-1", "4294967296", "18446744073709551615", "\"x\"", "[]"}) {
			std::string damaged = document;
			damaged.replace(at, 1, number);
			read(Bytes(std::string_view(damaged)));
		}
	}
}

TEST_CASE("malformed glb skin influences are refused", "[bake][model]") {
	SECTION("the weight attribute is missing") {
		const std::vector<uint8_t> glb = SkinnedGlb(false);
		ImportedModel model;
		std::string failure;
		CHECK_FALSE(ReadModel("a.glb", Bytes(std::span(glb)), model, failure));
		CHECK(failure.find("matching JOINTS_0 and WEIGHTS_0") != std::string::npos);
	}

	SECTION("a joint is outside the skin palette") {
		const std::vector<uint8_t> glb = SkinnedGlb(true, 2);
		ImportedModel model;
		std::string failure;
		CHECK_FALSE(ReadModel("a.glb", Bytes(std::span(glb)), model, failure));
		CHECK(failure.find("outside the skin palette") != std::string::npos);
	}

	SECTION("a skin joint is not a node index") {
		const std::vector<uint8_t> glb = SkinnedGlb(true, 0, R"([1,"Hips"])");
		ImportedModel model;
		std::string failure;
		CHECK_FALSE(ReadModel("a.glb", Bytes(std::span(glb)), model, failure));
		CHECK(failure.find("wrong type") != std::string::npos);
	}
}

TEST_CASE(
	"a glb skin keeps the four heaviest of eight influences and leaves an unweighted vertex unskinned",
	"[bake][model]"
) {
	const std::vector<uint8_t> glb = EightInfluenceGlb();
	const ImportedModel model = Imported("a.glb", Bytes(std::span(glb)));
	CHECK(model.Mesh.JointCount == 6);
	REQUIRE(model.Mesh.Vertices.size() == 3);

	// 128/255 and 77/255 from set 1 and the first two of set 0's equal
	// twentieths, in file order, renormalized over what was kept.
	const MeshVertex &spread = model.Mesh.Vertices[0];
	const double kept = 128.0 / 255.0 + 77.0 / 255.0 + 0.1;
	CHECK(spread.Joints[0] == 0);
	CHECK(spread.Joints[1] == 1);
	CHECK(spread.Joints[2] == 4);
	CHECK(spread.Joints[3] == 5);
	CHECK(spread.Weights[2] == Approx(128.0 / 255.0 / kept * 65535.0).margin(2));
	CHECK(spread.Weights[3] == Approx(77.0 / 255.0 / kept * 65535.0).margin(2));
	CHECK(spread.Weights[0] + spread.Weights[1] + spread.Weights[2] + spread.Weights[3] == 65535);

	const MeshVertex &unweighted = model.Mesh.Vertices[1];
	CHECK(unweighted.Weights[0] + unweighted.Weights[1] + unweighted.Weights[2] + unweighted.Weights[3] == 0);

	CHECK(model.Mesh.Vertices[2].Joints[0] == 2);
	CHECK(model.Mesh.Vertices[2].Weights[0] == 65535);
}

TEST_CASE(
	"a glb skeleton under a turned, scaled armature node binds the mesh where it lies", "[bake][model]"
) {
	const std::vector<uint8_t> glb = ArmatureGlb();
	const ImportedModel model = Imported("a.glb", Bytes(std::span(glb)));
	REQUIRE(model.Mesh.Skeleton.size() == 2);
	const auto &hips = model.Mesh.Skeleton[0];
	const auto &spine = model.Mesh.Skeleton[1];

	// The armature's turn and centimetres are in the root's rest frame.
	CHECK(hips.Rest.Position.Y == Approx(0.0f).margin(1e-4f));
	CHECK(hips.Rest.Position.Z == Approx(1.0f));
	CHECK(hips.Rest.UpVector().Z == Approx(1.0f));
	CHECK(spine.Rest.Position.Y == Approx(0.5f));

	// At rest every palette entry is the identity, so the mesh is drawn
	// exactly where its vertices say.
	const engine::core::CFrame worlds[2] = {hips.Rest, hips.Rest * spine.Rest};
	const engine::core::Vector3 probe(1, 2, 3);
	for (size_t joint = 0; joint < 2; joint++) {
		const engine::core::Vector3 moved =
			(worlds[joint] * model.Mesh.Skeleton[joint].InverseBind).PointToWorldSpace(probe);
		CHECK(moved.X == Approx(probe.X).margin(1e-3f));
		CHECK(moved.Y == Approx(probe.Y).margin(1e-3f));
		CHECK(moved.Z == Approx(probe.Z).margin(1e-3f));
	}
}

TEST_CASE("a glb skin past the palette ceiling keeps the joints a vertex weights", "[bake][model]") {
	const std::vector<uint8_t> glb = LongChainGlb();
	const ImportedModel model = Imported("a.glb", Bytes(std::span(glb)));
	REQUIRE(model.Mesh.JointCount == 4);
	REQUIRE(model.Mesh.Skeleton.size() == 4);
	CHECK(model.Mesh.Skeleton[0].Name == "B0");
	CHECK(model.Mesh.Skeleton[1].Name == "B7");
	CHECK(model.Mesh.Skeleton[2].Name == "B150");
	CHECK(model.Mesh.Skeleton[3].Name == "B299");
	CHECK(model.Mesh.Skeleton[0].Parent == engine::assets::MeshJoint::NO_PARENT);
	CHECK(model.Mesh.Skeleton[3].Parent == 2);
	// The joints left out between two kept ones fold into the child's rest.
	CHECK(model.Mesh.Skeleton[2].Rest.Position.Y == Approx(143.0f));
	CHECK(model.Mesh.Vertices[1].Joints[0] == 2);
	CHECK(model.Mesh.Vertices[2].Joints[0] == 3);
	CHECK(model.Mesh.Vertices[2].Joints[1] == 1);
}

TEST_CASE("a pmx is mirrored into a right-handed space and rewound", "[bake][model]") {
	const ImportedModel model = Imported("a.pmx", Bytes(PMX_TRIANGLE));

	REQUIRE(model.Mesh.Vertices.size() == 3);

	// Z is negated, so the vertex written at (0, 0, 1) arrives at (0, 0, -1).
	CHECK(model.Mesh.Vertices[2].Position[2] == Approx(-1.0f));

	// **And the winding is reversed to match the mirror.** As written, corners
	// 0-1-2 over (0,0,0), (1,0,0), (0,0,1) give a face normal of -Y. Mirroring
	// Z alone turns that into +Y - every face of the model pointing inwards,
	// which renders as a model you can only see from inside - so reversing the
	// corners has to put it back to -Y.
	const std::array<float, 3> normal = FaceNormal(model.Mesh, 0);
	CHECK(normal[1] < 0.0f);
}

TEST_CASE("a pmx's utf-16 texture paths survive as utf-8", "[bake][model]") {
	const ImportedModel model = Imported("a.pmx", Bytes(PMX_TRIANGLE));

	// Backslashes become forward slashes, because PMX is a Windows format and
	// every path in one is spelled the Windows way.
	REQUIRE(model.Textures.size() == 1);
	CHECK(model.Textures[0] == "tex/skin.png");

	REQUIRE(model.Mesh.Submeshes.size() == 1);
	CHECK(model.Mesh.Submeshes[0].Material == "body");
	CHECK(model.Mesh.Submeshes[0].Texture == "tex/skin.png");
	CHECK(model.Mesh.Submeshes[0].BaseColour[0] == Approx(0.8f));
}

TEST_CASE("an obj resolves negative indices from where they are", "[bake][model]") {
	const ImportedModel model = Imported("a.obj", Bytes(OBJ_SQUARE));

	REQUIRE(model.Mesh.Indices.size() == 6);

	// Both triangles face +Y. Read as positive indices the second one would
	// name vertices 4, 2 and 1 - still a triangle, and the wrong one.
	CHECK(FaceNormal(model.Mesh, 0)[1] > 0.0f);
	CHECK(FaceNormal(model.Mesh, 1)[1] > 0.0f);

	// Four corners, not six. The two faces share two of them and spell one pair
	// positively and the other negatively, so a cache keyed on what was written
	// rather than on what it resolves to emits the shared corners twice.
	CHECK(model.Mesh.Vertices.size() == 4);

	REQUIRE(model.Mesh.Submeshes.size() == 1);
	CHECK(model.Mesh.Submeshes[0].Material == "floor");
	CHECK(model.Mesh.Submeshes[0].IndexCount == 6);
}

TEST_CASE("an obj's v runs down the image", "[bake][model]") {
	const ImportedModel model = Imported("a.obj", Bytes(OBJ_SQUARE));

	// The file says (0, 1) for the fourth corner and OBJ's v runs up, so the
	// engine's convention makes it (0, 0). A renderer that flipped instead
	// would flip the formats that were already right.
	bool found = false;
	for (const MeshVertex &vertex : model.Mesh.Vertices) {
		if (vertex.TexCoord[0] == Approx(0.0f) && vertex.TexCoord[1] == Approx(0.0f)) {
			found = true;
		}
	}
	CHECK(found);
}

TEST_CASE("a truncated model is refused at every length", "[bake][model]") {
	// Unlike an image, there is no partial model worth keeping: a mesh missing
	// its faces is not a shorter mesh, it is nothing.
	for (size_t length = 0; length < GLB_TRIANGLE.size(); length++) {
		ImportedModel model;
		std::string failure;
		if (ReadModel("a.glb", Bytes(std::span(GLB_TRIANGLE.data(), length)), model, failure)) {
			// A GLB whose binary chunk is intact and whose JSON says less is
			// still a whole mesh; what must not happen is invalid geometry.
			CHECK(model.Mesh.IsValid());
		} else {
			CHECK(model.Mesh.Vertices.empty());
			CHECK_FALSE(failure.empty());
		}
	}

	for (size_t length = 0; length < PMX_TRIANGLE.size(); length++) {
		ImportedModel model;
		std::string failure;
		if (!ReadModel("a.pmx", Bytes(std::span(PMX_TRIANGLE.data(), length)), model, failure)) {
			CHECK(model.Mesh.Vertices.empty());
			CHECK_FALSE(failure.empty());
		}
	}
}

TEST_CASE("a glb that lies about its offsets or nests deep reads nothing outside", "[bake][model]") {
	// The offsets are 64 bit in the file, so a sum of two can wrap to a small
	// one. Empty means the model imported.
	const auto refusal = [](std::string_view view, std::string_view accessor) {
		std::vector<uint8_t> binary;
		AppendTriangle(binary);
		const std::string document = R"({"asset":{"version":"2.0"},"nodes":[{"mesh":0}],)"
									 R"("meshes":[{"primitives":[{"attributes":{"POSITION":0}}]}],)"
									 R"("accessors":[{"bufferView":0,"componentType":5126,)" +
									 std::string(accessor) + R"(}],"bufferViews":[{"buffer":0,)" +
									 std::string(view) + R"(}],"buffers":[{"byteLength":36}]})";
		const std::vector<uint8_t> glb = Glb(document, binary);
		ImportedModel model;
		std::string failure;
		return ReadModel("a.glb", Bytes(std::span(glb)), model, failure) ? std::string() : failure;
	};
	constexpr std::string_view VIEW = R"("byteOffset":0,"byteLength":36)";
	constexpr std::string_view TRIANGLE = R"("count":3,"type":"VEC3")";
	CHECK(refusal(VIEW, TRIANGLE).empty());

	const std::string wrapped[] = {
		// The view: offset + length wraps to 36.
		refusal(R"("byteOffset":18446744073709547520,"byteLength":4132)", TRIANGLE),
		// The accessor: offset + 2 strides + one element wraps to 20.
		refusal(VIEW, R"("byteOffset":18446744073709551600,"count":3,"type":"VEC3")"),
		// The stride: twice 2^63 wraps to zero.
		refusal(R"("byteOffset":0,"byteLength":36,"byteStride":9223372036854775808)", TRIANGLE),
	};
	for (const std::string &failure : wrapped) {
		CHECK(failure.find("past the end") != std::string::npos);
	}
	// A position of one component, whose second and third lie past it.
	CHECK(refusal(VIEW, R"("count":9,"type":"SCALAR")").find("too few components") != std::string::npos);

	// A mesh under a skin whose primitive names no joints or weights at all.
	{
		std::vector<uint8_t> binary;
		AppendTriangle(binary);
		const std::vector<uint8_t> glb =
			Glb(R"({"asset":{"version":"2.0"},"nodes":[{"mesh":0,"skin":0}],"skins":[{"joints":[0]}],)"
				R"("meshes":[{"primitives":[{"attributes":{"POSITION":0}}]}],)"
				R"("accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3"}],)"
				R"("bufferViews":[{"buffer":0,"byteLength":36}],"buffers":[{"byteLength":36}]})",
				binary);
		ImportedModel model;
		std::string failure;
		CHECK_FALSE(ReadModel("a.glb", Bytes(std::span(glb)), model, failure));
		CHECK(failure.find("JOINTS_0") != std::string::npos);
	}

	// A chain with the mesh at the end, deeper than any thread's stack.
	constexpr size_t DEPTH = 300'000;
	std::string nodes;
	for (size_t node = 0; node + 1 < DEPTH; node++) {
		nodes += R"({"children":[)" + std::to_string(node + 1) + "]},";
	}
	std::vector<uint8_t> binary;
	AppendTriangle(binary);
	const std::string document =
		R"({"asset":{"version":"2.0"},"scenes":[{"nodes":[0]}],"nodes":[)" + nodes +
		R"({"mesh":0}],"meshes":[{"primitives":[{"attributes":{"POSITION":0}}]}],)"
		R"("accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3"}],)"
		R"("bufferViews":[{"buffer":0,"byteLength":36}],"buffers":[{"byteLength":36}]})";
	const std::vector<uint8_t> glb = Glb(document, binary);
	CHECK(Imported("a.glb", Bytes(std::span(glb))).Mesh.Vertices.size() == 3);
}

TEST_CASE("a mutated model is refused or imports as valid geometry", "[bake][model]") {
	// A fixed seed, so a failure replays. Two bytes change at a time: one lie
	// about a count and one about where it points.
	const std::vector<uint8_t> rigged = RiggedGlb();
	const std::vector<uint8_t> object(OBJ_SQUARE.begin(), OBJ_SQUARE.end());
	const std::pair<std::string_view, std::span<const uint8_t>> fixtures[] = {
		{"a.glb", GLB_TRIANGLE},
		{"a.glb", rigged},
		{"a.pmx", PMX_TRIANGLE},
		{"a.obj", object},
	};
	std::minstd_rand random(20260721);
	for (const auto &[format, fixture] : fixtures) {
		size_t broken = 0;
		for (size_t round = 0; round < 4000; round++) {
			std::vector<uint8_t> bytes(fixture.begin(), fixture.end());
			for (size_t change = 0; change < 2; change++) {
				bytes[random() % bytes.size()] = static_cast<uint8_t>(random());
			}
			ImportedModel model;
			std::string failure;
			const bool sound = ReadModel(format, Bytes(std::span(bytes)), model, failure)
								   ? model.Mesh.IsValid()
								   : !failure.empty();
			broken += sound ? 0 : 1;
		}
		CHECK(broken == 0);
	}
}

TEST_CASE("a refused model leaves a prior import untouched", "[bake][model]") {
	// A publisher can reuse one result while trying several formats. A failed
	// candidate must not replace the last usable mesh with half-decoded data.
	for (const std::string_view format : {"a.glb", "a.obj", "a.pmx"}) {
		ImportedModel model = Imported("a.pmx", Bytes(PMX_TRIANGLE));
		model.Embedded.push_back({"keep.png", {std::byte{0x4B}}});

		const uint16_t jointCount = model.Mesh.JointCount;
		const size_t vertexCount = model.Mesh.Vertices.size();
		const size_t indexCount = model.Mesh.Indices.size();
		const size_t submeshCount = model.Mesh.Submeshes.size();
		const MeshVertex firstVertex = model.Mesh.Vertices.front();
		const std::vector<std::string> textures = model.Textures;
		const std::string materialLibrary = model.MaterialLibrary;

		std::string failure;
		CHECK_FALSE(ReadModel(format, Bytes("not a model"), model, failure));
		CHECK_FALSE(failure.empty());
		CHECK(model.Mesh.JointCount == jointCount);
		CHECK(model.Mesh.Vertices.size() == vertexCount);
		CHECK(model.Mesh.Indices.size() == indexCount);
		CHECK(model.Mesh.Submeshes.size() == submeshCount);
		CHECK(model.Mesh.Vertices.front().Position[0] == firstVertex.Position[0]);
		CHECK(model.Textures == textures);
		CHECK(model.MaterialLibrary == materialLibrary);
		REQUIRE(model.Embedded.size() == 1);
		CHECK(model.Embedded[0].Name == "keep.png");
		CHECK(model.Embedded[0].Bytes == std::vector<std::byte>{std::byte{0x4B}});
	}
}

TEST_CASE("a glTF joined with its buffer files is the model one file holds", "[bake][model]") {
	std::vector<uint8_t> triangle;
	AppendTriangle(triangle);
	// The first buffer is three bytes, so the second starts off alignment unless
	// the join pads it.
	const std::string document =
		R"({"asset":{"version":"2.0"},"nodes":[{"mesh":0}],)"
		R"("meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":1}]}],)"
		R"("accessors":[{"bufferView":1,"componentType":5126,"count":3,"type":"VEC3"},)"
		R"({"bufferView":0,"componentType":5121,"count":3,"type":"SCALAR"}],)"
		R"("bufferViews":[{"buffer":0,"byteLength":3},{"buffer":1,"byteOffset":4,"byteLength":36}],)"
		R"("buffers":[{"byteLength":3,"uri":"data:;base64,AgEA"},{"byteLength":40,"uri":"my%20crate.bin"}]})";
	std::vector<std::string> asked;
	size_t size = 40;
	const auto beside = [&](const std::string &uri, std::vector<std::byte> &out) {
		asked.push_back(uri);
		out.assign(4, std::byte{0});
		const auto bytes = std::as_bytes(std::span(triangle));
		out.insert(out.end(), bytes.begin(), bytes.end());
		out.resize(size);
		return true;
	};
	std::vector<std::byte> packed;
	std::string failure;
	REQUIRE(engine::bake::PackGltf(Bytes(std::string_view(document)), beside, packed, failure));
	CHECK(asked == std::vector<std::string>{"my crate.bin"});
	const ImportedModel model = Imported("crate.glb", packed);
	CHECK(model.Mesh.Indices == std::vector<uint32_t>{2, 1, 0});
	CHECK(model.Mesh.Vertices.size() == 3);

	size = 39;
	CHECK_FALSE(engine::bake::PackGltf(Bytes(std::string_view(document)), beside, packed, failure));
	CHECK(failure.find("shorter") != std::string::npos);
	const auto nobody = [](const std::string &, std::vector<std::byte> &) { return false; };
	CHECK_FALSE(engine::bake::PackGltf(Bytes(std::string_view(document)), nobody, packed, failure));
	CHECK(failure.find("my%20crate.bin") != std::string::npos);
	CHECK(packed.empty());

	// Whole already, so there is nothing to join and nobody is asked.
	CHECK(engine::bake::PackGltf(Bytes(GLB_TRIANGLE), nobody, packed, failure));
	const std::string dressed = DressedGltf();
	CHECK(engine::bake::PackGltf(Bytes(std::string_view(dressed)), nobody, packed, failure));
	CHECK(packed.empty());
	engine::bake::testing::Corrupt(
		Bytes(std::string_view(document)), 2'000, [&](std::span<const std::byte> bytes) {
			size = 40;
			if (engine::bake::PackGltf(bytes, beside, packed, failure) && !packed.empty()) {
				ImportedModel out;
				(void)ReadModel("crate.glb", packed, out, failure);
			}
		}
	);
}

TEST_CASE("an external glTF buffer is refused rather than ignored", "[bake][model]") {
	// Following a uri would mean this module reading a file, and it has no
	// filesystem by design. Ignoring one instead would import a mesh with no
	// vertices, which reads as an empty model rather than as a missing file.
	const std::string_view document =
		R"({"asset":{"version":"2.0"},"nodes":[],"buffers":[{"uri":"data.bin","byteLength":4}]})";

	ImportedModel model;
	std::string failure;
	CHECK_FALSE(ReadModel("a.glb", Bytes(document), model, failure));
	CHECK(failure.find("external buffers") != std::string::npos);
}

TEST_CASE("fitting scales uniformly and recentres, and refuses a size or extent of zero", "[bake][model]") {
	ImportedModel model = Imported("a.pmx", Bytes(PMX_TRIANGLE));

	REQUIRE(FitMesh(model.Mesh, 4.0f));

	// The longest axis measures what was asked for, and the box straddles the
	// origin. A PMX character is twenty units tall and a glTF one is two, so
	// without this a scene holding both has one filling the sky.
	const float extent[3] = {
		model.Mesh.Maximum.X - model.Mesh.Minimum.X,
		model.Mesh.Maximum.Y - model.Mesh.Minimum.Y,
		model.Mesh.Maximum.Z - model.Mesh.Minimum.Z,
	};
	CHECK(std::max({extent[0], extent[1], extent[2]}) == Approx(4.0f));
	CHECK((model.Mesh.Maximum.X + model.Mesh.Minimum.X) == Approx(0.0f).margin(1e-5));
	CHECK((model.Mesh.Maximum.Z + model.Mesh.Minimum.Z) == Approx(0.0f).margin(1e-5));

	// Uniform, so the normals still point where they did.
	CHECK(model.Mesh.Vertices[0].Normal[1] == Approx(1.0f));

	engine::assets::MeshData degenerate;
	degenerate.Vertices.resize(3);
	degenerate.Indices = {0, 1, 2};

	// Scaled by size over zero every vertex becomes an infinity, which
	// `IsValid` would then refuse with nothing to say the input was the
	// degenerate thing.
	CHECK_FALSE(FitMesh(degenerate, 1.0f));

	ImportedModel square = Imported("a.obj", Bytes(OBJ_SQUARE));
	CHECK_FALSE(FitMesh(square.Mesh, 0.0f));
	CHECK_FALSE(FitMesh(square.Mesh, -1.0f));
}

TEST_CASE("smoothing weights by area", "[bake][model]") {
	// Two triangles meeting along an edge, one large and one small, at right
	// angles. The shared vertices should lean towards the large face - a
	// face-count average would put them exactly between the two.
	engine::assets::MeshData mesh;
	mesh.Vertices.resize(4);
	mesh.Vertices[0].Position[0] = 0.0f;
	mesh.Vertices[1].Position[0] = 1.0f;
	mesh.Vertices[2].Position[2] = 10.0f; // the large face, in the XZ plane
	mesh.Vertices[3].Position[1] = 0.1f;  // the small face, standing up
	mesh.Indices = {0, 1, 2, 1, 0, 3};

	SmoothNormals(mesh);

	// The large face's normal is -Y here and the small one's is +Z; the
	// weighted average is dominated by the large one.
	CHECK(std::abs(mesh.Vertices[0].Normal[1]) > std::abs(mesh.Vertices[0].Normal[2]));

	for (const MeshVertex &vertex : mesh.Vertices) {
		const float length = std::sqrt(
			vertex.Normal[0] * vertex.Normal[0] + vertex.Normal[1] * vertex.Normal[1] +
			vertex.Normal[2] * vertex.Normal[2]
		);
		CHECK(length == Approx(1.0f).margin(1e-4));
	}
}
