// Reading Blender's own file, through every layout this claims to know.
//
// `fixtures/rig-5.3.blend` was saved by Blender 5.3 from `fixtures/make_scenes.py`.
// The older layouts are written here, field by field, from the structure tables
// those versions published, because one installed Blender writes only its own.

#include "Importers.hpp"
#include "Sweep.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <bit>
#include <cstring>
#include <map>
#include <miniz.h>
#include <string>
#include <vector>
#include <zstd.h>

TEST_SUITE_ID("engine.bake.blend")
TEST_DEPENDS("engine.assets.mesh")

using engine::bake::ImportedModel;
using engine::bake::ImportNote;
using engine::bake::ImportSeverity;
using engine::bake::ReadBlend;

namespace {
	struct Dialect {
		int Version = 279;
		bool Wide = true;
		bool Big = false;
		// Faces as 2.62 kept them, with no polygons.
		bool Tessellated = false;
	};

	// Writes a `.blend` from structure declarations and named values.
	class BlendWriter {
	  public:
		explicit BlendWriter(Dialect dialect) : Style(dialect) {
			for (const auto &[name, size] : std::initializer_list<std::pair<const char *, uint16_t>>{
					 {"char", 1}, {"short", 2}, {"int", 4}, {"float", 4}, {"int64_t", 8}, {"void", 0}
				 })
				Type(name, size);
		}

		// "ID id; int totvert; MVert *mvert; float obmat[4][4]"
		void Declare(const std::string &name, const std::string &fields) {
			Structure made;
			size_t at = 0;
			while (at < fields.size()) {
				const size_t end = std::min(fields.find(';', at), fields.size());
				std::string field = fields.substr(at, end - at);
				field.erase(0, field.find_first_not_of(' '));
				at = end + 1;
				if (field.empty()) continue;
				const size_t space = field.find(' ');
				const std::string type = field.substr(0, space);
				const std::string declared = field.substr(space + 1);
				size_t count = 1;
				for (size_t open = declared.find('['); open != std::string::npos;
					 open = declared.find('[', open + 1))
					count *= std::stoul(declared.substr(open + 1));
				const bool pointer = declared.front() == '*';
				const uint16_t index = Type(type, 0);
				const size_t each = pointer ? PointerBytes() : TypeSizes[index];
				std::string plain = declared.substr(declared.find_first_not_of('*'));
				plain = plain.substr(0, plain.find('['));
				made.Fields[plain] = {made.Size, each, type};
				made.Size += each * count;
				made.Declared.emplace_back(index, NameIndex(declared));
			}
			made.Index = static_cast<uint32_t>(Structures.size());
			TypeSizes[Type(name, 0)] = static_cast<uint16_t>(made.Size);
			made.TypeIndex = Type(name, 0);
			Order.push_back(name);
			Structures[name] = made;
		}

		bool Has(const std::string &name) const {
			return Structures.contains(name);
		}

		// One or more structures as they will be written.
		struct Value {
			BlendWriter *Writer;
			std::string Name;
			std::vector<std::byte> Data;

			// `field` may name a nested one as "vdata.totlayer". A field this
			// layout lacks is skipped, so one description serves every version.
			Value &Set(const std::string &field, double value, size_t index = 0, size_t element = 0) {
				std::string type;
				size_t at = 0;
				if (!Writer->Locate(Name, field, at, type)) return *this;
				at += element * Writer->Structures[Name].Size;
				Writer->Store(Data, at, type, value, index);
				return *this;
			}
			Value &Point(const std::string &field, uint64_t address, size_t element = 0) {
				std::string type;
				size_t at = 0;
				if (!Writer->Locate(Name, field, at, type)) return *this;
				at += element * Writer->Structures[Name].Size;
				Writer->Number(Data, at, address, Writer->PointerBytes());
				return *this;
			}
			Value &Say(const std::string &field, const std::string &text, size_t element = 0) {
				std::string type;
				size_t at = 0;
				if (!Writer->Locate(Name, field, at, type)) return *this;
				at += element * Writer->Structures[Name].Size;
				std::memcpy(Data.data() + at, text.data(), text.size());
				return *this;
			}
		};

		Value Make(const std::string &name, size_t count = 1) {
			return {this, name, std::vector<std::byte>(Structures.at(name).Size * count)};
		}

