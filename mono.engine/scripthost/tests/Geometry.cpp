// `Triangle` from both languages.
//
// The math is asserted in `engine.script.geometry`; this suite asks whether
// both bindings read the same arguments and answer the same way, and that a
// buffer that is not a tree raises. The answer crosses as `workspace.Name`.

#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>

TEST_SUITE_ID("engine.scripthost.geometry")
TEST_DEPENDS("engine.core.geometry")

using engine::ecs::Store;
using engine::script::Language;
using engine::script::MakeRuntime;

namespace {
	std::string Answer(Language language, const std::string &source) {
		engine::scene::EnsureClassTree();
		engine::scene::RegisterSceneComponents();
		Store store("geometry");
		const auto runtime = MakeRuntime(store, language);
		REQUIRE(runtime != nullptr);
		const auto workspace = engine::scene::WorkspaceOf(store);
		INFO(source);
		if (!runtime->Run(source.c_str())) return "error: " + std::string(runtime->LastError());
		return std::string(store.InstanceNameOf(workspace).Text());
	}
}

TEST_CASE("both languages find the closest point and cast into a tree", "[scripting][geometry]") {
	const std::string luau = Answer(Language::Luau, R"(
		local a, b, c = Vector3.new(0, 0, 0), Vector3.new(2, 0, 0), Vector3.new(0, 2, 0)
		local wa, wb, wc = Triangle.ClosestBarycentric(Vector3.new(1, -1, 5), a, b, c)
		local positions, triangles = buffer.create(36), buffer.create(12)
		for i, v in { a, b, c } do
			buffer.writef32(positions, (i - 1) * 12, v.X)
			buffer.writef32(positions, (i - 1) * 12 + 4, v.Y)
			buffer.writef32(positions, (i - 1) * 12 + 8, v.Z)
			buffer.writeu32(triangles, (i - 1) * 4, i - 1)
		end
		local tree = Triangle.BuildTree(positions, triangles, 1)
		local hit = Triangle.CastTree(tree, Vector3.new(0.5, 0.5, 3), Vector3.new(0, 0, -1))
		local miss = Triangle.CastTree(tree, Vector3.new(0.5, 0.5, 3), Vector3.new(0, 0, 1))
		workspace.Name = `{wa} {wb} {wc} {hit.Triangle} {hit.Distance} {hit.B} {miss == nil}`
	)");
	const std::string javascript = Answer(Language::JavaScript, R"(
		const a = Vector3.new(0, 0, 0), b = Vector3.new(2, 0, 0), c = Vector3.new(0, 2, 0);
		const [wa, wb, wc] = Triangle.ClosestBarycentric(Vector3.new(1, -1, 5), a, b, c);
		const positions = new Float32Array([0, 0, 0, 2, 0, 0, 0, 2, 0]);
		const triangles = new Uint32Array([0, 1, 2]);
		const tree = Triangle.BuildTree(positions, triangles, 1);
		const hit = Triangle.CastTree(tree, Vector3.new(0.5, 0.5, 3), Vector3.new(0, 0, -1));
		const miss = Triangle.CastTree(tree, Vector3.new(0.5, 0.5, 3), Vector3.new(0, 0, 1));
		workspace.Name = `${wa} ${wb} ${wc} ${hit.Triangle} ${hit.Distance} ${hit.B} ${miss === null}`;
	)");
	CHECK(luau == "0.5 0.5 0 0 3 0.25 true");
	CHECK(javascript == luau);
}

TEST_CASE("a buffer that is not a tree raises in both languages", "[scripting][geometry]") {
	CHECK(Answer(Language::Luau, "Triangle.CastTree(buffer.create(16), Vector3.new(), Vector3.new(0, 0, 1))")
			  .starts_with("error:"));
	CHECK(Answer(
			  Language::JavaScript,
			  "Triangle.CastTree(new ArrayBuffer(16), Vector3.new(0, 0, 0), Vector3.new(0, 0, 1));"
	)
			  .starts_with("error:"));
}
