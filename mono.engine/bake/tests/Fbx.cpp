// Reading FBX, as Blender's exporter writes it and as a person would type it.
//
// `fixtures/strip-5.3.fbx` comes from `fixtures/make_scenes.py`. The text files are
// written here, so the two encodings are compared through one scene.

#include "FbxFile.hpp"
#include "Importers.hpp"
#include "Sweep.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cstring>
#include <miniz.h>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.bake.fbx")
TEST_DEPENDS("engine.assets.mesh")

using engine::bake::ImportedAlpha;
using engine::bake::ImportedModel;
using engine::bake::ImportNote;
using engine::bake::ImportSeverity;
using engine::bake::ReadBlend;
using engine::bake::ReadFbx;
using engine::bake::detail::FbxNode;

namespace {
	// A quad and a triangle in centimetres with Z up, turned and moved by its
	// object, with a texture on its colour.
	constexpr std::string_view HOUSE = R"(; FBX 7.4.0 project file
FBXHeaderExtension:  {
	FBXVersion: 7400
}
GlobalSettings:  {
	Version: 1000
	Properties70:  {
		P: "UpAxis", "int", "Integer", "",2
		P: "UpAxisSign", "int", "Integer", "",1
		P: "FrontAxis", "int", "Integer", "",1
		P: "FrontAxisSign", "int", "Integer", "",-1
		P: "CoordAxis", "int", "Integer", "",0
		P: "CoordAxisSign", "int", "Integer", "",1
		P: "UnitScaleFactor", "double", "Number", "",1
	}
}
Objects:  {
	Geometry: 100, "Geometry::House", "Mesh" {
		Vertices: *15 {
			a: 0,0,0,200,0,0,200,0,200,0,0,200,100,0,300
		}
		PolygonVertexIndex: *7 {
			a: 0,1,2,-4,3,2,-5
		}
		LayerElementUV: 0 {
			MappingInformationType: "ByPolygonVertex"
			ReferenceInformationType: "IndexToDirect"
			UV: *10 {
				a: 0,0,0.5,0,0.5,0.5,0,0.5,0.25,0.75
			}
			UVIndex: *7 {
				a: 0,1,2,3,3,2,4
			}
		}
		LayerElementMaterial: 0 {
			MappingInformationType: "AllSame"
			ReferenceInformationType: "IndexToDirect"
			Materials: *1 {
				a: 0
			}
		}
	}
	Model: 200, "Model::House", "Mesh" {
		Properties70:  {
			P: "Lcl Translation", "Lcl Translation", "", "A",200,0,0
		}
	}
	Material: 300, "Material::Brick", "" {
		ShadingModel: "phong"
		Properties70:  {
			P: "DiffuseColor", "Color", "", "A",0.5,0.25,0.125
		}
	}
	Texture: 400, "Texture::Wall", "" {
		FileName: "C:\art\brick.png"
		RelativeFilename: "maps\brick.png"
	}
}
Connections:  {
	C: "OO",200,0
	C: "OO",100,200
	C: "OO",300,200
	C: "OP",400,300, "DiffuseColor"
}
)";

	// Writes a parsed tree as a binary file, so both encodings hold one scene.
	class BinaryWriter {
	  public:
		explicit BinaryWriter(uint32_t version) : Wide(version >= 7500) {
			Text("Kaydara FBX Binary  ");
			Raw(0, 1);
			Raw(0x1A, 1);
			Raw(0, 1);
			Raw(version, 4);
		}
		void Raw(uint64_t value, size_t width) {
			for (size_t byte = 0; byte < width; byte++)
				Out.push_back(static_cast<std::byte>(value >> (byte * 8)));
		}
		void Text(std::string_view text) {
			for (const char letter : text)
				Out.push_back(static_cast<std::byte>(letter));
		}
		template <typename Body> void Node(std::string_view name, uint64_t properties, Body &&body) {
			const size_t width = Wide ? 8 : 4;
			const size_t head = Out.size();
			Raw(0, width);
			Raw(properties, width);
			Raw(0, width);
			Raw(name.size(), 1);
			Text(name);
			const size_t begin = Out.size();
			body([&] { Patch(head + 2 * width, Out.size() - begin, width); });
			Patch(head, Out.size(), width);
		}
		void Null() {
			Out.resize(Out.size() + (Wide ? 25 : 13));
		}
		void Patch(size_t at, uint64_t value, size_t width) {
			for (size_t byte = 0; byte < width; byte++)
				Out[at + byte] = static_cast<std::byte>(value >> (byte * 8));
		}
		std::vector<std::byte> Out;

	  private:
		bool Wide;
	};

	// Two properties and a deflated array, enough to hold every branch of a
	// record: nested nodes, an end marker, each number type and compression.
	std::vector<std::byte> BinaryHouse(uint32_t version) {
		BinaryWriter out(version);
		const auto text = [&](std::string_view value) {
			out.Text("S");
			out.Raw(value.size(), 4);
			out.Text(value);
		};
		const auto id = [&](int64_t value) {
			out.Text("L");
			out.Raw(static_cast<uint64_t>(value), 8);
		};
		const auto number = [&](double value) {
			out.Text("D");
			out.Raw(std::bit_cast<uint64_t>(value), 8);
		};
		const auto whole = [&](int32_t value) {
			out.Text("I");
			out.Raw(static_cast<uint32_t>(value), 4);
		};
		const auto array =
			[&](std::string_view name, char type, const std::vector<std::byte> &plain, size_t count) {
				out.Node(name, 1, [&](auto &&close) {
					mz_ulong size = mz_compressBound(static_cast<mz_ulong>(plain.size()));
					std::vector<std::byte> packed(size);
					REQUIRE(
						mz_compress(
							reinterpret_cast<unsigned char *>(packed.data()),
							&size,
							reinterpret_cast<const unsigned char *>(plain.data()),
							static_cast<mz_ulong>(plain.size())
						) == MZ_OK
					);
					packed.resize(size);
					out.Text(std::string(1, type));
					out.Raw(count, 4);
					out.Raw(1, 4);
					out.Raw(packed.size(), 4);
					out.Out.insert(out.Out.end(), packed.begin(), packed.end());
					close();
				});
			};
		const auto reals = [&](std::string_view name, const std::vector<double> &values) {
			std::vector<std::byte> plain(values.size() * 8);
			std::memcpy(plain.data(), values.data(), plain.size());
			array(name, 'd', plain, values.size());
		};
		const auto words = [&](std::string_view name, const std::vector<int32_t> &values) {
			std::vector<std::byte> plain(values.size() * 4);
			std::memcpy(plain.data(), values.data(), plain.size());
			array(name, 'i', plain, values.size());
		};
		const auto property = [&](std::string_view name, const std::vector<double> &values, bool integer) {
			out.Node("P", 4 + values.size(), [&](auto &&close) {
				text(name);
				text(integer ? "int" : "double");
				text("");
				text("");
				for (const double value : values) {
					if (integer)
						whole(static_cast<int32_t>(value));
					else
						number(value);
				}
				close();
			});
		};
		const auto setting = [&](std::string_view name, std::string_view value) {
			out.Node(name, 1, [&](auto &&close) {
				text(value);
				close();
			});
		};
		const auto object = [&](std::string_view kind,
								int64_t number,
								std::string_view name,
								std::string_view type,
								auto &&body) {
			out.Node(kind, 3, [&](auto &&close) {
				id(number);
				text(name);
				text(type);
				close();
				body();
				out.Null();
			});
		};
		const auto group = [&](std::string_view name, auto &&body) {
			out.Node(name, 0, [&](auto &&close) {
				close();
				body();
				out.Null();
			});
		};
		using namespace std::string_view_literals;
		group("GlobalSettings", [&] {
			group("Properties70", [&] {
				property("UpAxis", {2}, true);
				property("UpAxisSign", {1}, true);
				property("FrontAxis", {1}, true);
				property("FrontAxisSign", {-1}, true);
				property("CoordAxis", {0}, true);
				property("CoordAxisSign", {1}, true);
				property("UnitScaleFactor", {1}, false);
			});
		});
		group("Objects", [&] {
			object("Geometry", 100, "House\0\1Geometry"sv, "Mesh", [&] {
				reals("Vertices", {0, 0, 0, 200, 0, 0, 200, 0, 200, 0, 0, 200, 100, 0, 300});
				words("PolygonVertexIndex", {0, 1, 2, -4, 3, 2, -5});
				out.Node("LayerElementUV", 1, [&](auto &&close) {
					whole(0);
					close();
					setting("MappingInformationType", "ByPolygonVertex");
					setting("ReferenceInformationType", "IndexToDirect");
					reals("UV", {0, 0, 0.5, 0, 0.5, 0.5, 0, 0.5, 0.25, 0.75});
					words("UVIndex", {0, 1, 2, 3, 3, 2, 4});
					out.Null();
				});
			});
			object("Model", 200, "House\0\1Model"sv, "Mesh", [&] {
				group("Properties70", [&] { property("Lcl Translation", {200, 0, 0}, false); });
			});
			object("Material", 300, "Brick\0\1Material"sv, "", [&] {
				group("Properties70", [&] { property("DiffuseColor", {0.5, 0.25, 0.125}, false); });
			});
			object("Texture", 400, "Wall\0\1Texture"sv, "", [&] {
				setting("FileName", "C:\\art\\brick.png");
				setting("RelativeFilename", "maps\\brick.png");
			});
		});
		group("Connections", [&] {
			const auto join = [&](int64_t child, int64_t parent, std::string_view slot) {
				out.Node("C", slot.empty() ? 3 : 4, [&](auto &&close) {
					text(slot.empty() ? "OO" : "OP");
					id(child);
					id(parent);
					if (!slot.empty()) text(slot);
					close();
				});
			};
			join(200, 0, "");
			join(100, 200, "");
			join(300, 200, "");
			join(400, 300, "DiffuseColor");
		});
		out.Null();
		return out.Out;
	}

	std::span<const std::byte> BytesOf(std::string_view text) {
		return std::as_bytes(std::span(text.data(), text.size()));
	}
}