		void Write(const char *code, uint64_t address, const Value &value) {
			Block(code, address, Structures.at(value.Name).Index, value.Data);
		}
		void WriteWords(uint64_t address, const std::vector<int32_t> &words) {
			std::vector<std::byte> data(words.size() * 4);
			for (size_t at = 0; at < words.size(); at++)
				Number(data, at * 4, static_cast<uint32_t>(words[at]), 4);
			Block("DATA", address, 0, data);
		}
		void WriteReals(uint64_t address, const std::vector<float> &values) {
			std::vector<int32_t> words;
			for (const float value : values)
				words.push_back(std::bit_cast<int32_t>(value));
			WriteWords(address, words);
		}
		void WritePointer(uint64_t address, uint64_t pointer) {
			std::vector<std::byte> data(PointerBytes());
			Number(data, 0, pointer, PointerBytes());
			Block("DATA", address, 0, data);
		}
		void WriteText(uint64_t address, const std::string &text) {
			std::vector<std::byte> data(text.size() + 1);
			std::memcpy(data.data(), text.data(), text.size());
			Block("DATA", address, 0, data);
		}

		std::vector<std::byte> Finish() {
			std::vector<std::byte> table;
			const auto text = [&](std::string_view value) {
				for (const char letter : value)
					table.push_back(static_cast<std::byte>(letter));
			};
			const auto number = [&](uint64_t value, size_t width) {
				table.resize(table.size() + width);
				Number(table, table.size() - width, value, width);
			};
			const auto align = [&] { table.resize((table.size() + 3) / 4 * 4); };
			const auto strings = [&](const std::vector<std::string> &all) {
				number(all.size(), 4);
				for (const std::string &one : all) {
					text(one);
					table.push_back(std::byte{0});
				}
				align();
			};
			text("SDNANAME");
			strings(Names);
			text("TYPE");
			strings(Types);
			text("TLEN");
			for (const uint16_t size : TypeSizes)
				number(size, 2);
			align();
			text("STRC");
			number(Order.size(), 4);
			for (const std::string &name : Order) {
				const Structure &structure = Structures[name];
				number(structure.TypeIndex, 2);
				number(structure.Declared.size(), 2);
				for (const auto &[type, field] : structure.Declared) {
					number(type, 2);
					number(field, 2);
				}
			}
			Block("DNA1", 1, 0, table);
			Block("ENDB", 0, 0, {});
			std::string head = "BLENDER";
			head += Style.Wide ? '-' : '_';
			head += Style.Big ? 'V' : 'v';
			head += std::to_string(Style.Version);
			std::vector<std::byte> out;
			for (const char letter : head)
				out.push_back(static_cast<std::byte>(letter));
			out.insert(out.end(), Blocks.begin(), Blocks.end());
			return out;
		}

	  private:
		struct Field {
			size_t Offset = 0;
			size_t Width = 0;
			std::string Type;
		};
		struct Structure {
			size_t Size = 0;
			uint32_t Index = 0;
			uint16_t TypeIndex = 0;
			std::map<std::string, Field> Fields;
			std::vector<std::pair<uint16_t, uint16_t>> Declared;
		};

