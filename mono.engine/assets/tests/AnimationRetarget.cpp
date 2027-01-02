#include <engine/assets/AnimationPose.hpp>
#include <engine/assets/AnimationRetarget.hpp>
#include <engine/assets/LocomotionSet.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <numbers>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.assets.animation-retarget")

namespace {
	using namespace engine;
	using core::CFrame;
	using core::Vector3;

	constexpr float PI = std::numbers::pi_v<float>;
	constexpr float TALLER = 1.5f;

	// The locomotion rig as another tool might have made it: Mixamo's names, half
	// as tall again, facing +Z, arms out to the sides, every bone's own axes
	// turned some odd way, a clavicle and an unpaired helper added.
	std::vector<assets::MeshJoint> Foreign() {
		static const std::map<std::string, std::string> NAMES{
			{"Root", "Root"},
			{"Hips", "mixamorig:Hips"},
			{"Spine", "mixamorig:Spine"},
			{"Chest", "mixamorig:Spine1"},
			{"Neck", "mixamorig:Neck"},
			{"Head", "mixamorig:Head"},
			{"LeftUpperArm", "mixamorig:LeftArm"},
			{"LeftLowerArm", "mixamorig:LeftForeArm"},
			{"LeftHand", "mixamorig:LeftHand"},
			{"RightUpperArm", "mixamorig:RightArm"},
			{"RightLowerArm", "mixamorig:RightForeArm"},
			{"RightHand", "mixamorig:RightHand"},
			{"LeftUpperLeg", "mixamorig:LeftUpLeg"},
			{"LeftLowerLeg", "mixamorig:LeftLeg"},
			{"LeftFoot", "mixamorig:LeftFoot"},
			{"RightUpperLeg", "mixamorig:RightUpLeg"},
			{"RightLowerLeg", "mixamorig:RightLeg"},
			{"RightFoot", "mixamorig:RightFoot"},
		};
		const std::vector<assets::MeshJoint> rig = assets::LocomotionRig();
		const std::vector<CFrame> still(rig.size());
		std::vector<CFrame> placed(rig.size());
		assets::PlaceJoints(rig, still, placed);
		const CFrame about = CFrame::FromAxisAngle(Vector3::YAxis, PI);
		std::vector<CFrame> world;
		for (size_t joint = 0; joint < rig.size(); joint++) {
			Vector3 at = placed[joint].Position;
			const bool left = rig[joint].Name.starts_with("Left"),
					   right = rig[joint].Name.starts_with("Right");
			const bool arm = rig[joint].Name.ends_with("Arm") || rig[joint].Name.ends_with("Hand");
			if (arm) {
				const Vector3 shoulder =
					placed[assets::JointNamed(rig, left ? "LeftUpperArm" : "RightUpperArm")].Position;
				const float along = shoulder.Y - at.Y;
				at = shoulder + Vector3{left ? -along : along, 0, 0};
			}
			(void)right;
			CFrame frame = CFrame::Angles(0.3f * float(joint), 0.7f * float(joint), -0.2f * float(joint));
			frame.Position = about.VectorToWorldSpace(at * TALLER);
			world.push_back(joint == 0 ? CFrame{} : frame);
		}
		std::vector<assets::MeshJoint> foreign{{"Root", assets::MeshJoint::NO_PARENT, {}, {}}};
		foreign.push_back({"ik_helper", 0, CFrame(Vector3{0, 1, 0}), {}});
		std::vector<uint16_t> slot(rig.size(), 0);
		for (size_t joint = 1; joint < rig.size(); joint++) {
			slot[joint] = static_cast<uint16_t>(foreign.size());
			foreign.push_back(
				{NAMES.at(rig[joint].Name),
				 slot[rig[joint].Parent],
				 world[rig[joint].Parent].Inverse() * world[joint],
				 {}}
			);
		}
		REQUIRE(assets::ValidRig(foreign));
		return foreign;
	}

	std::vector<Vector3>
	Placed(const std::vector<assets::MeshJoint> &rig, const assets::AnimationData &clip, float time) {
		std::vector<CFrame> offsets(rig.size()), placed(rig.size());
		assets::SampleOffsets(clip, time, offsets);
		assets::PlaceJoints(rig, offsets, placed);
		std::vector<Vector3> points;
		for (const CFrame &frame : placed)
			points.push_back(frame.Position);
		return points;
	}
}

