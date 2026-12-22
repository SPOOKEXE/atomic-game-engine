// The `.glb` codec, called directly: a scene with every part round-trips, an
// accessor reads back its stored values, a skeleton decodes from where its
// joints sit in the scene, and malformed scenes and bytes are refused by name.

#include "GltfCodec.hpp"

#include "Json.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cstring>

TEST_SUITE_ID("engine.script.gltf")
TEST_TIER("fast")

namespace gltf = engine::script::gltf;
using Catch::Approx;
using engine::core::CFrame;
using engine::core::Vector3;
using engine::script::ScriptValue;
using engine::script::ValueTag;

namespace {
	ScriptValue Num(double v) {
		ScriptValue out(ValueTag::Number);
		out.Number = v;
		return out;
	}

	ScriptValue Text(const char *v) {
		ScriptValue out(ValueTag::String);
		out.Text = v;
		return out;
	}

	ScriptValue Numbers(std::initializer_list<double> values) {
		ScriptValue out(ValueTag::Array);
		for (double v : values)
			out.Items.push_back(Num(v));
		return out;
	}

	ScriptValue Frame(const CFrame &frame) {
		ScriptValue out(ValueTag::CFrame);
		out.Frame = frame;
		return out;
	}

	ScriptValue Map(std::initializer_list<std::pair<const char *, ScriptValue>> entries) {
		ScriptValue out(ValueTag::Map);
		for (const auto &[key, value] : entries)
			out.Entries.emplace_back(key, value);
		return out;
	}

	ScriptValue List(std::initializer_list<ScriptValue> items) {
		ScriptValue out(ValueTag::Array);
		out.Items = items;
		return out;
	}

	const ScriptValue &Get(const ScriptValue &map, std::string_view key) {
		for (const auto &[name, value] : map.Entries)
			if (name == key) return value;
		FAIL("no field " << key);
		static ScriptValue none;
		return none;
	}

	ScriptValue Scene() {
		const CFrame turned(Vector3(0, 100, 0), glm::angleAxis(0.5f, glm::vec3(0, 0, 1)));
		return Map({
			{"Scale", Num(0.01)},
			{"Meshes",
			 List({Map({
				 {"Name", Text("Body")},
				 {"Positions", Numbers({0, 0, 0, 100, 0, 0, 0, 200, 0})},
				 {"Normals", Numbers({0, 0, 1, 0, 0, 1, 0, 0, 1})},
				 {"Uvs", Numbers({0, 0, 1, 0, 0, 1})},
				 {"Joints", Numbers({0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0})},
				 {"Weights", Numbers({1, 0, 0, 0, 0.5, 0.5, 0, 0, 1, 0, 0, 0})},
				 {"Indices", Numbers({0, 1, 2})},
				 {"Material", Num(0)},
				 {"Targets",
				  List(
					  {Map({{"Name", Text("Smile")}, {"Positions", Numbers({0, 10, 0, 0, 0, 0, 0, 0, 0})}})}
				  )},
			 })})},
			{"Skeleton",
			 List({
				 Map(
					 {{"Name", Text("Root")},
					  {"Parent", Num(-1)},
					  {"Rest", Frame(CFrame())},
					  {"World", Frame(CFrame())}}
				 ),
				 Map(
					 {{"Name", Text("Spine")},
					  {"Parent", Num(0)},
					  {"Rest", Frame(turned)},
					  {"World", Frame(turned)}}
				 ),
			 })},
			{"Materials",
			 List({Map({{"Name", Text("Skin")}, {"BaseColor", Text("skin.png")}, {"Roughness", Num(0.4)}})})},
		});
	}
}