TEST_CASE("FBX text and both binary record sizes give one mesh", "[bake][fbx]") {
	const std::vector<std::byte> narrow = BinaryHouse(7400);
	const std::vector<std::byte> wide = BinaryHouse(7700);
	std::vector<ImportedModel> models;
	for (const std::span<const std::byte> bytes :
		 {BytesOf(HOUSE), std::span<const std::byte>(narrow), std::span<const std::byte>(wide)}) {
		INFO("file " << models.size());
		ImportedModel model;
		ImportNote failure;
		const bool read = ReadFbx(bytes, model, failure);
		INFO(failure.Node << ": " << failure.Reason);
		REQUIRE(read);
		models.push_back(std::move(model));
	}
	const ImportedModel &first = models.front();
	REQUIRE(first.Mesh.Vertices.size() == 5);
	REQUIRE(first.Mesh.Indices.size() == 9);
	REQUIRE(first.Materials.size() == 1);
	CHECK(first.Materials[0].Name == "Brick");
	CHECK(first.Materials[0].BaseColourMap == "maps/brick.png");
	float top = 0.0f;
	for (const auto &vertex : first.Mesh.Vertices) {
		top = std::max(top, vertex.Position[1]);
		CHECK(vertex.Normal[2] == Catch::Approx(1.0f));
		CHECK(vertex.TexCoord[0] == Catch::Approx((vertex.Position[0] - 2.0f) / 4.0f));
		CHECK(vertex.TexCoord[1] == Catch::Approx(1.0f - vertex.Position[1] / 4.0f));
	}
	// Centimetres became metres.
	CHECK(top == Catch::Approx(3.0f));
	for (const ImportedModel &other : models) {
		CHECK(other.Mesh.Indices == first.Mesh.Indices);
		REQUIRE(other.Mesh.Vertices.size() == first.Mesh.Vertices.size());
		CHECK(
			std::memcmp(
				other.Mesh.Vertices.data(),
				first.Mesh.Vertices.data(),
				first.Mesh.Vertices.size() * sizeof(first.Mesh.Vertices[0])
			) == 0
		);
		CHECK(other.Materials[0].BaseColourMap == first.Materials[0].BaseColourMap);
	}
}