		size_t PointerBytes() const {
			return Style.Wide ? 8 : 4;
		}
		uint16_t Type(const std::string &name, uint16_t size) {
			for (size_t at = 0; at < Types.size(); at++)
				if (Types[at] == name) return static_cast<uint16_t>(at);
			Types.push_back(name);
			TypeSizes.push_back(size);
			return static_cast<uint16_t>(Types.size() - 1);
		}
		uint16_t NameIndex(const std::string &name) {
			for (size_t at = 0; at < Names.size(); at++)
				if (Names[at] == name) return static_cast<uint16_t>(at);
			Names.push_back(name);
			return static_cast<uint16_t>(Names.size() - 1);
		}
		bool Locate(const std::string &structure, const std::string &path, size_t &at, std::string &type) {
			const size_t dot = path.find('.');
			const auto &fields = Structures.at(structure).Fields;
			const auto found = fields.find(path.substr(0, dot));
			if (found == fields.end()) return false;
			at += found->second.Offset;
			type = found->second.Type;
			return dot == std::string::npos || Locate(type, path.substr(dot + 1), at, type);
		}
		void
		Store(std::vector<std::byte> &data, size_t at, const std::string &type, double value, size_t index) {
			const size_t width = TypeSizes[Type(type, 0)];
			const uint64_t raw = type == "float" ? std::bit_cast<uint32_t>(static_cast<float>(value))
												 : static_cast<uint64_t>(static_cast<int64_t>(value));
			Number(data, at + index * width, raw, width);
		}
		void Number(std::vector<std::byte> &data, size_t at, uint64_t value, size_t width) const {
			REQUIRE(at + width <= data.size());
			for (size_t byte = 0; byte < width; byte++)
				data[at + (Style.Big ? width - 1 - byte : byte)] =
					static_cast<std::byte>(value >> (byte * 8));
		}
		void
		Block(const char *code, uint64_t address, uint32_t structure, const std::vector<std::byte> &data) {
			std::vector<std::byte> head(16 + PointerBytes());
			std::memcpy(head.data(), code, std::strlen(code));
			Number(head, 4, data.size(), 4);
			Number(head, 8, address, PointerBytes());
			Number(head, 8 + PointerBytes(), structure, 4);
			Number(head, 12 + PointerBytes(), 1, 4);
			Blocks.insert(Blocks.end(), head.begin(), head.end());
			Blocks.insert(Blocks.end(), data.begin(), data.end());
		}

		Dialect Style;
		std::vector<std::string> Names;
		std::vector<std::string> Types;
		std::vector<uint16_t> TypeSizes;
		std::vector<std::string> Order;
		std::map<std::string, Structure> Structures;
		std::vector<std::byte> Blocks;
	};

