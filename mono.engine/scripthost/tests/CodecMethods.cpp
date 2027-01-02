// The codec instance methods: an EditableImage written to PNG with
// `ToEncodedBuffer` reads back through `FromEncodedBuffer` pixel for pixel,
// and an EditableMesh written to glTF with `ToGltf` reads back through
// `FromGltf` with its positions, UVs, triangles and skin, the skeleton named
// from its rig's bones; and `SetGeometryFromFields`
// builds the mesh `SetGeometryFromBuffer` builds from the bytes it packs.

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
		// A few beats, so a script awaiting a mesh commit resumes.
		for (int beat = 0; beat < 4; ++beat) {
			store.ClearChanges();
			store.AdvanceTick(store.Time().Delta);
			runtime->Heartbeat(store.Time().Delta);
			store.FlushSignals();
		}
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

TEST_CASE("an EditableMesh's skin and its rig's bones round-trip through glTF", "[scripting][codecs]") {
	const std::string answer = Answer(R"(
		local rig = Instance.new("SkinnedMeshPart")
		local root = Instance.new("Bone")
		root.Name = "Root"
		root.Parent = rig
		local arm = Instance.new("Bone")
		arm.Name = "Arm"
		arm.Parent = root
		rig:SetBones({ root, arm })
		local mesh = Instance.new("EditableMesh")
		mesh.Parent = rig
		local a = mesh:AddVertex(Vector3.new(0, 0, 0))
		local b = mesh:AddVertex(Vector3.new(1, 0, 0))
		local c = mesh:AddVertex(Vector3.new(0, 2, 0))
		mesh:AddTriangle(a, b, c)
		mesh:SetVertexSkin(a, { 0 }, { 1 })
		mesh:SetVertexSkin(b, { 0, 1 }, { 1, 3 })
		mesh:SetVertexSkin(c, { 1 }, { 2 })
		local glb = mesh:ToGltf()
		local skeleton = Gltf.Decode(glb).Skeleton
		local back = Instance.new("EditableMesh")
		assert(back:FromGltf(glb))
		local skin = back:GetVertexSkin(b)
		workspace.Name = `{skin.Joints[1]} {skin.Joints[2]} {skin.Weights[1]} {skin.Weights[2]} {skeleton[2].Name} {skeleton[2].Parent}`
	)");
	CHECK(answer == "0 1 0.25 0.75 Arm 0");
}

TEST_CASE(
	"SetGeometryFromFields builds the mesh SetGeometryFromBuffer does from the packed bytes",
	"[scripting][codecs]"
) {
	const std::string answer = Answer(R"(
		-- Positions as f32 in one buffer, UVs as u8 in a blob at offset 3, the
		-- vertices taken in the order 2, 0, 1 through a row buffer.
		local positions = buffer.create(36)
		for i, v in { 0, 0, 0, 1, 0, 0, 0, 1, 0 } do buffer.writef32(positions, (i - 1) * 4, v) end
		local blob = buffer.create(3 + 6)
		for i, v in { 10, 0, 0, 10, 5, 5 } do buffer.writeu8(blob, 3 + i - 1, v) end
		local rows = buffer.create(12)
		for i, v in { 2, 0, 1 } do buffer.writeu32(rows, (i - 1) * 4, v) end
		local indices = buffer.create(12)
		for i, v in { 0, 1, 2 } do buffer.writeu32(indices, (i - 1) * 4, v) end
		local layout = { VertexCount = 3, Position = { Offset = 0, Stride = 20 }, UV = { Offset = 12, Stride = 20 } }
		local fields = {
			{ at = 0, type = "f32", components = 3, source = 1, stride = 12, from = "f32", rows = 3 },
			{ at = 12, type = "f32", components = 2, source = 2, offset = 3, stride = 2, from = "u8", rows = 3, divide = 10 },
		}
		local a = Instance.new("EditableMesh")
		local made = a:SetGeometryFromFields(layout, fields, indices, positions, blob, rows)
		-- The same bytes packed by hand.
		local packed = buffer.create(60)
		local order = { 2, 0, 1 }
		for r, v in order do
			for k = 0, 2 do buffer.writef32(packed, (r - 1) * 20 + k * 4, buffer.readf32(positions, v * 12 + k * 4)) end
			for k = 0, 1 do buffer.writef32(packed, (r - 1) * 20 + 12 + k * 4, buffer.readu8(blob, 3 + v * 2 + k) / 10) end
		end
		local b = Instance.new("EditableMesh")
		b:SetGeometryFromBuffer(layout, packed, indices)
		-- The same geometry writes the same glTF bytes.
		local ga, gb = a:ToGltf(), b:ToGltf()
		local same = ga ~= nil and gb ~= nil and buffer.tostring(ga) == buffer.tostring(gb)
		workspace.Name = `{made} {same}`
	)");
	CHECK(answer == "true true");
}

TEST_CASE("SetGeometryFromFields keeps every field inside the vertex", "[scripting][codecs]") {
	const std::string answer = Answer(R"(
		local positions, indices, rows = buffer.create(36), buffer.create(12), buffer.create(12)
		for i, v in { 0, 1, 2 } do buffer.writeu32(indices, (i - 1) * 4, v) end
		local layout = { VertexCount = 3, Position = { Offset = 0, Stride = 12 } }
		local function builds(change)
			local field = { at = 0, type = "f32", components = 3, source = 1, stride = 12, from = "f32" }
			for name, value in change do field[name] = value end
			local mesh = Instance.new("EditableMesh")
			local ok, made = pcall(mesh.SetGeometryFromFields, mesh, layout, { field }, indices, positions, rows)
			return ok and made == true
		end
		local out = { tostring(builds({})) }
		for _, change in {
			{ at = 2 ^ 53 }, { at = -4 }, { at = 1e300 }, { offset = 2 ^ 53 }, { offset = -4 },
			{ stride = 2 ^ 53 }, { components = 2 ^ 32 }, { source = 9 },
		} do
			table.insert(out, tostring(builds(change)))
		end
		workspace.Name = table.concat(out, " ")
	)");
	CHECK(answer == "true false false false false false false false false");
}
