// Reading Blender's own file, through every layout this claims to know.
//
// `fixtures/rig-5.3.blend` was saved by Blender 5.3 from `fixtures/make_scenes.py`.
// `BlendBytes.hpp` writes the older layouts.

#include "BlendBytes.hpp"
#include "BlendFile.hpp"
#include "Importers.hpp"
#include "Sweep.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cstring>
#include <span>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.bake.blend")
TEST_DEPENDS("engine.assets.mesh")

using engine::bake::ImportedModel;
using engine::bake::ImportNote;
using engine::bake::ImportSeverity;
using engine::bake::ReadBlend;
using namespace engine::bake::testing;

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
	const std::vector<std::byte> file = Fixture("rig-5.3.blend");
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
	Corrupt(whole, 20'000, read);
	Corrupt(Gzip(whole), 2'000, read);

	ImportedModel model;
	ImportNote failure;
	CHECK_FALSE(ReadBlend(House({262, true, false, true}), model, failure));
	CHECK(failure.Node == "House");
	CHECK(failure.Reason.find("2.63") != std::string::npos);
}

TEST_CASE("a .blend file cannot claim more than it holds", "[bake][blend]") {
	using engine::bake::detail::BlendCode;
	using engine::bake::detail::BlendFile;
	ImportedModel model;
	ImportNote failure;
	std::string reason;

	// Two types named alike: the object made room for the small one, and the
	// name finds the large one, which ends far past the file.
	BlendWriter writer({279, true, false});
	writer.Declare("IX", "char name[60000]");
	writer.Declare("ID", "char pad[4]");
	writer.Declare("Object", "ID id");
	writer.Write("OB", 0x1000, writer.Make("Object"));
	std::vector<std::byte> twins = writer.Finish();
	const std::string_view all(reinterpret_cast<const char *>(twins.data()), twins.size());
	const size_t twin = all.find(std::string_view("\0IX\0", 4));
	REQUIRE(twin != std::string_view::npos);
	twins[twin + 2] = std::byte{'D'};
	BlendFile file;
	REQUIRE(file.Open(twins, reason));
	const auto objects = file.Datablocks(BlendCode('O', 'B'));
	REQUIRE(objects.size() == 1);
	CHECK_FALSE(objects[0].Inner("id"));
	CHECK(objects[0].Inner("id").Text("name").empty());

	// A table whose reading costs many times its bytes.
	for (const size_t letters : {size_t{300}, size_t{2} << 20}) {
		BlendWriter wide({279, true, false});
		wide.Declare("Wide", "char " + std::string(letters, 'x'));
		BlendFile table;
		CHECK_FALSE(table.Open(wide.Finish(), reason));
		CHECK(reason.starts_with("the structure table is "));
	}

	// Twenty-one bytes of gzip whose block holds no code, so the decoder gives
	// zeros without end and spends no input on them.
	constexpr unsigned char ENDLESS[] = {0x1F, 0x8B, 8, 0x3B, 0, 0x60, 0xAD, 0x56, 0xEB, 9,	  0,
										 0,	   0,	 0, 0x1D, 0, 0,	   0x5C, 0x63, 0,	 0xBE};
	BlendFile endless;
	CHECK_FALSE(endless.Open(std::as_bytes(std::span(ENDLESS)), reason));
	CHECK(reason == "the gzip data is damaged");

	const Dialect old{279, true, false};
	REQUIRE(ReadBlend(House(old, {2, 2}), model, failure));
	REQUIRE(model.Mesh.Skeleton.size() == 1);
	CHECK(model.Mesh.Skeleton[0].Name == "Beam");
	REQUIRE(model.Mesh.Morphs.size() == 2);
	CHECK(model.Mesh.Morphs[1].Name == "Lift2");
	CHECK(model.Notes.empty());

	// Every vertex on one block of weights, which is read once for each.
	CHECK_FALSE(ReadBlend(House(old, {6000, 0, 6000}), model, failure));
	CHECK(failure.Node == "House");
	CHECK(failure.Reason.find("skin weights") != std::string::npos);
	// Every shape on one block of positions.
	CHECK_FALSE(ReadBlend(House(old, {0, 256, 40'000}), model, failure));
	CHECK(failure.Node == "House");
	CHECK(failure.Reason.find("shape keys move more points") != std::string::npos);

	// Shapes past what a mesh holds are said to be left out.
	ImportedModel face;
	REQUIRE(ReadBlend(House(old, {0, 260}), face, failure));
	CHECK(face.Mesh.Morphs.size() == engine::assets::Mesh::MAXIMUM_MORPH_TARGETS);
	REQUIRE(face.Notes.size() == 1);
	CHECK(face.Notes[0].Severity == ImportSeverity::Warning);
	CHECK(face.Notes[0].Node == "House");
	CHECK(face.Notes[0].Reason.starts_with("has 4 shape keys past the 256"));
}
