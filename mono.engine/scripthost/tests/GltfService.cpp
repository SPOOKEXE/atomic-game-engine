// `GltfService` from both languages: a scene table goes in, `.glb` bytes come
// out, and the same scene reads back. The codec's rules are asserted in
// `engine.script.gltf`.

#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>

TEST_SUITE_ID("engine.scripthost.gltf")
TEST_DEPENDS("engine.script.gltf")

using engine::ecs::Store;
using engine::script::Language;
using engine::script::MakeRuntime;

namespace {
	std::string Answer(Language language, const std::string &source) {
		engine::scene::EnsureClassTree();
		engine::scene::RegisterSceneComponents();
		Store store("gltf");
		const auto runtime = MakeRuntime(store, language);
		REQUIRE(runtime != nullptr);
		const auto workspace = engine::scene::WorkspaceOf(store);
		INFO(source);
		if (!runtime->Run(source.c_str())) return "error: " + std::string(runtime->LastError());
		return std::string(store.InstanceNameOf(workspace).Text());
	}
}

TEST_CASE("both languages write a .glb and read the scene back", "[scripting][gltf]") {
	const std::string luau = Answer(Language::Luau, R"(
		local glb = GltfService:Encode({
			Meshes = { { Name = "Tri", Positions = { 0, 0, 0, 2, 0, 0, 0, 2, 0 }, Indices = { 0, 1, 2 } } },
		})
		local scene = GltfService:Decode(glb)
		local parts = game:GetService("GltfService"):ReadDocument(glb)
		local positions = GltfService:ReadAccessor(glb, 0)
		workspace.Name = `{buffer.readstring(glb, 0, 4)} {scene.Meshes[1].Name} {scene.Meshes[1].Positions[4]} {parts.Document.asset.version} {buffer.len(parts.Binary) > 0} {#positions}`
	)");
	const std::string javascript = Answer(Language::JavaScript, R"(
		const glb = GltfService.Encode({
			Meshes: [{ Name: "Tri", Positions: [0, 0, 0, 2, 0, 0, 0, 2, 0], Indices: [0, 1, 2] }],
		});
		const scene = GltfService.Decode(glb);
		const parts = GltfService.ReadDocument(glb);
		const positions = GltfService.ReadAccessor(glb, 0);
		const magic = String.fromCharCode(...new Uint8Array(glb, 0, 4));
		workspace.Name = `${magic} ${scene.Meshes[0].Name} ${scene.Meshes[0].Positions[3]} ${parts.Document.asset.version} ${parts.Binary.byteLength > 0} ${positions.length}`;
	)");
	CHECK(luau == "glTF Tri 2 2.0 true 9");
	CHECK(javascript == luau);
}

TEST_CASE("a malformed scene raises with the reason", "[scripting][gltf]") {
	const std::string luau =
		Answer(Language::Luau, "GltfService:Encode({ Meshes = { { Positions = { 1, 2 } } } })");
	CHECK(luau.find("Positions") != std::string::npos);
}
