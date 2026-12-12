// IK bone controllers from both languages: a script builds an arm, points a
// controller at a target, solves it by hand and reads the interpolation
// record. The solve is asserted in `engine.scene.bonecontrollers`.

#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>

TEST_SUITE_ID("engine.scripthost.bonecontrollers")
TEST_DEPENDS("engine.scene.bonecontrollers")

using engine::ecs::Store;
using engine::script::Language;
using engine::script::MakeRuntime;

namespace {
	std::string Answer(Language language, const std::string &source) {
		engine::scene::EnsureClassTree();
		engine::scene::RegisterSceneClasses();
		Store store("ik");
		const auto runtime = MakeRuntime(store, language);
		REQUIRE(runtime != nullptr);
		const auto workspace = engine::scene::WorkspaceOf(store);
		INFO(source);
		if (!runtime->Run(source.c_str())) return "error: " + std::string(runtime->LastError());
		return std::string(store.InstanceNameOf(workspace).Text());
	}
}

TEST_CASE("both languages build and solve an IK chain", "[scripting][ik]") {
	const std::string luau = Answer(Language::Luau, R"(
		local rig = Instance.new("Part")
		rig.Parent = workspace
		local parent, bones = rig, {}
		for i = 1, 3 do
			local bone = Instance.new("Bone")
			bone.RestCFrame = CFrame.new(0, if i == 1 then 0 else 1, 0)
			bone.Parent = parent
			parent = bone
			table.insert(bones, bone)
		end
		local target = Instance.new("Part")
		target.CFrame = CFrame.new(1.2, 1.2, 0)
		target.Parent = workspace
		local custom = Instance.new("IKCustomBoneController")
		custom.Target = target
		custom.AutoTick = false
		custom.Parent = workspace
		local set = custom:SetChain(bones)
		local solved = custom:Solve()
		local rows = custom:GetBoneInterpolations(0.5)
		workspace.Name = `{set} {solved} {#custom:GetChain()} {#rows} {rows[1].Index} {rows[3].Interpolated ~= nil}`
	)");
	const std::string javascript = Answer(Language::JavaScript, R"(
		const rig = Instance.new("Part");
		rig.Parent = workspace;
		let parent = rig;
		const bones = [];
		for (let i = 0; i < 3; ++i) {
			const bone = Instance.new("Bone");
			bone.RestCFrame = CFrame.new(0, i === 0 ? 0 : 1, 0);
			bone.Parent = parent;
			parent = bone;
			bones.push(bone);
		}
		const target = Instance.new("Part");
		target.CFrame = CFrame.new(1.2, 1.2, 0);
		target.Parent = workspace;
		const custom = Instance.new("IKCustomBoneController");
		custom.Target = target;
		custom.AutoTick = false;
		custom.Parent = workspace;
		const set = custom.SetChain(bones);
		const solved = custom.Solve();
		const rows = custom.GetBoneInterpolations(0.5);
		workspace.Name = `${set} ${solved} ${custom.GetChain().length} ${rows.length} ${rows[0].Index} ${rows[2].Interpolated !== undefined}`;
	)");
	CHECK(luau == "true true 3 3 1 true");
	CHECK(javascript == luau);
}
