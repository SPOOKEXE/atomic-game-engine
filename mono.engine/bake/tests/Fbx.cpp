// Reading FBX, as Blender's exporter writes it and as a person would type it.
//
// `fixtures/strip-5.3.fbx` comes from `fixtures/make_scenes.py`. `FbxBytes.hpp` writes
// the text files, so the two encodings are compared through one scene.

#include "FbxBytes.hpp"
#include "FbxFile.hpp"
#include "Importers.hpp"
#include "Sweep.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cstring>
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
using namespace engine::bake::testing;

TEST_CASE("FBX text and both binary record sizes give one mesh", "[bake][fbx]") {
	const std::vector<std::byte> narrow = BinaryHouse(7400);
	const std::vector<std::byte> wide = BinaryHouse(7700);
	std::vector<ImportedModel> models;
	for (const std::span<const std::byte> bytes :
		 {BytesOf(FBX_HOUSE), std::span<const std::byte>(narrow), std::span<const std::byte>(wide)}) {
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
	REQUIRE(ReadFbx(Fixture("strip-5.3.fbx"), fbx, failure));
	REQUIRE(ReadBlend(Fixture("rig-5.3.blend"), blend, failure));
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
	for (size_t size = 0; size < FBX_HOUSE.size(); size++)
		(void)read(BytesOf(FBX_HOUSE).first(size));
	Corrupt(binary, 20'000, read);
	Corrupt(BytesOf(FBX_HOUSE), 5'000, read);
	Corrupt(Fixture("strip-5.3.fbx"), 1'000, read);

	ImportedModel model;
	ImportNote failure;
	std::string old(FBX_HOUSE);
	old.replace(old.find("7400"), 4, "6100");
	CHECK_FALSE(ReadFbx(BytesOf(old), model, failure));
	CHECK(failure.Reason.find("6100") != std::string::npos);
}

TEST_CASE("an FBX file cannot make its reader run out of stack or time", "[bake][fbx]") {
	const auto read = [](const std::string &text, ImportedModel &model, ImportNote &failure) {
		return ReadFbx(BytesOf(text), model, failure);
	};
	ImportedModel model;
	ImportNote failure;
	REQUIRE(read(RiggedFbx(3, 2), model, failure));
	CHECK(model.Mesh.Skeleton.size() == 3);
	CHECK(model.Mesh.Skeleton.back().Name == "Joint0");
	REQUIRE(model.Mesh.Morphs.size() == 2);
	CHECK(model.Mesh.Morphs[0].Name == "Lift0");
	CHECK(model.Mesh.Morphs[0].DefaultWeight == 0.5f);
	CHECK(model.Notes.empty());

	// One stack frame a joint ended the process near twenty thousand of them.
	ImportedModel deep;
	REQUIRE(read(RiggedFbx(40'000, 0), deep, failure));
	REQUIRE(deep.Mesh.Skeleton.size() == 1);
	CHECK(deep.Mesh.Skeleton[0].Name == "Joint0");

	// Shapes past what a mesh holds are said to be left out.
	ImportedModel face;
	REQUIRE(read(RiggedFbx(1, engine::assets::Mesh::MAXIMUM_MORPH_TARGETS + 3), face, failure));
	CHECK(face.Mesh.Morphs.size() == engine::assets::Mesh::MAXIMUM_MORPH_TARGETS);
	REQUIRE(face.Notes.size() == 1);
	CHECK(face.Notes[0].Severity == ImportSeverity::Warning);
	CHECK(face.Notes[0].Node == "Flag");
	CHECK(face.Notes[0].Reason.starts_with("has 3 shape keys past the 256"));

	// A connection said many times counts once: copies of the four from a joint
	// up to its model multiplied into minutes of work.
	std::string repeated = RiggedFbx(1, 0);
	for (const std::string link :
		 {"C: \"OO\",1,2\n", "C: \"OO\",3,1\n", "C: \"OO\",4,3\n", "C: \"OO\",1000000,4\n"}) {
		const size_t at = repeated.find(link);
		REQUIRE(at != std::string::npos);
		repeated.insert(at, link + link);
	}
	ImportedModel once, thrice;
	REQUIRE(read(RiggedFbx(1, 0), once, failure));
	REQUIRE(read(repeated, thrice, failure));
	CHECK(thrice.Mesh.Vertices.size() == once.Mesh.Vertices.size());

	// One cluster under many skins, each time with all of its weights.
	std::string shared = RiggedFbx(1, 0);
	std::string points = "0", weights = "1";
	constexpr size_t HELD = 40'000;
	for (size_t at = 1; at < HELD; at++) {
		points += ",0";
		weights += ",1";
	}
	const auto replace = [&shared](std::string_view what, const std::string &with) {
		const size_t at = shared.find(what);
		REQUIRE(at != std::string::npos);
		shared.replace(at, what.size(), with);
	};
	replace("Indexes: *3 {\na: 0,1,2\n", "Indexes: *40000 {\na: " + points + "\n");
	replace("Weights: *3 {\na: 1,0.5,1\n", "Weights: *40000 {\na: " + weights + "\n");
	std::string skins, joins;
	for (size_t at = 0; at < 900; at++) {
		const std::string id = std::to_string(5'000 + at);
		skins += "Deformer: " + id + ", \"Deformer::Skin\", \"Skin\" {\n}\n";
		joins += "C: \"OO\"," + id + ",1\nC: \"OO\",4," + id + "\n";
	}
	replace("Deformer: 3,", skins + "Deformer: 3,");
	replace("C: \"OO\",4,3\n", joins);
	CHECK_FALSE(read(shared, model, failure));
	CHECK(failure.Node == "Flag");
	CHECK(failure.Reason.find("skin weights") != std::string::npos);

	// Numbers a whole one cannot hold, in the form before arrays and in the
	// properties that choose by number.
	std::string flat = RiggedFbx(1, 0);
	const std::string corners = "PolygonVertexIndex: *3 {\na: 0,1,-3\n}\n";
	flat.replace(flat.find(corners), corners.size(), "PolygonVertexIndex: 0,1,1e300\n");
	CHECK_FALSE(read(flat, model, failure));
	CHECK(failure.Reason.find("PolygonVertexIndex") != std::string::npos);
	std::string turned(FBX_HOUSE);
	const std::string up = "\"UpAxis\", \"int\", \"Integer\", \"\",2";
	const size_t axis = turned.find(up);
	REQUIRE(axis != std::string::npos);
	turned.replace(axis, up.size(), "\"UpAxis\", \"int\", \"Integer\", \"\",1e300");
	CHECK(read(turned, model, failure));
}