	// A house front: a wall of four corners and a gable of three on top of it,
	// moved to x = 2, in the layout `dialect` names.
	std::vector<std::byte> House(Dialect dialect) {
		const int version = dialect.Version;
		const bool collections = version >= 280;
		const bool structures = version < 306;
		const bool layers = version >= 280;
		BlendWriter writer(dialect);
		writer.Declare("Link", "Link *next; Link *prev");
		writer.Declare("ListBase", "void *first; void *last");
		writer.Declare("ID", "void *next; void *prev; char name[66]; short flag");
		writer.Declare(
			"CustomDataLayer",
			"int type; int offset; int flag; int active; int active_rnd; char name[64]; int pad; void *data"
		);
		writer.Declare("CustomData", "CustomDataLayer *layers; int totlayer; int maxlayer");
		writer.Declare("MVert", "float co[3]; short no[3]; char flag; char bweight");
		writer.Declare("MEdge", "int v1; int v2; char crease; char bweight; short flag");
		writer.Declare("MLoop", "int v; int e");
		writer.Declare("MPoly", "int loopstart; int totloop; short mat_nr; char flag; char pad");
		writer.Declare("MLoopUV", "float uv[2]; int flag");
		writer.Declare(
			"Material",
			"ID id; float r; float g; float b; float roughness; float metallic; char use_nodes; char pad[3]"
		);
		writer.Declare(
			"Mesh",
			std::string(
				"ID id; Material **mat; int totvert; int totedge; int totface; int totpoly; int totloop; int "
				"totcol; "
				"int flag; float smoothresh; "
			) +
				(structures && !layers
					 ? "MVert *mvert; MEdge *medge; MLoop *mloop; MPoly *mpoly; MLoopUV *mloopuv; "
					 : "") +
				(structures ? "" : "int *poly_offset_indices; ") +
				"CustomData vdata; CustomData edata; CustomData ldata; CustomData pdata"
		);
		writer.Declare(
			"Object",
			std::string(
				"ID id; short type; short partype; void *data; Object *parent; float loc[3]; float size[3]; "
				"float dscale[3]; float rot[3]; float quat[4]; short rotmode; short transflag; "
			) + (version < 400 ? "float obmat[4][4]; " : "") +
				(collections ? "short visibility_flag; short pad; " : "char restrictflag; char pad[3]; ") +
				"ListBase modifiers; ListBase constraints; int totcol; int pad2; char *matbits"
		);
		if (collections) {
			writer.Declare("CollectionObject", "CollectionObject *next; CollectionObject *prev; Object *ob");
			writer.Declare(
				"Collection", "ID id; ListBase gobject; ListBase children; float dupli_ofs[3]; int flag"
			);
			writer.Declare("Scene", "ID id; Collection *master_collection");
		} else {
			writer.Declare("Base", "Base *next; Base *prev; Object *object");
			writer.Declare("Scene", "ID id; ListBase base");
		}

		const std::vector<float> points{0, 0, 0, 2, 0, 0, 2, 0, 2, 0, 0, 2, 1, 0, 3};
		const std::vector<int32_t> corners{0, 1, 2, 3, 3, 2, 4};
		const std::vector<int32_t> starts{0, 4, 7};
		const auto coordinates = [&](size_t corner, size_t axis) {
			return points[static_cast<size_t>(corners[corner]) * 3 + axis * 2] / 4.0f;
		};

		auto scene = writer.Make("Scene");
		scene.Say("id.name", "SCMain");
		if (collections) {
			scene.Point("master_collection", 0x2000);
			writer.Write("SC", 0x1000, scene);
			auto collection = writer.Make("Collection");
			collection.Say("id.name", "GRMaster")
				.Point("gobject.first", 0x2100)
				.Point("gobject.last", 0x2100);
			writer.Write("DATA", 0x2000, collection);
			writer.Write("DATA", 0x2100, writer.Make("CollectionObject").Point("ob", 0x3000));
		} else {
			scene.Point("base.first", 0x2100).Point("base.last", 0x2100);
			writer.Write("SC", 0x1000, scene);
			writer.Write("DATA", 0x2100, writer.Make("Base").Point("object", 0x3000));
		}

		auto object = writer.Make("Object");
		object.Say("id.name", "OBHouse")
			.Set("type", 1)
			.Point("data", 0x4000)
			.Set("loc", 2, 0)
			.Set("rotmode", 1);
		for (size_t axis = 0; axis < 3; axis++)
			object.Set("size", 1, axis).Set("dscale", 1, axis);
		for (size_t axis = 0; axis < 4; axis++)
			object.Set("obmat", 1, axis * 5);
		object.Set("obmat", 2, 12);
		writer.Write("OB", 0x3000, object);

		auto mesh = writer.Make("Mesh");
		mesh.Say("id.name", "MEHouse").Set("totvert", 5).Set("totpoly", 2).Set("totloop", 7).Set("totcol", 1);
		if (dialect.Tessellated) mesh.Set("totface", 2).Set("totpoly", 0).Set("totloop", 0);
		mesh.Point("mat", 0x4100);
		mesh.Point("mvert", 0x5000).Point("mloop", 0x5100).Point("mpoly", 0x5200).Point("mloopuv", 0x5300);
		mesh.Point("poly_offset_indices", 0x5200);
		if (layers) {
			mesh.Point("vdata.layers", 0x4200).Set("vdata.totlayer", 1);
			mesh.Point("ldata.layers", 0x4300).Set("ldata.totlayer", 2);
			mesh.Point("pdata.layers", 0x4400).Set("pdata.totlayer", 1);
		}
		writer.Write("ME", 0x4000, mesh);
		writer.WritePointer(0x4100, 0x6000);
		if (layers) {
			auto vertex = writer.Make("CustomDataLayer");
			vertex.Set("type", structures ? 0 : 48).Point("data", 0x5000);
			if (!structures) vertex.Say("name", "position");
			writer.Write("DATA", 0x4200, vertex);
			auto corner = writer.Make("CustomDataLayer", 2);
			corner.Set("type", structures ? 26 : 11).Point("data", 0x5100);
			if (!structures) corner.Say("name", ".corner_vert");
			corner.Set("type", structures ? 16 : 49, 0, 1).Point("data", 0x5300, 1).Say("name", "UVMap", 1);
			writer.Write("DATA", 0x4300, corner);
			auto face = writer.Make("CustomDataLayer");
			face.Set("type", structures ? 25 : 50).Point("data", structures ? 0x5200 : 0x5400);
			if (!structures) face.Say("name", "sharp_face");
			writer.Write("DATA", 0x4400, face);
		}
		if (structures) {
			auto vertices = writer.Make("MVert", 5);
			for (size_t at = 0; at < 15; at++)
				vertices.Set("co", points[at], at % 3, at / 3);
			writer.Write("DATA", 0x5000, vertices);
			auto loops = writer.Make("MLoop", 7);
			for (size_t at = 0; at < 7; at++)
				loops.Set("v", corners[at], 0, at);
			writer.Write("DATA", 0x5100, loops);
			auto faces = writer.Make("MPoly", 2);
			for (size_t at = 0; at < 2; at++)
				faces.Set("loopstart", starts[at], 0, at).Set("totloop", starts[at + 1] - starts[at], 0, at);
			writer.Write("DATA", 0x5200, faces);
			auto uvs = writer.Make("MLoopUV", 7);
			for (size_t at = 0; at < 14; at++)
				uvs.Set("uv", coordinates(at / 2, at % 2), at % 2, at / 2);
			writer.Write("DATA", 0x5300, uvs);
		} else {
			writer.WriteReals(0x5000, points);
			writer.WriteWords(0x5100, corners);
			writer.WriteWords(0x5200, starts);
			std::vector<float> uvs;
			for (size_t at = 0; at < 14; at++)
				uvs.push_back(coordinates(at / 2, at % 2));
			writer.WriteReals(0x5300, uvs);
			writer.WriteWords(0x5400, {0x01010101});
		}

		auto material = writer.Make("Material");
		material.Say("id.name", "MABrick")
			.Set("r", 0.5)
			.Set("g", 0.25)
			.Set("b", 0.125)
			.Set("roughness", 0.75);
		writer.Write("MA", 0x6000, material);
		return writer.Finish();
	}

