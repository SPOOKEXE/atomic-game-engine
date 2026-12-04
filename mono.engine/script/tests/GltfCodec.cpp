// The `.glb` codec, called directly: a scene with every part round-trips, an
// accessor reads back its stored values, and malformed scenes and bytes are
// refused by name.

#include <engine/script/GltfCodec.hpp>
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
}
