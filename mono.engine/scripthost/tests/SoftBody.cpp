// `SoftBody` from both languages: a script makes a mesh soft, the world steps
// it, and the body's methods read and poke it. The solver is asserted in
// `engine.deform.softbody`.

#include <engine/deform/SoftBodySystem.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>

TEST_SUITE_ID("engine.scripthost.softbody")
TEST_DEPENDS("engine.deform.softbody")

using engine::ecs::Store;
using engine::script::Language;
using engine::script::MakeRuntime;

namespace {
	std::string Answer(Language language, const std::string &build, const std::string &read) {
		engine::scene::EnsureClassTree();
		engine::scene::RegisterSceneClasses();
		Store store("soft");
		const auto runtime = MakeRuntime(store, language);
		REQUIRE(runtime != nullptr);
		const auto workspace = engine::scene::WorkspaceOf(store);
		if (!runtime->Run(build.c_str())) return "error: " + std::string(runtime->LastError());
		for (int i = 0; i < 2; ++i)
			engine::deform::StepSoftBodies(store, 1.0f / 60.0f, false);
		if (!runtime->Run(read.c_str())) return "error: " + std::string(runtime->LastError());
		return std::string(store.InstanceNameOf(workspace).Text());
	}

	const char *BUILD_LUAU = R"(
		local mesh = Instance.new("EditableMesh")
		local p = {}
		for _, v in { Vector3.new(1, 0, 0), Vector3.new(-1, 0, 0), Vector3.new(0, 1, 0), Vector3.new(0, -1, 0), Vector3.new(0, 0, 1), Vector3.new(0, 0, -1) } do
			table.insert(p, mesh:AddVertex(v))
		end
		for _, t in { {1, 3, 5}, {3, 2, 5}, {2, 4, 5}, {4, 1, 5}, {3, 1, 6}, {2, 3, 6}, {4, 2, 6}, {1, 4, 6} } do
			mesh:AddTriangle(p[t[1]], p[t[2]], p[t[3]])
		end
		local part = Instance.new("MeshPart")
		part.MeshId = mesh.ContentId
		part.Size = Vector3.new(2, 2, 2)
		part.Parent = workspace
		local body = Instance.new("SoftBody")
		body.Mesh = part
		body.Gravity = Vector3.zero
		body.Name = "Jelly"
		body.Parent = workspace
	)";
}

TEST_CASE("a script reads and pokes a soft body", "[scripting][softbody]") {
	const std::string luau = Answer(Language::Luau, BUILD_LUAU, R"(
		local body = workspace:FindFirstChild("Jelly")
		local moved = body:Poke(Vector3.new(1, 0, 0), 0.5, Vector3.new(-5, 0, 0))
		workspace.Name = `{#body:GetDeformedVertices()} {#body:GetDisplacements()} {moved}`
	)");
	CHECK(luau == "6 6 1");
}
