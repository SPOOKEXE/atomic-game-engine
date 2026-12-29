// `InstanceGroup`'s methods through a real VM of each language.

#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/meshes/InstanceGroup.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.scripthost.instancegroup")
TEST_TIER("fast")

using namespace engine;
using script::Language;

TEST_CASE("an instance group is filled alike from both languages", "[script][instances]") {
	for (const Language language : {Language::Luau, Language::JavaScript}) {
		scene::RegisterSceneClasses();
		ecs::Store store("instance-group");
		const auto workspace = scene::InstallServices(store);
		const auto runtime = script::MakeRuntime(store, language);
		const char *source = language == Language::Luau ? R"(
local group = Instance.new('InstanceGroup')
group.Name = 'Shoal'
group.Seed = 7
local mesh = Instance.new('InstanceMesh')
mesh.Template = Instance.new('Part')
mesh.Index = 2
mesh.Weight = 3
mesh.ColorVariation = 0.25
mesh.Parent = group
group.Parent = workspace
assert(group:GetPointCount() == 0)
assert(buffer.len(group:GetPoints()) == 0)
assert(group:SetFrames({ CFrame.new(1, 2, 3), CFrame.new(4, 5, 6) * CFrame.Angles(0, math.pi / 2, 0) }, 2))
assert(group:AddFrames({ CFrame.new(7, 8, 9) }))
assert(group:GetPointCount() == 3)
local points = buffer.create(2 * 48)
buffer.writef32(points, 0, 10)
buffer.writef32(points, 48 + 4, 11)
buffer.writef32(points, 48 + 44, 0.5)
assert(group:WritePoints(2, points))
assert(group:GetPointCount() == 4)
assert(not group:WritePoints(9, points))
local read = group:GetPoints()
assert(buffer.len(read) == 4 * 48)
assert(buffer.readf32(read, 3 * 48 + 4) == 11)
assert(buffer.readu32(read, 40) == 2)
buffer.writef32(points, 0, 0 / 0)
assert(not group:SetPoints(points))
assert(not pcall(function() group:SetPoints(buffer.create(47)) end))
assert(not pcall(function() group:SetFrames({ CFrame.new(), 5 }) end))
assert(not pcall(function() group:SetFrames({}, -1) end))
assert(not pcall(function() group:WritePoints(0.5, points) end))
assert(not pcall(function() workspace:GetPointCount() end))
assert(group:GetPointCount() == 4)
)"
														: R"(
const check = (good, what) => { if (!good) throw new Error(what); };
const raises = (body) => { try { body(); } catch (_) { return true; } return false; };
const group = Instance.new('InstanceGroup');
group.Name = 'Shoal';
group.Seed = 7;
const mesh = Instance.new('InstanceMesh');
mesh.Template = Instance.new('Part');
mesh.Index = 2;
mesh.Weight = 3;
mesh.ColorVariation = 0.25;
mesh.Parent = group;
group.Parent = workspace;
check(group.GetPointCount() === 0, 'empty');
check(group.SetFrames([CFrame.new(1, 2, 3), CFrame.new(4, 5, 6).mul(CFrame.Angles(0, Math.PI / 2, 0))], 2), 'frames');
check(group.AddFrames([CFrame.new(7, 8, 9)]), 'add');
check(group.GetPointCount() === 3, 'three');
const bytes = new ArrayBuffer(2 * 48);
const points = new DataView(bytes);
points.setFloat32(0, 10, true);
points.setFloat32(48 + 4, 11, true);
points.setFloat32(48 + 44, 0.5, true);
check(group.WritePoints(2, bytes), 'write');
check(group.GetPointCount() === 4, 'four');
check(!group.WritePoints(9, bytes), 'gap');
points.setFloat32(0, NaN, true);
check(!group.SetPoints(bytes), 'nan');
check(raises(() => group.SetPoints(new ArrayBuffer(47))), 'odd');
check(raises(() => group.SetFrames([CFrame.new(), 5])), 'mixed');
check(raises(() => group.SetFrames([], -1)), 'negative');
check(raises(() => group.WritePoints(0.5, bytes)), 'fraction');
check(raises(() => workspace.GetPointCount()), 'class');
check(group.GetPointCount() === 4, 'kept');
)";
		const bool ran = runtime->Run(source, "instance-group");
		INFO(runtime->LastError());
		REQUIRE(ran);

		const auto entity = store.FindFirstChild(workspace, "Shoal");
		const auto *group = store.Get<scene::InstanceGroup>(entity);
		REQUIRE(group != nullptr);
		CHECK(group->Seed == 7);
		const auto points = scene::InstancePointsOf(*group);
		REQUIRE(points.size() == 4);
		CHECK(points[1].Position == core::Vector3{4, 5, 6});
		CHECK(points[1].Turn.Y > 0.7f);
		CHECK(points[1].Mesh == 2);
		CHECK(points[2].Position == core::Vector3{10, 0, 0});
		CHECK(points[3].Position == core::Vector3{0, 11, 0});
		CHECK(points[3].Value == 0.5f);
		const auto meshes = scene::InstanceMeshesOf(store, entity);
		REQUIRE(meshes.size() == 1);
		CHECK(meshes[0].Weight == 3.0f);
		CHECK(meshes[0].ColourVariation == 0.25f);

		store.SetAdoptOnly(true);
		CHECK_FALSE(runtime->Run(
			language == Language::Luau ? "workspace:FindFirstChild('Shoal'):SetFrames({})"
									   : "workspace.FindFirstChild('Shoal').SetFrames([]);",
			"instance-group-replica"
		));
		CHECK(scene::InstancePointCount(*group) == 4);
	}
}