TEST_CASE("a scene round-trips through a .glb", "[gltf]") {
	std::vector<std::byte> glb;
	std::string failure;
	REQUIRE(gltf::Encode(Scene(), glb, failure));
	REQUIRE(glb.size() % 4 == 0);
	CHECK(std::memcmp(glb.data(), "glTF", 4) == 0);

	gltf::Parts parts;
	REQUIRE(gltf::Split(glb, parts, failure));
	ScriptValue scene;
	REQUIRE(gltf::DecodeScene(parts, 0.01, scene, failure));

	const ScriptValue &mesh = Get(scene, "Meshes").Items.at(0);
	CHECK(Get(mesh, "Name").Text == "Body");
	CHECK(Get(mesh, "Positions").Items.at(3).Number == Approx(100));
	CHECK(Get(mesh, "Weights").Items.at(4).Number == Approx(0.5));
	CHECK(Get(mesh, "Joints").Items.at(4).Number == 1);
	CHECK(Get(mesh, "Indices").Items.size() == 3);
	CHECK(Get(mesh, "Material").Number == 0);
	const ScriptValue &target = Get(mesh, "Targets").Items.at(0);
	CHECK(Get(target, "Name").Text == "Smile");
	CHECK(Get(target, "Positions").Items.at(1).Number == Approx(10));

	const ScriptValue &spine = Get(scene, "Skeleton").Items.at(1);
	CHECK(Get(spine, "Name").Text == "Spine");
	CHECK(Get(spine, "Parent").Number == 0);
	const CFrame &world = Get(spine, "World").Frame;
	CHECK(world.Position.Y == Approx(100).margin(1e-3));
	CHECK(
		std::abs(glm::dot(world.Rotation(), glm::angleAxis(0.5f, glm::vec3(0, 0, 1)))) ==
		Approx(1).margin(1e-5)
	);
	CHECK(Get(spine, "Rest").Frame.Position.Y == Approx(100).margin(1e-3));

	const ScriptValue &material = Get(scene, "Materials").Items.at(0);
	CHECK(Get(material, "BaseColor").Text == "skin.png");
	CHECK(Get(material, "Roughness").Number == Approx(0.4));
}

TEST_CASE("encoding writes each vertex's weights summing to one", "[gltf]") {
	const ScriptValue scene = Map({
		{"Meshes",
		 List({Map({
			 {"Positions", Numbers({0, 0, 0, 1, 0, 0, 0, 1, 0})},
			 {"Joints", Numbers({0, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0})},
			 {"Weights", Numbers({2, 2, 0, 0, 0, 3, 0, 0, 0, 0, 0, 0})},
		 })})},
		{"Skeleton",
		 List({
			 Map(
				 {{"Name", Text("Root")},
				  {"Parent", Num(-1)},
				  {"Rest", Frame(CFrame())},
				  {"World", Frame(CFrame())}}
			 ),
			 Map(
				 {{"Name", Text("Arm")},
				  {"Parent", Num(0)},
				  {"Rest", Frame(CFrame())},
				  {"World", Frame(CFrame())}}
			 ),
		 })},
	});
	std::vector<std::byte> glb;
	std::string failure;
	REQUIRE(gltf::Encode(scene, glb, failure));
	gltf::Parts parts;
	REQUIRE(gltf::Split(glb, parts, failure));
	ScriptValue decoded;
	REQUIRE(gltf::DecodeScene(parts, 1.0, decoded, failure));
	const ScriptValue &mesh = Get(decoded, "Meshes").Items.at(0);
	const ScriptValue &weights = Get(mesh, "Weights");
	const ScriptValue &joints = Get(mesh, "Joints");
	CHECK(weights.Items.at(0).Number == Approx(0.5));
	CHECK(weights.Items.at(1).Number == Approx(0.5));
	CHECK(weights.Items.at(5).Number == Approx(1.0));
	// An unweighted slot names joint 0, and a vertex weighting nothing stays
	// all zero.
	CHECK(joints.Items.at(2).Number == 0);
	CHECK(joints.Items.at(4).Number == 0);
	CHECK(weights.Items.at(8).Number == 0);
}

