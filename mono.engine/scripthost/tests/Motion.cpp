// Motion libraries, clip compression, rig profiles, morph targets and faces
// from both languages: the same calls give the same answers, and a wrong
// argument is an error that says what was wrong. What the numbers mean is
// asserted in `engine.assets` and `engine.scene`.

#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/MotionMatching.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.scripthost.motion")
TEST_DEPENDS("engine.scene.faces")
TEST_DEPENDS("engine.assets.pose-database")

using engine::ecs::Store;
using engine::script::Language;
using engine::script::MakeRuntime;

namespace scripthost_motion_test {
	std::string Answer(Language language, const std::string &source) {
		engine::scene::EnsureClassTree();
		engine::scene::RegisterSceneClasses();
		Store store("motion");
		const auto runtime = MakeRuntime(store, language);
		REQUIRE(runtime != nullptr);
		const auto workspace = engine::scene::WorkspaceOf(store);
		if (!runtime->Run(source.c_str())) return "error: " + std::string(runtime->LastError());
		return std::string(store.InstanceNameOf(workspace).Text());
	}
}

TEST_CASE("both languages bake, squeeze and retarget the built-in walking", "[scripting][animation]") {
	using namespace scripthost_motion_test;
	const std::string luau = Answer(Language::Luau, R"(
		local database = Instance.new("MotionDatabase")
		database.Parent = workspace
		database:BuildLocomotion(nil, 0)
		local clips = database:GetClips()
		local plain = database:FindFirstChild("Run").AnimationBuffer
		local before = plain.DataSize
		local worst = plain:CompressClip(nil, 0.01)

		-- A rig with other names and longer limbs, facing the same way.
		local body = Instance.new("SkinnedMeshPart")
		body.RigId = "Tall"
		body.Parent = workspace
		local bones = {}
		for index, joint in database:GetLocomotionRig() do
			local bone = Instance.new("Bone")
			bone.Name = "mixamorig:" .. joint.Name
			bone.RestCFrame = CFrame.new(joint.Rest.Position * 1.5)
			bone.Parent = if joint.Parent == 0 then body else bones[joint.Parent]
			bones[index] = bone
		end
		body.JointCount = #bones
		body:SetBones(bones)
		local profile = Instance.new("RetargetProfile")
		profile.Parent = workspace
		local early = pcall(function() profile:GetBones() end)
		local matched = profile:MatchRigs(nil, body)
		profile:SetBone("Neck", nil)
		local left = #profile:GetBones()
		profile:SetBone("Neck", "mixamorig:Neck", CFrame.Angles(0.1, 0, 0))
		local tall = Instance.new("MotionDatabase")
		tall.Name = "Tall"
		tall.Parent = workspace
		local made = profile:RetargetClip(database:FindFirstChild("Run"), tall)
		tall:BuildFromClips(body, { Looped = { "Run" }, LeftFoot = "mixamorig:LeftFoot", RightFoot = "mixamorig:RightFoot",
			Hips = "mixamorig:Hips", EndingWeight = 0 })
		local bad, why = pcall(function() tall:BuildFromClips(body, { SampleRat = 1 }) end)
		local wrong = pcall(function() profile:SetBone("Tail", "mixamorig:Neck") end)
		workspace.Name = `{#clips} {clips[1].Name} {plain.DataSize < before / 4} {worst > 0 and worst <= 0.01} `
			.. `{early} {matched} {left} {#profile:GetBones()} {made.Name} {made.Parent.Name} `
			.. `{#tall:GetClips()} {tall:GetClips()[1].Looped} {bad} {string.find(why, "SampleRat") ~= nil} {wrong}`
	)");
	const std::string javascript = Answer(Language::JavaScript, R"(
		const database = Instance.new("MotionDatabase");
		database.Parent = workspace;
		database.BuildLocomotion(undefined, 0);
		const clips = database.GetClips();
		const plain = database.FindFirstChild("Run").AnimationBuffer;
		const before = plain.DataSize;
		const worst = plain.CompressClip(undefined, 0.01);
		const body = Instance.new("SkinnedMeshPart");
		body.RigId = "Tall";
		body.Parent = workspace;
		const bones = [];
		for (const joint of database.GetLocomotionRig()) {
			const bone = Instance.new("Bone");
			bone.Name = "mixamorig:" + joint.Name;
			const at = joint.Rest.Position;
			bone.RestCFrame = CFrame.new(at.X * 1.5, at.Y * 1.5, at.Z * 1.5);
			bone.Parent = joint.Parent === 0 ? body : bones[joint.Parent - 1];
			bones.push(bone);
		}
		body.JointCount = bones.length;
		body.SetBones(bones);
		const attempt = (run) => { try { run(); return [true, ""]; } catch (error) { return [false, String(error)]; } };
		const profile = Instance.new("RetargetProfile");
		profile.Parent = workspace;
		const early = attempt(() => profile.GetBones())[0];
		const matched = profile.MatchRigs(undefined, body);
		profile.SetBone("Neck", undefined);
		const left = profile.GetBones().length;
		profile.SetBone("Neck", "mixamorig:Neck", CFrame.Angles(0.1, 0, 0));
		const tall = Instance.new("MotionDatabase");
		tall.Name = "Tall";
		tall.Parent = workspace;
		const made = profile.RetargetClip(database.FindFirstChild("Run"), tall);
		tall.BuildFromClips(body, { Looped: ["Run"], LeftFoot: "mixamorig:LeftFoot", RightFoot: "mixamorig:RightFoot",
			Hips: "mixamorig:Hips", EndingWeight: 0 });
		const [bad, why] = attempt(() => tall.BuildFromClips(body, { SampleRat: 1 }));
		const wrong = attempt(() => profile.SetBone("Tail", "mixamorig:Neck"))[0];
		workspace.Name = `${clips.length} ${clips[0].Name} ${plain.DataSize < before / 4} ${worst > 0 && worst <= 0.01} `
			+ `${early} ${matched} ${left} ${profile.GetBones().length} ${made.Name} ${made.Parent.Name} `
			+ `${tall.GetClips().length} ${tall.GetClips()[0].Looped} ${bad} ${why.includes("SampleRat")} ${wrong}`;
	)");
	CHECK(luau == "73 Idle true true false 18 17 18 Run Tall 1 true false true false");
	CHECK(javascript == luau);
}

