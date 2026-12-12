// `GeometryService` from both languages: build a tube, cap and merge it, and
// apply the result to an EditableMesh. The operations are asserted in
// `engine.core.meshops`.

#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>

TEST_SUITE_ID("engine.scripthost.geometryservice")
TEST_DEPENDS("engine.core.meshops")

using engine::ecs::Store;
using engine::script::Language;
using engine::script::MakeRuntime;

namespace {
	std::string Answer(Language language, const std::string &source) {
		engine::scene::EnsureClassTree();
		engine::scene::RegisterSceneClasses();
		Store store("geometry");
		const auto runtime = MakeRuntime(store, language);
		REQUIRE(runtime != nullptr);
		const auto workspace = engine::scene::WorkspaceOf(store);
		INFO(source);
		if (!runtime->Run(source.c_str())) return "error: " + std::string(runtime->LastError());
		return std::string(store.InstanceNameOf(workspace).Text());
	}
}

TEST_CASE("both languages build geometry and apply it", "[scripting][geometryservice]") {
	const std::string luau = Answer(Language::Luau, R"(
		local G = GeometryService
		local tube = G:Tube({ Vector3.new(0, 0, 0), Vector3.new(0, 2, 0) }, 0.5, 6)
		local cap = G:Cap({ Vector3.new(1, 0, 0), Vector3.new(0, 0, -1), Vector3.new(-1, 0, 0) }, 0.2)
		local merged = G:Merge(tube, cap)
		local points = G:Scatter(merged, 5, 1)
		local mesh = Instance.new("EditableMesh")
		local applied = G:ApplyTo(G:Subdivide(merged), mesh)
		workspace.Name = `{#tube.Positions} {#merged.Positions} {#points} {applied}`
	)");
	const std::string javascript = Answer(Language::JavaScript, R"(
		const G = GeometryService;
		const tube = G.Tube([Vector3.new(0, 0, 0), Vector3.new(0, 2, 0)], 0.5, 6);
		const cap = G.Cap([Vector3.new(1, 0, 0), Vector3.new(0, 0, -1), Vector3.new(-1, 0, 0)], 0.2);
		const merged = G.Merge(tube, cap);
		const points = G.Scatter(merged, 5, 1);
		const mesh = Instance.new("EditableMesh");
		const applied = G.ApplyTo(G.Subdivide(merged), mesh);
		workspace.Name = `${tube.Positions.length} ${merged.Positions.length} ${points.length} ${applied}`;
	)");
	CHECK(luau == "12 16 5 true");
	CHECK(javascript == luau);
}

TEST_CASE("a mesh naming a missing vertex raises", "[scripting][geometryservice]") {
	CHECK(
		Answer(
			Language::Luau,
			"GeometryService:Subdivide({ Positions = { Vector3.new() }, Indices = { 0, 1, 2 } })"
		)
			.find("Indices") != std::string::npos
	);
}