TEST_CASE("one scene exported as FBX and saved as .blend agrees", "[bake][fbx][blend]") {
	ImportedModel fbx;
	ImportedModel blend;
	ImportNote failure;
	REQUIRE(ReadFbx(engine::bake::testing::Fixture("strip-5.3.fbx"), fbx, failure));
	REQUIRE(ReadBlend(engine::bake::testing::Fixture("rig-5.3.blend"), blend, failure));
	REQUIRE(fbx.Mesh.Skeleton.size() == 2);
	for (size_t joint = 0; joint < 2; joint++) {
		CHECK(fbx.Mesh.Skeleton[joint].Name == blend.Mesh.Skeleton[joint].Name);
		CHECK(fbx.Mesh.Skeleton[joint].Parent == blend.Mesh.Skeleton[joint].Parent);
	}
	REQUIRE(fbx.Mesh.Morphs.size() == 1);
	REQUIRE(blend.Mesh.Morphs.size() == 1);
	CHECK(fbx.Mesh.Morphs[0].Name == blend.Mesh.Morphs[0].Name);
	CHECK(fbx.Mesh.Morphs[0].DefaultWeight == Catch::Approx(blend.Mesh.Morphs[0].DefaultWeight));
	// Every skinned corner of one file is a corner of the other.
	size_t skinned = 0;
	for (const auto &vertex : fbx.Mesh.Vertices) {
		if (vertex.Weights[0] + vertex.Weights[1] == 0) continue;
		skinned++;
		bool matched = false;
		for (const auto &other : blend.Mesh.Vertices) {
			bool same = std::memcmp(vertex.Weights, other.Weights, sizeof(vertex.Weights)) == 0 &&
						std::memcmp(vertex.Joints, other.Joints, sizeof(vertex.Joints)) == 0;
			for (size_t axis = 0; axis < 3; axis++) {
				same = same && std::abs(vertex.Position[axis] - other.Position[axis]) < 1e-5f;
				same = same && std::abs(vertex.Normal[axis] - other.Normal[axis]) < 1e-5f;
			}
			matched = matched || same;
		}
		CHECK(matched);
	}
	CHECK(skinned == 6);
}

TEST_CASE("damaged FBX files are refused with a reason and never read past their end", "[bake][fbx]") {
	const auto read = [](std::span<const std::byte> bytes) {
		ImportedModel model;
		ImportNote failure;
		if (ReadFbx(bytes, model, failure)) return true;
		CHECK_FALSE(failure.Reason.empty());
		return false;
	};
	const std::vector<std::byte> binary = BinaryHouse(7400);
	for (size_t size = 0; size < binary.size() - 1; size++)
		(void)read(std::span(binary).first(size));
	for (size_t size = 0; size < HOUSE.size(); size++)
		(void)read(BytesOf(HOUSE).first(size));
	engine::bake::testing::Corrupt(binary, 20'000, read);
	engine::bake::testing::Corrupt(BytesOf(HOUSE), 5'000, read);
	engine::bake::testing::Corrupt(engine::bake::testing::Fixture("strip-5.3.fbx"), 1'000, read);

	ImportedModel model;
	ImportNote failure;
	std::string old(HOUSE);
	old.replace(old.find("7400"), 4, "6100");
	CHECK_FALSE(ReadFbx(BytesOf(old), model, failure));
	CHECK(failure.Reason.find("6100") != std::string::npos);
}