TEST_CASE("a clip lands on a rig with other names, sizes, axes and rest", "[assets][animation]") {
	const std::vector<assets::MeshJoint> source = assets::LocomotionRig(), target = Foreign();
	assets::RetargetMap map;
	map.Bones = assets::MatchBones(source, target);
	REQUIRE(map.Bones.size() == source.size());
	// Longer by half in every bone, so it stands and strides half as much again.
	CHECK(std::abs(assets::TravelScaleOf(source, target, map) - TALLER) < 1e-3f);

	const std::vector<assets::LocomotionClip> clips = assets::MakeLocomotionSet();
	float worst = 0.0f, back = 0.0f;
	for (const std::string_view name : {"Idle", "Run", "WalkLeft", "JogStopLeft", "RunCutAbout"}) {
		const auto found = std::ranges::find(clips, name, &assets::LocomotionClip::Name);
		REQUIRE(found != clips.end());
		CAPTURE(name);
		assets::AnimationData moved;
		std::string error;
		REQUIRE(assets::RetargetClip(source, target, map, found->Clip, moved, error));
		CHECK(moved.Curves.size() == found->Clip.Curves.size());
		CHECK(moved.Markers.size() == found->Clip.Markers.size());

		// The target faces the other way, so every joint sits where the source's
		// does, turned about and half as far again.
		assets::RetargetMap home;
		home.Bones = assets::MatchBones(target, source);
		assets::AnimationData returned;
		REQUIRE(assets::RetargetClip(target, source, home, moved, returned, error));
		for (const float at : {0.0f, 0.31f, 0.77f, 1.0f}) {
			const float time = found->Clip.Duration * at;
			const std::vector<Vector3> before = Placed(source, found->Clip, time);
			const std::vector<Vector3> after = Placed(target, moved, time);
			const std::vector<Vector3> again = Placed(source, returned, time);
			for (const assets::RetargetBone &bone : map.Bones) {
				const Vector3 want = before[assets::JointNamed(source, bone.Source)] * TALLER;
				const Vector3 got = after[assets::JointNamed(target, bone.Target)];
				worst = std::max(worst, (got - Vector3{-want.X, want.Y, -want.Z}).Magnitude());
			}
			for (size_t joint = 0; joint < source.size(); joint++)
				back = std::max(back, (again[joint] - before[joint]).Magnitude());
		}
	}
	INFO("worst joint " << worst << " metres off on the target, " << back << " after coming back");
	CHECK(worst < 0.02f);
	CHECK(back < 0.02f);

	// An adjustment turns the bone it names, and the forearm below keeps its own aim.
	const auto idle = std::ranges::find(clips, "Idle", &assets::LocomotionClip::Name);
	assets::AnimationData plain, turned;
	std::string error;
	REQUIRE(assets::RetargetClip(source, target, map, idle->Clip, plain, error));
	const auto arm = std::ranges::find(map.Bones, "LeftUpperArm", &assets::RetargetBone::Source);
	REQUIRE(arm != map.Bones.end());
	arm->Adjust = CFrame::FromAxisAngle(Vector3::ZAxis, 0.5f);
	REQUIRE(assets::RetargetClip(source, target, map, idle->Clip, turned, error));
	const uint16_t elbow = assets::JointNamed(target, "mixamorig:LeftForeArm");
	const uint16_t hand = assets::JointNamed(target, "mixamorig:LeftHand");
	const auto one = Placed(target, plain, 1.0f), other = Placed(target, turned, 1.0f);
	CHECK((one[elbow] - other[elbow]).Magnitude() > 0.3f);
	CHECK(((one[hand] - one[elbow]) - (other[hand] - other[elbow])).Magnitude() < 1e-3f);
}