TEST_CASE("a skeleton decodes from where its joints sit in the scene", "[gltf]") {
	// Hips is placed by a matrix under an Armature turned upright about X; an
	// Offset node that is not a joint sits between Hips and Spine.
	gltf::Parts parts;
	std::string failure;
	REQUIRE(
		engine::script::ReadJsonText(
			R"({"asset":{"version":"2.0"},"nodes":[)"
			R"({"name":"Armature","rotation":[0.70710678,0,0,0.70710678],"children":[1]},)"
			R"({"name":"Hips","matrix":[1,0,0,0,0,1,0,0,0,0,1,0,0,1,0,1],"children":[2]},)"
			R"({"name":"Offset","translation":[0,0.25,0],"children":[3]},)"
			R"({"name":"Spine","translation":[0,0.25,0]}],)"
			R"("skins":[{"joints":[1,3]}]})",
			parts.Document,
			failure
		)
	);
	ScriptValue scene;
	REQUIRE(gltf::DecodeScene(parts, 1.0, scene, failure));
	const ScriptValue &skeleton = Get(scene, "Skeleton");
	REQUIRE(skeleton.Items.size() == 2);
	const ScriptValue &hips = skeleton.Items[0];
	const ScriptValue &spine = skeleton.Items[1];
	CHECK(Get(hips, "Parent").Number == -1);
	CHECK(Get(hips, "Rest").Frame.Position.Z == Approx(1.0).margin(1e-5));
	CHECK(Get(hips, "Rest").Frame.UpVector().Z == Approx(1.0).margin(1e-5));
	CHECK(Get(spine, "Parent").Number == 0);
	CHECK(Get(spine, "Rest").Frame.Position.Y == Approx(0.5).margin(1e-5));
}

TEST_CASE("a vertex with two influence sets decodes its four heaviest", "[gltf]") {
	gltf::Parts parts;
	std::string failure;
	REQUIRE(
		engine::script::ReadJsonText(
			R"({"meshes":[{"primitives":[{"attributes":{"POSITION":0,"JOINTS_0":1,"WEIGHTS_0":2,)"
			R"("JOINTS_1":3,"WEIGHTS_1":4}}]}],"accessors":[)"
			R"({"bufferView":0,"componentType":5126,"count":1,"type":"VEC3"},)"
			R"({"bufferView":1,"componentType":5121,"count":1,"type":"VEC4"},)"
			R"({"bufferView":2,"componentType":5126,"count":1,"type":"VEC4"},)"
			R"({"bufferView":3,"componentType":5121,"count":1,"type":"VEC4"},)"
			R"({"bufferView":4,"componentType":5126,"count":1,"type":"VEC4"}],)"
			R"("bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":12},)"
			R"({"buffer":0,"byteOffset":12,"byteLength":4},{"buffer":0,"byteOffset":16,"byteLength":16},)"
			R"({"buffer":0,"byteOffset":32,"byteLength":4},{"buffer":0,"byteOffset":36,"byteLength":16}]})",
			parts.Document,
			failure
		)
	);
	parts.Binary.resize(52);
	const auto put = [&](size_t at, std::initializer_list<float> values) {
		for (const float value : values) {
			std::memcpy(parts.Binary.data() + at, &value, 4);
			at += 4;
		}
	};
	put(16, {0.05f, 0.05f, 0.05f, 0.05f});
	put(36, {0.5f, 0.2f, 0.1f, 0.0f});
	for (const auto &[at, joint] :
		 {std::pair{12, 0}, {13, 1}, {14, 2}, {15, 3}, {32, 4}, {33, 5}, {34, 1}, {35, 0}})
		parts.Binary[size_t(at)] = std::byte(joint);

	ScriptValue scene;
	REQUIRE(gltf::DecodeScene(parts, 1.0, scene, failure));
	const ScriptValue &mesh = Get(scene, "Meshes").Items.at(0);
	const ScriptValue &joints = Get(mesh, "Joints");
	const ScriptValue &weights = Get(mesh, "Weights");
	REQUIRE(joints.Items.size() == 4);
	// Joint 1 is named in both sets and summed; joints 2 and 3 lose the tie
	// for the last slot to joint 0, read first.
	const double expected[4][2] = {{0, 0.05}, {1, 0.15}, {4, 0.5}, {5, 0.2}};
	for (size_t slot = 0; slot < 4; ++slot) {
		CHECK(joints.Items[slot].Number == expected[slot][0]);
		CHECK(weights.Items[slot].Number == Approx(expected[slot][1] / 0.9).margin(1e-6));
	}
}