// The finished walking is kept between worlds, and a database with clips of the
// caller's own is built from what it holds instead. Both must be the bytes a
// build from the stored clips gives.
TEST_CASE(
	"the built-in walking is the same bytes baked, kept or built from its clips", "[scripting][animation]"
) {
	using namespace scripthost_motion_test;
	engine::scene::EnsureClassTree();
	engine::scene::RegisterSceneClasses();
	const auto run = [](const char *extra) {
		Store store("motion bytes");
		const auto runtime = MakeRuntime(store, Language::Luau);
		REQUIRE(runtime != nullptr);
		const bool ran = runtime->Run((std::string(R"(
			local database = Instance.new("MotionDatabase")
			database.Name = "Walking"
			database.Parent = workspace
			-- A bound no other test asks for, so the first build here is a real one.
			database:BuildLocomotion(nil, 0.021)
		)") + extra)
										  .c_str());
		INFO(runtime->LastError());
		REQUIRE(ran);
		std::vector<std::vector<std::byte>> bytes;
		store.Each<const engine::scene::MotionDatabase>(
			[&](engine::ecs::Entity, const engine::scene::MotionDatabase &row) { bytes.push_back(row.Data); }
		);
		REQUIRE(bytes.size() == 1);
		REQUIRE_FALSE(bytes.front().empty());
		return bytes.front();
	};
	const std::vector<std::byte> baked = run("");
	CHECK(run("") == baked);
	CHECK(run("database:BuildLocomotion(nil, 0.021)") == baked);
	const char *looped = R"(
		local looped = {}
		for _, clip in database:GetClips() do
			if clip.Looped then table.insert(looped, clip.Name) end
		end
		database:BuildFromClips(nil, { Looped = looped })
	)";
	CHECK(run(looped) == baked);

	const std::string own = R"(
		local mine = database:FindFirstChild("Run"):Clone()
		mine.Name = "Mine"
		mine.Parent = database
	)";
	const std::vector<std::byte> mixed = run((own + "database:BuildLocomotion(nil, 0.021)").c_str());
	CHECK(mixed.size() > baked.size());
	CHECK(run((own + looped).c_str()) == mixed);
}

