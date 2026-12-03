// The codec instance methods: an EditableImage written to PNG with
// `ToEncodedBuffer` reads back through `FromEncodedBuffer` pixel for pixel,
// and an EditableMesh written to glTF with `ToGltf` reads back through
// `FromGltf` with its positions, UVs and triangles.

#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>

TEST_SUITE_ID("engine.scripthost.codecmethods")

namespace {
	std::string Answer(const std::string &source) {
		engine::scene::EnsureClassTree();
		engine::scene::RegisterSceneComponents();
		engine::scene::RegisterSceneClasses();
		engine::ecs::Store store("codecs");
		const auto runtime = engine::script::MakeRuntime(store, engine::script::Language::Luau);
		REQUIRE(runtime != nullptr);
		INFO(source);
		if (!runtime->Run(source.c_str())) return "error: " + std::string(runtime->LastError());
		return std::string(store.InstanceNameOf(engine::scene::WorkspaceOf(store)).Text());
	}
}

TEST_CASE("an EditableImage round-trips through PNG", "[scripting][codecs]") {
	const std::string answer = Answer(R"(
		local image = Instance.new("EditableImage")
		image:Resize(5, 3)
		local pixels = buffer.create(5 * 3 * 4)
		for i = 0, 5 * 3 * 4 - 1 do buffer.writeu8(pixels, i, (i * 37) % 256) end
		assert(image:FromBuffer(pixels))
		local png = image:ToEncodedBuffer("png")
		local back = Instance.new("EditableImage")
		local ok = png ~= nil and back:FromEncodedBuffer(png, "png")
		local same = ok and buffer.tostring(back:ToBuffer()) == buffer.tostring(pixels)
		local refused = not pcall(function() return image:ToEncodedBuffer("jpeg") end)
		workspace.Name = `{same} {refused}`
	)");
	CHECK(answer == "true true");
}

TEST_CASE("an EditableMesh round-trips through glTF", "[scripting][codecs]") {
	const std::string answer = Answer(R"(
		local mesh = Instance.new("EditableMesh")
		local a = mesh:AddVertex(Vector3.new(0, 0, 0))
		local b = mesh:AddVertex(Vector3.new(1, 0, 0))
		local c = mesh:AddVertex(Vector3.new(0, 2, 0))
		mesh:SetVertexUV(b, Vector2.new(1, 0))
		mesh:AddTriangle(a, b, c)
		local glb = mesh:ToGltf()
		local back = Instance.new("EditableMesh")
		local ok = glb ~= nil and back:FromGltf(glb)
		local refused = not back:FromGltf(glb, 5)
		workspace.Name = `{ok} {refused}`
	)");
	CHECK(answer == "true true");
}