	std::vector<std::byte> Gzip(const std::vector<std::byte> &plain) {
		size_t size = 0;
		void *packed =
			tdefl_compress_mem_to_heap(plain.data(), plain.size(), &size, TDEFL_DEFAULT_MAX_PROBES);
		REQUIRE(packed != nullptr);
		std::vector<std::byte> out(10);
		out[0] = std::byte{0x1F};
		out[1] = std::byte{0x8B};
		out[2] = std::byte{8};
		const auto *from = static_cast<const std::byte *>(packed);
		out.insert(out.end(), from, from + size);
		mz_free(packed);
		// The checksum and length that end the member.
		const uint32_t sum = static_cast<uint32_t>(
			mz_crc32(MZ_CRC32_INIT, reinterpret_cast<const unsigned char *>(plain.data()), plain.size())
		);
		for (const uint32_t value : {sum, static_cast<uint32_t>(plain.size())})
			for (int byte = 0; byte < 4; byte++)
				out.push_back(static_cast<std::byte>(value >> (byte * 8)));
		return out;
	}

	// Two Zstandard frames, as Blender splits a file for its background saver.
	std::vector<std::byte> Zstandard(const std::vector<std::byte> &plain) {
		std::vector<std::byte> out;
		const size_t half = plain.size() / 2;
		for (const auto &[from, size] : {std::pair{size_t{0}, half}, std::pair{half, plain.size() - half}}) {
			std::vector<std::byte> frame(ZSTD_compressBound(size));
			frame.resize(ZSTD_compress(frame.data(), frame.size(), plain.data() + from, size, 3));
			out.insert(out.end(), frame.begin(), frame.end());
		}
		return out;
	}
}