TEST_CASE("bones pair across naming schemes, and a bad map is refused by name", "[assets][animation]") {
	const std::vector<assets::MeshJoint> source = assets::LocomotionRig();
	const auto rig = [](std::initializer_list<const char *> names) {
		std::vector<assets::MeshJoint> made;
		for (const char *name : names)
			made.push_back({name, made.empty() ? assets::MeshJoint::NO_PARENT : uint16_t(0), {}, {}});
		return made;
	};
	const auto paired = [&](const std::vector<assets::MeshJoint> &target, std::string_view bone) {
		for (const assets::RetargetBone &pair : assets::MatchBones(source, target))
			if (pair.Target == bone) return pair.Source;
		return std::string("none");
	};
	const auto unreal = rig(
		{"root",
		 "pelvis",
		 "spine_01",
		 "spine_02",
		 "spine_03",
		 "clavicle_l",
		 "upperarm_l",
		 "lowerarm_l",
		 "hand_l",
		 "thigh_r",
		 "calf_r",
		 "foot_r",
		 "ball_r"}
	);
	CHECK(paired(unreal, "pelvis") == "Hips");
	CHECK(paired(unreal, "spine_01") == "Spine");
	CHECK(paired(unreal, "spine_03") == "Chest");
	CHECK(paired(unreal, "spine_02") == "none");
	CHECK(paired(unreal, "clavicle_l") == "none");
	CHECK(paired(unreal, "upperarm_l") == "LeftUpperArm");
	CHECK(paired(unreal, "calf_r") == "RightLowerLeg");
	CHECK(paired(unreal, "ball_r") == "none");
	const auto blender = rig({"hips", "spine", "chest", "upper_arm.L", "forearm.L", "shin.R", "foot.R"});
	CHECK(paired(blender, "upper_arm.L") == "LeftUpperArm");
	CHECK(paired(blender, "forearm.L") == "LeftLowerArm");
	CHECK(paired(blender, "shin.R") == "RightLowerLeg");
	const auto r6 = rig({"Root", "Torso", "Head", "LeftShoulder", "RightShoulder", "LeftHip", "RightHip"});
	CHECK(paired(r6, "Torso") == "Chest");
	CHECK(paired(r6, "LeftShoulder") == "LeftUpperArm");
	CHECK(paired(r6, "RightHip") == "RightUpperLeg");

	const assets::AnimationData clip = assets::MakeLocomotionSet().front().Clip;
	assets::AnimationData out;
	std::string error;
	const auto refused = [&](const assets::RetargetMap &map, std::string_view about) {
		const bool made = assets::RetargetClip(source, source, map, clip, out, error);
		INFO(error);
		CHECK_FALSE(made);
		CHECK(error.find(about) != std::string::npos);
		CHECK(out.Channels.empty());
	};
	refused({}, "1 to 256");
	refused({{{"Tail", "Hips", {}}}, 0.0f}, "source rig has no bone named Tail");
	refused({{{"Hips", "Wing", {}}}, 0.0f}, "target rig has no bone named Wing");
	refused({{{"Hips", "Hips", {}}, {"Spine", "Hips", {}}}, 0.0f}, "two source bones drive Hips");
	refused({{{"Hips", "Hips", {}}}, std::numeric_limits<float>::quiet_NaN()}, "travel scale");

	// A profile keeps both rigs, and every shorter or longer spoiling of its
	// bytes is refused.
	const std::vector<assets::MeshJoint> humanoid = assets::LocomotionRig();
	assets::RetargetProfileData profile{
		"Humanoid", "R6", humanoid, r6, {assets::MatchBones(humanoid, r6), 0.5f}
	};
	engine::core::ByteWriter writer;
	REQUIRE(profile.Write(writer));
	const auto bytes = writer.Bytes();
	engine::core::ByteReader reader(bytes);
	assets::RetargetProfileData read;
	REQUIRE(assets::RetargetProfileData::Read(reader, read));
	CHECK(reader.AtEnd());
	CHECK(read.SourceRig == "Humanoid");
	CHECK(read.TargetRig == "R6");
	CHECK(read.Map.TravelScale == 0.5f);
	engine::core::ByteWriter again;
	REQUIRE(read.Write(again));
	CHECK(std::ranges::equal(again.Bytes(), bytes));
	bool allRefused = true;
	for (size_t length = 0; length < bytes.size(); length += length < 64 ? 1 : 37) {
		engine::core::ByteReader cut(bytes.first(length));
		assets::RetargetProfileData nothing;
		allRefused = allRefused && !assets::RetargetProfileData::Read(cut, nothing) && nothing.Source.empty();
	}
	CHECK(allRefused);
	profile.Map.Bones.assign(assets::RetargetMap::MAXIMUM_BONES + 1, {});
	engine::core::ByteWriter tooMany;
	CHECK_FALSE(profile.Write(tooMany));
}