TEST_CASE("both languages shape a mesh and make a face talk", "[scripting][animation][faces]") {
	using namespace scripthost_motion_test;
	const std::string luau = Answer(Language::Luau, R"(
		local mesh = Instance.new("EditableMesh")
		local a = mesh:AddVertex(Vector3.new(0, 0, 0))
		local b = mesh:AddVertex(Vector3.new(1, 0, 0))
		local c = mesh:AddVertex(Vector3.new(0, 1, 0))
		mesh:AddTriangle(a, b, c)
		mesh:SetMorphTarget("jawOpen", { c }, { Vector3.new(0, -0.5, 0) })
		mesh:SetMorphTarget("gone", { a }, { Vector3.new(0, 1, 0) })
		mesh:SetMorphTarget("gone")
		mesh.Parent = workspace
		local short = pcall(function() mesh:SetMorphTarget("bad", { a, b }, { Vector3.zero }) end)
		local missing = pcall(function() mesh:SetMorphTarget("bad", { 99 }, { Vector3.zero }) end)
		local part = Instance.new("MeshPart")
		part.Parent = workspace
		part:SetMorphWeight("jawOpen", 0.5)
		local set = part:GetMorphWeight("jawOpen")
		part:SetMorphWeight("jawOpen", nil)
		local cleared = part:GetMorphWeight("jawOpen")
		local wild = pcall(function() part:SetMorphWeight("jawOpen", 0 / 0) end)

		local face = Instance.new("FaceController")
		face.Parent = part
		local before = #face:GetPoses()
		face:SetPose("Smirk", { mouthSmileLeft = 0.75 })
		local quiet = face:IsSpeaking()
		face:SayLine({ { Time = 0, Viseme = "aa" }, { Time = 0.2, Viseme = "ou", Weight = 0.5 } }, 1)
		local speaking = face:IsSpeaking()
		face:SayLine()
		local cue = pcall(function() face:SayLine({ { Time = -1, Viseme = "aa" } }) end)
		workspace.Name = `{#mesh:GetMorphTargets()} {mesh:GetMorphTargets()[1]} {short} {missing} {set} {cleared} {wild} `
			.. `{#face:GetPoses() - before} {face:GetPose("Smirk").mouthSmileLeft} {quiet} {speaking} {face:IsSpeaking()} {cue}`
	)");
	const std::string javascript = Answer(Language::JavaScript, R"(
		const attempt = (run) => { try { run(); return true; } catch (error) { return false; } };
		const mesh = Instance.new("EditableMesh");
		const a = mesh.AddVertex(Vector3.new(0, 0, 0));
		const b = mesh.AddVertex(Vector3.new(1, 0, 0));
		const c = mesh.AddVertex(Vector3.new(0, 1, 0));
		mesh.AddTriangle(a, b, c);
		mesh.SetMorphTarget("jawOpen", [c], [Vector3.new(0, -0.5, 0)]);
		mesh.SetMorphTarget("gone", [a], [Vector3.new(0, 1, 0)]);
		mesh.SetMorphTarget("gone");
		mesh.Parent = workspace;
		const short = attempt(() => mesh.SetMorphTarget("bad", [a, b], [Vector3.new(0, 0, 0)]));
		const missing = attempt(() => mesh.SetMorphTarget("bad", [99], [Vector3.new(0, 0, 0)]));
		const part = Instance.new("MeshPart");
		part.Parent = workspace;
		part.SetMorphWeight("jawOpen", 0.5);
		const set = part.GetMorphWeight("jawOpen");
		part.SetMorphWeight("jawOpen", undefined);
		const cleared = part.GetMorphWeight("jawOpen");
		const wild = attempt(() => part.SetMorphWeight("jawOpen", NaN));
		const face = Instance.new("FaceController");
		face.Parent = part;
		const before = face.GetPoses().length;
		face.SetPose("Smirk", { mouthSmileLeft: 0.75 });
		const quiet = face.IsSpeaking();
		face.SayLine([{ Time: 0, Viseme: "aa" }, { Time: 0.2, Viseme: "ou", Weight: 0.5 }], 1);
		const speaking = face.IsSpeaking();
		face.SayLine();
		const cue = attempt(() => face.SayLine([{ Time: -1, Viseme: "aa" }]));
		workspace.Name = `${mesh.GetMorphTargets().length} ${mesh.GetMorphTargets()[0]} ${short} ${missing} ${set} ${cleared} ${wild} `
			+ `${face.GetPoses().length - before} ${face.GetPose("Smirk").mouthSmileLeft} ${quiet} ${speaking} ${face.IsSpeaking()} ${cue}`;
	)");
	CHECK(luau == "1 jawOpen false false 0.5 0 false 1 0.75 false true false false");
	CHECK(javascript == luau);
}
