// `MeshTracker` from both languages: a script points a tracker at a part
// drawing an EditableMesh, tracks a vertex and the closest surface point, and
// casts a ray at the mesh. The geometry is asserted in
// `engine.scene.meshtracker`.

#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>

TEST_SUITE_ID("engine.scripthost.meshtracker")
TEST_DEPENDS("engine.scene.meshtracker")

using engine::ecs::Store;
using engine::script::Language;
using engine::script::MakeRuntime;

namespace {
	std::string Answer(Language language, const std::string &source) {
		engine::scene::EnsureClassTree();
		engine::scene::RegisterSceneClasses();
		Store store("tracker");
		const auto runtime = MakeRuntime(store, language);
		REQUIRE(runtime != nullptr);
		const auto workspace = engine::scene::WorkspaceOf(store);
		INFO(source);
		if (!runtime->Run(source.c_str())) return "error: " + std::string(runtime->LastError());
		return std::string(store.InstanceNameOf(workspace).Text());
	}
}

TEST_CASE("both languages track points on a mesh", "[scripting][meshtracker]") {
	const std::string luau = Answer(Language::Luau, R"(
		local mesh = Instance.new("EditableMesh")
		local a = mesh:AddVertex(Vector3.new(0, 0, 0))
		local b = mesh:AddVertex(Vector3.new(2, 0, 0))
		local c = mesh:AddVertex(Vector3.new(0, 2, 0))
		mesh:AddTriangle(a, b, c)
		local part = Instance.new("MeshPart")
		part.MeshId = mesh.ContentId
		part.Size = Vector3.new(2, 2, 1)
		part.CFrame = CFrame.new(10, 0, 0)
		part.Parent = workspace
		local tracker = Instance.new("MeshTracker")
		tracker.Mesh = part
		tracker.Parent = workspace
		local vertex = tracker:TrackVertex(1)
		local closest = tracker:TrackClosest(Vector3.new(9.5, -0.5, 4))
		local hit = part:RaycastMesh(Vector3.new(9.5, -0.5, 5), Vector3.new(0, 0, -1))
		local surface = tracker:TrackSurface(4, 9)
		workspace.Name = `{tracker.MeshAlive} {tracker.VertexCount} {vertex.Position.X} {vertex.Valid} {closest.Triangle} {closest.Position.Z} {hit.Distance} {#surface} {surface[1].Valid} {part:GetVertexPosition(1).X} {#part:GetVertexPositions()} {part:GetTriangleVertices(0)[3]} {pcall(tracker.GetVertexPosition, tracker, 0)}`
	)");
	CHECK(luau == "true 3 11 true 0 0 5 4 true 11 3 2 false");
}

TEST_CASE("a mesh ray reads the colour of a Material nothing has resolved", "[scripting][meshtracker]") {
	const std::string answer = Answer(Language::Luau, R"(
		local mesh = Instance.new("EditableMesh")
		mesh:AddTriangle(
			mesh:AddVertex(Vector3.new(0, 0, 0)), mesh:AddVertex(Vector3.new(2, 0, 0)), mesh:AddVertex(Vector3.new(0, 2, 0))
		)
		local red = Instance.new("EditableImage")
		red:Resize(1, 1)
		local texel = buffer.create(4)
		buffer.writeu8(texel, 0, 255)
		buffer.writeu8(texel, 3, 255)
		red:FromBuffer(texel)
		local material = Instance.new("Material")
		material.ColorMap = red.ContentId
		local part = Instance.new("MeshPart")
		part.MeshId = mesh.ContentId
		part.Size = Vector3.new(2, 2, 1)
		part.MaterialInstance = material
		part.Parent = workspace
		local function green()
			return part:RaycastMesh(Vector3.new(-0.5, -0.5, 5), Vector3.new(0, 0, -1)).Color.G
		end
		local worn = green()
		part.MaterialInstance = nil
		workspace.Name = `{worn} {green() > 0}`
	)");
	CHECK(answer == "0 true");
}
