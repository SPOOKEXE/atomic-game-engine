#pragma once

// Writes FBX files, as a person would type them and in the binary form, for the
// suite that reads them back and for the seeds of the import fuzzer.

#include "Need.hpp"

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <miniz.h>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::bake::testing {

	// A quad and a triangle in centimetres with Z up, turned and moved by its
	// object, with a texture on its colour.
	inline constexpr std::string_view FBX_HOUSE = R"(; FBX 7.4.0 project file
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
	class FbxWriter {
	  public:
		explicit FbxWriter(uint32_t version) : Wide(version >= 7500) {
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
	//
	// @param deflated Compress the arrays, as exporters do. Plain ones leave a
	//                 fuzzer numbers it can change.
	inline std::vector<std::byte> BinaryHouse(uint32_t version, bool deflated = true) {
		FbxWriter out(version);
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
					Need(
						mz_compress(
							reinterpret_cast<unsigned char *>(packed.data()),
							&size,
							reinterpret_cast<const unsigned char *>(plain.data()),
							static_cast<mz_ulong>(plain.size())
						) == MZ_OK
					);
					packed.resize(size);
					if (!deflated) packed = plain;
					out.Text(std::string(1, type));
					out.Raw(count, 4);
					out.Raw(deflated ? 1 : 0, 4);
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

	// A triangle skinned to the first of a chain of joints, each the child of the
	// next, with shapes that lift it.
	inline std::string RiggedFbx(size_t joints, size_t shapes) {
		std::string out = "; FBX 7.4.0 project file\nFBXHeaderExtension: {\nFBXVersion: 7400\n}\nObjects: {\n"
						  "Geometry: 1, \"Geometry::Flag\", \"Mesh\" {\n"
						  "Vertices: *9 {\na: 0,0,0,1,0,0,0,1,0\n}\n"
						  "PolygonVertexIndex: *3 {\na: 0,1,-3\n}\n}\n"
						  "Model: 2, \"Model::Flag\", \"Mesh\" {\n}\n"
						  "Deformer: 3, \"Deformer::Skin\", \"Skin\" {\n}\n"
						  "Deformer: 4, \"SubDeformer::Cluster\", \"Cluster\" {\n"
						  "Indexes: *3 {\na: 0,1,2\n}\nWeights: *3 {\na: 1,0.5,1\n}\n}\n"
						  "Deformer: 5, \"Deformer::Shapes\", \"BlendShape\" {\n}\n";
		std::string links = "C: \"OO\",1,2\nC: \"OO\",3,1\nC: \"OO\",4,3\nC: \"OO\",5,1\n";
		constexpr size_t JOINT = 1'000'000, CHANNEL = 2'000'000, SHAPE = 3'000'000;
		for (size_t at = 0; at < joints; at++) {
			const std::string id = std::to_string(JOINT + at);
			out += "Model: " + id + ", \"Model::Joint" + std::to_string(at) + "\", \"LimbNode\" {\n}\n";
			if (at == 0) links += "C: \"OO\"," + id + ",4\n";
			if (at > 0) links += "C: \"OO\"," + std::to_string(JOINT + at - 1) + "," + id + "\n";
		}
		for (size_t at = 0; at < shapes; at++) {
			const std::string channel = std::to_string(CHANNEL + at), shape = std::to_string(SHAPE + at);
			out += "Deformer: " + channel + ", \"SubDeformer::Lift" + std::to_string(at) +
				   "\", \"BlendShapeChannel\" {\nDeformPercent: 50\n}\n";
			out += "Geometry: " + shape +
				   ", \"Geometry::Lift\", \"Shape\" {\nIndexes: *1 {\na: 1\n}\n"
				   "Vertices: *3 {\na: 0,0,1\n}\n}\n";
			links += "C: \"OO\"," + channel + ",5\nC: \"OO\"," + shape + "," + channel + "\n";
		}
		return out + "}\nConnections: {\n" + links + "}\n";
	}

	inline std::span<const std::byte> BytesOf(std::string_view text) {
		return std::as_bytes(std::span(text.data(), text.size()));
	}
}