TEST_CASE("an accessor reads back what the scene stored, in metres", "[gltf]") {
	std::vector<std::byte> glb;
	std::string failure;
	REQUIRE(gltf::Encode(Scene(), glb, failure));
	gltf::Parts parts;
	REQUIRE(gltf::Split(glb, parts, failure));
	// Accessor 0 is the skeleton's inverse binds; 1 is the positions.
	std::vector<double> values;
	REQUIRE(gltf::ReadAccessor(parts, 1, values, failure));
	REQUIRE(values.size() == 9);
	CHECK(values[3] == Approx(1.0));
	CHECK_FALSE(gltf::ReadAccessor(parts, 999, values, failure));
}

TEST_CASE("malformed scenes and bytes are refused by name", "[gltf]") {
	std::vector<std::byte> glb;
	std::string failure;
	ScriptValue scene = Map({{"Meshes", List({Map({{"Positions", Numbers({0, 0})}})})}});
	CHECK_FALSE(gltf::Encode(scene, glb, failure));
	CHECK(failure.find("Positions") != std::string::npos);
	scene =
		Map({{"Meshes", List({Map({{"Positions", Numbers({0, 0, 0})}, {"Indices", Numbers({0, 0, 5})}})})}});
	CHECK_FALSE(gltf::Encode(scene, glb, failure));
	CHECK(glb.empty());
	gltf::Parts parts;
	const std::byte junk[24]{};
	CHECK_FALSE(gltf::Split(junk, parts, failure));

	// A count no file could hold is refused before it is allocated.
	REQUIRE(
		engine::script::ReadJsonText(
			R"({"accessors":[{"componentType":5126,"count":1e15,"type":"MAT4"}]})", parts.Document, failure
		)
	);
	std::vector<double> values;
	CHECK_FALSE(gltf::ReadAccessor(parts, 0, values, failure));
	CHECK(failure.find("more elements") != std::string::npos);
}

TEST_CASE("no offset or repeat in a file reads past it or grows without end", "[gltf]") {
	gltf::Parts parts;
	parts.Binary.resize(64);
	std::vector<double> values;
	std::string failure;
	const auto read = [&](const std::string &view, const std::string &accessor) {
		const std::string json = R"({"accessors":[{"componentType":5126,"type":"SCALAR",)" + accessor +
								 R"(}],"bufferViews":[{)" + view + "}]}";
		REQUIRE(engine::script::ReadJsonText(json, parts.Document, failure));
		return gltf::ReadAccessor(parts, 0, values, failure);
	};
	CHECK(read(R"("byteLength":64)", R"("bufferView":0,"count":16)"));
	// Offsets below zero, and ones whose sum with the length wraps.
	CHECK_FALSE(read(R"("byteOffset":-4096,"byteLength":4160)", R"("bufferView":0,"count":4)"));
	CHECK_FALSE(
		read(R"("byteOffset":18446744073709547520,"byteLength":4160)", R"("bufferView":0,"count":4)")
	);
	CHECK_FALSE(read(R"("byteLength":64)", R"("bufferView":0,"byteOffset":18446744073709547520,"count":2)"));
	CHECK_FALSE(read(R"("byteLength":64,"byteStride":9223372036854775808)", R"("bufferView":0,"count":3)"));
	CHECK_FALSE(read(R"("byteLength":64)", R"("bufferView":-1,"count":1)"));
	CHECK_FALSE(read(R"("byteLength":64)", R"("bufferView":0,"count":0.5)"));

	// One accessor of a small file, named by enough primitives to fill memory.
	parts.Binary.resize(1 << 20);
	std::string primitives;
	for (int i = 0; i < 40; ++i)
		primitives += std::string(i == 0 ? "" : ",") + R"({"attributes":{"POSITION":0}})";
	REQUIRE(
		engine::script::ReadJsonText(
			R"({"accessors":[{"componentType":5121,"type":"VEC3","count":1048576}],"meshes":[{"primitives":[)" +
				primitives + "]}]}",
			parts.Document,
			failure
		)
	);
	ScriptValue scene;
	CHECK_FALSE(gltf::DecodeScene(parts, 1.0, scene, failure));
	CHECK(failure.find("16777216") != std::string::npos);
}