TEST_CASE("every Blender layout gives the same mesh", "[bake][blend]") {
	std::vector<ImportedModel> models;
	std::vector<std::vector<std::byte>> files;
	for (const Dialect dialect : std::initializer_list<Dialect>{
			 {279, true, false},
			 {279, false, false},
			 {279, true, true},
			 {279, false, true},
			 {293, true, false},
			 {306, true, false},
			 {405, true, false},
		 })
		files.push_back(House(dialect));
	files.push_back(Gzip(files.front()));
	files.push_back(Zstandard(files.front()));

	for (size_t at = 0; at < files.size(); at++) {
		INFO("file " << at);
		ImportedModel model;
		ImportNote failure;
		const bool read = ReadBlend(files[at], model, failure);
		INFO(failure.Node << ": " << failure.Reason);
		REQUIRE(read);
		models.push_back(std::move(model));
	}

	const ImportedModel &first = models.front();
	// A quad and a triangle, flat shaded, sharing their normal, colour and
	// coordinates along the joint: five corners, three triangles.
	REQUIRE(first.Mesh.Indices.size() == 9);
	REQUIRE(first.Mesh.Vertices.size() == 5);
	REQUIRE(first.Mesh.Submeshes.size() == 1);
	REQUIRE(first.Materials.size() == 1);
	CHECK(first.Materials[0].Name == "Brick");
	CHECK(first.Materials[0].BaseColour[1] == 0.25f);
	CHECK(first.Materials[0].RoughnessFactor == 0.75f);
	// Blender's Z is the engine's Y, and the wall that faced -Y faces +Z.
	float top = 0.0f;
	for (const auto &vertex : first.Mesh.Vertices) {
		top = std::max(top, vertex.Position[1]);
		CHECK(vertex.Normal[2] == Catch::Approx(1.0f));
		CHECK(vertex.Position[0] >= 2.0f);
		CHECK(vertex.TexCoord[0] == Catch::Approx((vertex.Position[0] - 2.0f) / 4.0f));
		CHECK(vertex.TexCoord[1] == Catch::Approx(1.0f - vertex.Position[1] / 4.0f));
	}
	CHECK(top == 3.0f);
	for (size_t at = 1; at < models.size(); at++) {
		INFO("file " << at);
		CHECK(models[at].Mesh.Indices == first.Mesh.Indices);
		REQUIRE(models[at].Mesh.Vertices.size() == first.Mesh.Vertices.size());
		CHECK(
			std::memcmp(
				models[at].Mesh.Vertices.data(),
				first.Mesh.Vertices.data(),
				first.Mesh.Vertices.size() * sizeof(first.Mesh.Vertices[0])
			) == 0
		);
	}
}

TEST_CASE("a scene saved by Blender 5.3 keeps its rig, shapes and instances", "[bake][blend]") {
	const std::vector<std::byte> file = engine::bake::testing::Fixture("rig-5.3.blend");
	ImportedModel model;
	ImportNote failure;
	const bool read = ReadBlend(file, model, failure);
	INFO(failure.Node << ": " << failure.Reason);
	REQUIRE(read);
	REQUIRE(model.Mesh.Skeleton.size() == 2);
	CHECK(model.Mesh.Skeleton[0].Name == "Root");
	CHECK(model.Mesh.Skeleton[1].Name == "Tip");
	CHECK(model.Mesh.Skeleton[1].Parent == 0);
	REQUIRE(model.Mesh.Morphs.size() == 1);
	CHECK(model.Mesh.Morphs[0].Name == "Bulge");
	CHECK(model.Mesh.Morphs[0].DefaultWeight == 0.5f);
	for (const auto &vertex : model.Mesh.Vertices) {
		const uint32_t total =
			uint32_t{vertex.Weights[0]} + vertex.Weights[1] + vertex.Weights[2] + vertex.Weights[3];
		CHECK((total == 0 || total == 65535));
	}
	bool modifier = false;
	bool hidden = false;
	for (const ImportNote &note : model.Notes) {
		modifier |= note.Severity == ImportSeverity::Warning &&
					note.Reason.find("is not applied") != std::string::npos;
		hidden |= note.Severity == ImportSeverity::Info &&
				  note.Reason.find("hidden from renders") != std::string::npos;
	}
	CHECK(modifier);
	CHECK(hidden);
}

TEST_CASE("damaged .blend files are refused with a reason and never read past their end", "[bake][blend]") {
	const std::vector<std::byte> whole = House({306, true, false});
	const auto read = [](std::span<const std::byte> bytes) {
		ImportedModel model;
		ImportNote failure;
		if (ReadBlend(bytes, model, failure)) return true;
		CHECK_FALSE(failure.Reason.empty());
		return false;
	};
	// The last block is empty, so any file cut short of it is not whole.
	for (size_t size = 0; size < whole.size(); size++)
		REQUIRE_FALSE(read(std::span(whole).first(size)));
	engine::bake::testing::Corrupt(whole, 20'000, read);
	engine::bake::testing::Corrupt(Gzip(whole), 2'000, read);

	ImportedModel model;
	ImportNote failure;
	CHECK_FALSE(ReadBlend(House({262, true, false, true}), model, failure));
	CHECK(failure.Node == "House");
	CHECK(failure.Reason.find("2.63") != std::string::npos);
}
