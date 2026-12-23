// See `MotionMethods.hpp`.

#include "MotionMethods.hpp"

#include "AnimationMethods.hpp"
#include "MotionDatabases.hpp"

#include <engine/assets/AnimationRetarget.hpp>
#include <engine/assets/CompressedAnimation.hpp>
#include <engine/assets/LocomotionSet.hpp>
#include <engine/assets/PoseDatabase.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/characters/Faces.hpp>
#include <engine/scene/characters/MotionMatching.hpp>
#include <engine/scene/characters/Retargeting.hpp>
#include <engine/scene/meshes/MorphTargets.hpp>
#include <engine/scene/meshes/Skinning.hpp>
#include <engine/script/Codec.hpp>
#include <engine/script/ScriptCall.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace engine::script {
	namespace {
		// How far, in metres, the built-in clips may move a joint when kept small.
		constexpr double LOCOMOTION_BOUND = 0.005;
		constexpr double COMPRESSION_BOUND = 0.01;

		template <class Row> const Row &RequireRow(ScriptCall &call, const char *method, const char *what) {
			const Row *row = call.World().Get<Row>(call.Subject());
			if (row == nullptr) call.Raise((std::string(method) + " needs " + what).c_str());
			return *row;
		}

		[[noreturn]] void RaiseMotion(ScriptCall &call, const char *method, const std::string &why) {
			call.Raise((std::string(method) + ": " + why).c_str());
			std::abort();
		}

		bool Given(ScriptCall &call, size_t index) {
			return call.Arguments() > index && !call.IsNil(index);
		}

		double BoundArgument(ScriptCall &call, size_t index, double fallback, const char *method) {
			const double bound = Given(call, index) ? call.AsNumber(index) : fallback;
			if (!(bound >= 0.0 && bound <= 1000.0))
				RaiseMotion(call, method, "the greatest error must be from 0 to 1000 metres");
			return bound;
		}

		// A rig argument: an instance with a Skeleton, or an Animator for the rig
		// it poses.
		ecs::Entity RigArgument(ScriptCall &call, size_t index, const char *method) {
			const ecs::Store &store = call.World();
			ecs::Entity rig = call.AsInstance(index);
			if (store.Alive(rig) && store.Get<scene::Animator>(rig) != nullptr)
				rig = scene::RigFor(store, rig);
			if (!store.Alive(rig) || store.Get<scene::Skeleton>(rig) == nullptr)
				RaiseMotion(call, method, "the rig must be an instance with a Skeleton, or an Animator");
			return rig;
		}

		// A rig's name and joints. Nil is the built-in walking's own rig.
		std::vector<assets::MeshJoint>
		JointsArgument(ScriptCall &call, size_t index, const char *method, std::string *name = nullptr) {
			if (!Given(call, index)) {
				if (name != nullptr) *name = assets::LOCOMOTION_RIG;
				return assets::LocomotionRig();
			}
			const ecs::Entity rig = RigArgument(call, index, method);
			std::vector<assets::MeshJoint> joints = RigJoints(call.World(), rig);
			if (joints.empty())
				RaiseMotion(
					call, method, "the rig's Bones do not number every joint, parents first; see SetBones"
				);
			if (name != nullptr) *name = call.World().Get<scene::Skeleton>(rig)->Rig.Text();
			return joints;
		}

		ScriptValue NumberValue(double value) {
			ScriptValue out(ValueTag::Number);
			out.Number = value;
			return out;
		}
		ScriptValue TextValue(std::string_view value) {
			ScriptValue out(ValueTag::String);
			out.Text = value;
			return out;
		}
		ScriptValue Truth(bool value) {
			ScriptValue out(value ? ValueTag::True : ValueTag::False);
			out.Boolean = value;
			return out;
		}
		ScriptValue Placement(const core::CFrame &value) {
			ScriptValue out(ValueTag::CFrame);
			out.Frame = value;
			return out;
		}

		const ScriptValue *FieldOf(const ScriptValue &table, std::string_view name) {
			for (const auto &[key, value] : table.Entries)
				if (key == name) return &value;
			return nullptr;
		}

		// A table argument, or a raise. An empty table reads as either kind.
		ScriptValue TableArgument(ScriptCall &call, size_t index, const char *method, const char *what) {
			ScriptValue out;
			CodecStatus why = CodecStatus::Ok;
			if (!call.ReadValue(index, out, why) || (out.Tag != ValueTag::Array && out.Tag != ValueTag::Map))
				RaiseMotion(call, method, std::string("expected ") + what);
			return out;
		}

		// `{ [target] = weight }` as weights in name order, so a table's own
		// order never reaches the wire.
		std::vector<scene::MorphWeight>
		WeightsOf(ScriptCall &call, const ScriptValue &table, const char *method) {
			std::vector<std::pair<std::string, double>> named;
			for (const auto &[name, weight] : table.Entries) {
				if (weight.Tag != ValueTag::Number || !std::isfinite(weight.Number) ||
					std::fabs(weight.Number) > scene::MAXIMUM_MORPH_WEIGHT)
					RaiseMotion(call, method, "the weight of '" + name + "' must be from -4 to 4");
				named.emplace_back(name, weight.Number);
			}
			std::ranges::sort(named);
			std::vector<scene::MorphWeight> out;
			for (const auto &[name, weight] : named)
				out.push_back({core::Name(name), static_cast<float>(weight)});
			return out;
		}

		core::Name TargetArgument(ScriptCall &call, const char *method) {
			const std::string name = call.AsBoundedString(0, assets::Mesh::MAXIMUM_MATERIAL_BYTES);
			if (name.empty()) RaiseMotion(call, method, "the name must not be empty");
			return core::Name(name);
		}
	}

	void MotionDatabaseBuildLocomotion(ScriptCall &call) {
		constexpr const char *METHOD = "BuildLocomotion";
		(void)RequireRow<scene::MotionDatabase>(call, METHOD, "a MotionDatabase");
		RequireAnimationOwnership(call, call.Subject());
		const ecs::Entity rig = Given(call, 0) ? RigArgument(call, 0, METHOD) : ecs::NULL_ENTITY;
		const double bound = BoundArgument(call, 1, LOCOMOTION_BOUND, METHOD);
		std::string error;
		if (!BuildLocomotionDatabase(call.World(), call.Subject(), rig, static_cast<float>(bound), error))
			RaiseMotion(call, METHOD, error);
	}

	void MotionDatabaseBuild(ScriptCall &call) {
		constexpr const char *METHOD = "BuildFromClips";
		(void)RequireRow<scene::MotionDatabase>(call, METHOD, "a MotionDatabase");
		RequireAnimationOwnership(call, call.Subject());
		const std::vector<assets::MeshJoint> joints = JointsArgument(call, 0, METHOD);
		std::vector<std::string> looped;
		assets::PoseDatabaseSettings settings;
		if (Given(call, 1)) {
			const ScriptValue options = TableArgument(call, 1, METHOD, "a table of options");
			for (const auto &[name, value] : options.Entries) {
				if (name == "Looped") {
					for (const ScriptValue &clip : value.Items) {
						if (clip.Tag != ValueTag::String)
							RaiseMotion(call, METHOD, "Looped must list clip names");
						looped.push_back(clip.Text);
					}
					continue;
				}
				struct NumberOption {
					std::string_view Name;
					float *Value;
				};
				struct TextOption {
					std::string_view Name;
					std::string *Value;
				};
				bool known = false;
				for (const NumberOption &option : {
						 NumberOption{"SampleRate", &settings.SampleRate},
						 NumberOption{"TrajectoryPositionWeight", &settings.TrajectoryPositionWeight},
						 NumberOption{"TrajectoryDirectionWeight", &settings.TrajectoryDirectionWeight},
						 NumberOption{"FootPositionWeight", &settings.FootPositionWeight},
						 NumberOption{"FootVelocityWeight", &settings.FootVelocityWeight},
						 NumberOption{"HipVelocityWeight", &settings.HipVelocityWeight},
						 NumberOption{"ContactWeight", &settings.ContactWeight},
						 NumberOption{"EndingWeight", &settings.EndingWeight},
					 })
					if (option.Name == name) {
						if (value.Tag != ValueTag::Number)
							RaiseMotion(call, METHOD, name + " must be a number");
						*option.Value = static_cast<float>(value.Number);
						known = true;
					}
				for (const TextOption &option : {
						 TextOption{"LeftFoot", &settings.LeftFoot},
						 TextOption{"RightFoot", &settings.RightFoot},
						 TextOption{"Hips", &settings.Hips},
						 TextOption{"LeftContact", &settings.LeftContact},
						 TextOption{"RightContact", &settings.RightContact},
					 })
					if (option.Name == name) {
						if (value.Tag != ValueTag::String)
							RaiseMotion(call, METHOD, name + " must be a string");
						*option.Value = value.Text;
						known = true;
					}
				if (!known) RaiseMotion(call, METHOD, "there is no option called '" + name + "'");
			}
		}
		std::string error;
		if (!BuildMotionDatabase(call.World(), call.Subject(), joints, looped, settings, error))
			RaiseMotion(call, METHOD, error);
	}

	void MotionDatabaseGetClips(ScriptCall &call) {
		const auto &row = RequireRow<scene::MotionDatabase>(call, "GetClips", "a MotionDatabase");
		ScriptValue out(ValueTag::Array);
		assets::PoseDatabase library;
		core::ByteReader reader(row.Data);
		if (!row.Data.empty() && assets::PoseDatabase::Read(reader, library))
			for (const assets::PoseDatabaseClip &clip : library.Clips()) {
				ScriptValue entry(ValueTag::Map);
				entry.Entries = {
					{"Name", TextValue(clip.Name)},
					{"Duration", NumberValue(clip.Duration)},
					{"Looped", Truth(clip.Looped)},
					{"Frames", NumberValue(clip.FrameCount)},
				};
				out.Items.push_back(std::move(entry));
			}
		call.ReturnValue(out);
	}

	void MotionDatabaseGetLocomotionRig(ScriptCall &call) {
		(void)RequireRow<scene::MotionDatabase>(call, "GetLocomotionRig", "a MotionDatabase");
		ScriptValue out(ValueTag::Array);
		for (const assets::MeshJoint &joint : assets::LocomotionRig()) {
			ScriptValue entry(ValueTag::Map);
			entry.Entries = {
				{"Name", TextValue(joint.Name)},
				// A Luau or TypeScript index into this list, or 0 for the root.
				{"Parent",
				 NumberValue(joint.Parent == assets::MeshJoint::NO_PARENT ? 0.0 : joint.Parent + 1.0)},
				{"Rest", Placement(joint.Rest)},
			};
			out.Items.push_back(std::move(entry));
		}
		call.ReturnValue(out);
	}

	void AnimatorLoadMotionMatcher(ScriptCall &call) {
		ecs::Store &store = call.World();
		const ecs::Entity animator = call.Subject();
		(void)RequireRow<scene::Animator>(call, "LoadMotionMatcher", "an Animator");
		// `LoadAnimation`'s rule: a client loads its own on any animator.
		const bool client = call.Role().Client && !call.Role().Server;
		const bool local = client || store.AdoptOnly() || ecs::IsClientLocalInstance(store, animator);
		if (!client && !store.AdoptOnly() && ecs::IsClientLocalInstance(store, animator))
			call.Raise("server scripts cannot change client-local instances");
		const ecs::Entity database = call.AsInstance(0);
		if (!store.Alive(database) || store.Get<scene::MotionDatabase>(database) == nullptr)
			call.Raise("LoadMotionMatcher needs a MotionDatabase");
		const ecs::ClassId matcherClass = ecs::Classes::Find(core::Name("MotionMatcher"));
		const ecs::Entity matcher = local ? store.CreatePredictedInstance(matcherClass, "MotionMatcher")
										  : store.CreateInstance(matcherClass, "MotionMatcher");
		if (matcher == ecs::NULL_ENTITY)
			call.Raise("LoadMotionMatcher could not create a MotionMatcher in this world");
		if (local) store.Set(matcher, ecs::ClientLocal{});
		// Runtime-made, as a loaded track is: a clone and a portal leave it out.
		store.Set(matcher, ecs::NotArchivable{});
		store.GetMutable<scene::MotionMatcher>(matcher)->Database = database;
		if (!store.SetParent(matcher, animator))
			call.Raise("LoadMotionMatcher could not parent the track under the animator");
		call.ReturnInstance(matcher);
	}

	void MotionMatcherGetMatchInfo(ScriptCall &call) {
		(void)RequireRow<scene::MotionMatcher>(call, "GetMatchInfo", "a MotionMatcher");
		const ecs::Store &store = call.World();
		const scene::MotionMatcherState *held = store.Get<scene::MotionMatcherState>(call.Subject());
		const scene::MotionMatcherState state = held != nullptr ? *held : scene::MotionMatcherState{};
		const auto *track = store.Get<scene::AnimationTrack>(call.Subject());
		ScriptValue velocity(ValueTag::Vector3);
		velocity.Vector = state.Velocity;
		ScriptValue out(ValueTag::Map);
		out.Entries = {
			{"Clip",
			 TextValue(
				 track != nullptr && store.Alive(track->Clip) ? store.InstanceNameOf(track->Clip).Text() : ""
			 )},
			{"Time", NumberValue(track != nullptr ? track->TimePosition : 0.0)},
			{"Cost", NumberValue(state.Cost)},
			{"Searches", NumberValue(state.Searches)},
			{"Compared", NumberValue(state.Compared)},
			{"Changes", NumberValue(state.Jumps)},
			{"Speed", NumberValue(state.Velocity.Magnitude())},
			{"Velocity", std::move(velocity)},
		};
		call.ReturnValue(out);
	}

	namespace {
		assets::RetargetProfileData ProfileOf(ScriptCall &call, const char *method) {
			const auto &row = RequireRow<scene::RetargetProfile>(call, method, "a RetargetProfile");
			core::ByteReader reader(row.Data);
			assets::RetargetProfileData profile;
			if (row.Data.empty() || !assets::RetargetProfileData::Read(reader, profile))
				RaiseMotion(call, method, "call MatchRigs first");
			return profile;
		}

		void StoreProfile(ScriptCall &call, const assets::RetargetProfileData &profile, const char *method) {
			core::ByteWriter writer;
			if (!profile.Write(writer) ||
				!scene::SetRetargetProfile(call.World(), call.Subject(), writer.Bytes()))
				RaiseMotion(call, method, "the profile holds a bone name over 256 bytes or too many bones");
		}
	}

	void RetargetProfileMatchRigs(ScriptCall &call) {
		constexpr const char *METHOD = "MatchRigs";
		(void)RequireRow<scene::RetargetProfile>(call, METHOD, "a RetargetProfile");
		RequireAnimationOwnership(call, call.Subject());
		assets::RetargetProfileData profile;
		profile.Source = JointsArgument(call, 0, METHOD, &profile.SourceRig);
		profile.Target = JointsArgument(call, 1, METHOD, &profile.TargetRig);
		profile.Map.Bones = assets::MatchBones(profile.Source, profile.Target);
		StoreProfile(call, profile, METHOD);
		call.ReturnNumber(static_cast<double>(profile.Map.Bones.size()));
	}

	void RetargetProfileSetBone(ScriptCall &call) {
		constexpr const char *METHOD = "SetBone";
		assets::RetargetProfileData profile = ProfileOf(call, METHOD);
		RequireAnimationOwnership(call, call.Subject());
		const std::string source = call.AsBoundedString(0, 256);
		const std::string target = Given(call, 1) ? call.AsBoundedString(1, 256) : std::string();
		const auto has = [](const std::vector<assets::MeshJoint> &rig, const std::string &name) {
			return std::ranges::find(rig, name, &assets::MeshJoint::Name) != rig.end();
		};
		if (!has(profile.Source, source))
			RaiseMotion(call, METHOD, "the source rig has no bone '" + source + "'");
		std::erase_if(profile.Map.Bones, [&](const assets::RetargetBone &bone) {
			return bone.Source == source || bone.Target == target;
		});
		if (!target.empty()) {
			if (!has(profile.Target, target))
				RaiseMotion(call, METHOD, "the target rig has no bone '" + target + "'");
			assets::RetargetBone bone{source, target, {}};
			if (Given(call, 2)) bone.Adjust = call.AsCFrame(2);
			profile.Map.Bones.push_back(std::move(bone));
		}
		StoreProfile(call, profile, METHOD);
	}

	void RetargetProfileGetBones(ScriptCall &call) {
		const assets::RetargetProfileData profile = ProfileOf(call, "GetBones");
		ScriptValue out(ValueTag::Array);
		for (const assets::RetargetBone &bone : profile.Map.Bones) {
			ScriptValue entry(ValueTag::Map);
			entry.Entries = {
				{"Source", TextValue(bone.Source)},
				{"Target", TextValue(bone.Target)},
				{"Adjust", Placement(bone.Adjust)}
			};
			out.Items.push_back(std::move(entry));
		}
		call.ReturnValue(out);
	}

	void RetargetProfileRetarget(ScriptCall &call) {
		constexpr const char *METHOD = "RetargetClip";
		const assets::RetargetProfileData profile = ProfileOf(call, METHOD);
		ecs::Store &store = call.World();
		const ecs::Entity animation = call.AsInstance(0);
		const std::optional<assets::AnimationData> clip =
			store.Alive(animation) ? ClipDataOf(store, animation) : std::nullopt;
		if (!clip) RaiseMotion(call, METHOD, "needs an Animation whose AnimationBuffer holds a clip");
		const ecs::Entity parent = Given(call, 1) ? call.AsInstance(1) : call.Subject();
		RequireAnimationOwnership(call, parent);
		assets::AnimationData onto;
		std::string error;
		if (!assets::RetargetClip(profile.Source, profile.Target, profile.Map, *clip, onto, error))
			RaiseMotion(call, METHOD, error);
		const ecs::Entity made = CreateAnimation(
			store,
			parent,
			store.InstanceNameOf(animation).Text(),
			core::Name(profile.TargetRig),
			profile.Target,
			onto,
			0.0f
		);
		if (made == ecs::NULL_ENTITY)
			RaiseMotion(call, METHOD, "could not create the Animation in this world");
		call.ReturnInstance(made);
	}

	void AnimationBufferCompress(ScriptCall &call) {
		constexpr const char *METHOD = "CompressClip";
		const auto &buffer = RequireRow<scene::AnimationBuffer>(call, METHOD, "an AnimationBuffer");
		RequireAnimationOwnership(call, call.Subject());
		const std::vector<assets::MeshJoint> joints = JointsArgument(call, 0, METHOD);
		assets::CompressionSettings settings;
		settings.MaximumError = static_cast<float>(BoundArgument(call, 1, COMPRESSION_BOUND, METHOD));
		core::ByteReader reader(buffer.Data);
		assets::AnimationData clip;
		if (!assets::Animation::Read(reader, clip))
			RaiseMotion(call, METHOD, "the buffer holds no readable clip");
		assets::CompressedAnimation packed;
		std::string error;
		float worst = 0.0f;
		if (!assets::CompressAnimation(joints, clip, settings, packed, error, &worst))
			RaiseMotion(call, METHOD, error);
		core::ByteWriter writer;
		if (!packed.Write(writer) || !scene::SetAnimationBuffer(call.World(), call.Subject(), writer.Bytes()))
			RaiseMotion(call, METHOD, "the compressed clip could not be stored");
		call.ReturnNumber(worst);
	}

	void MorphSetWeight(ScriptCall &call) {
		constexpr const char *METHOD = "SetMorphWeight";
		if (call.World().Get<scene::Visual>(call.Subject()) == nullptr)
			RaiseMotion(call, METHOD, "needs a part that draws a mesh");
		RequireAnimationOwnership(call, call.Subject());
		const core::Name target = TargetArgument(call, METHOD);
		std::optional<float> weight;
		if (Given(call, 1)) weight = static_cast<float>(call.AsNumber(1));
		if (!scene::SetMorphWeight(call.World(), call.Subject(), target, weight))
			RaiseMotion(call, METHOD, "the weight must be a number, and a part holds at most 256 targets");
	}

	void MorphGetWeight(ScriptCall &call) {
		const core::Name target = TargetArgument(call, "GetMorphWeight");
		const auto shown = scene::ShownMorphWeights(call.World(), call.Subject());
		if (const auto found = std::ranges::find(shown, target, &scene::MorphWeight::Target);
			found != shown.end()) {
			call.ReturnNumber(found->Weight);
			return;
		}
		const auto shapes = scene::MorphShapesOf(call.World(), call.Subject());
		const auto shape = std::ranges::find(shapes, target, &scene::MorphShape::Name);
		call.ReturnNumber(shape != shapes.end() ? shape->DefaultWeight : 0.0);
	}

	void MorphGetTargets(ScriptCall &call) {
		std::vector<std::string_view> names;
		for (const scene::MorphShape &shape : scene::MorphShapesOf(call.World(), call.Subject()))
			names.push_back(shape.Name.Text());
		call.ReturnStrings(names);
	}

	void MorphSetTarget(ScriptCall &call) {
		constexpr const char *METHOD = "SetMorphTarget";
		RequireAnimationOwnership(call, call.Subject());
		const core::Name name = TargetArgument(call, METHOD);
		std::vector<scene::MorphVertex> vertices;
		if (Given(call, 1)) {
			const ScriptValue ids = TableArgument(call, 1, METHOD, "a list of vertex numbers");
			std::vector<core::Vector3> positions, normals;
			call.ReadVectors(2, positions);
			if (Given(call, 3)) call.ReadVectors(3, normals);
			if (positions.size() != ids.Items.size() ||
				(!normals.empty() && normals.size() != positions.size()))
				RaiseMotion(call, METHOD, "every vertex needs one position, and one normal when any has one");
			vertices.reserve(positions.size());
			for (size_t at = 0; at < positions.size(); at++) {
				const ScriptValue &id = ids.Items[at];
				if (id.Tag != ValueTag::Number || !(id.Number >= 0.0 && id.Number < 4294967296.0))
					RaiseMotion(call, METHOD, "a vertex number is what AddVertex returned");
				vertices.push_back(
					{static_cast<uint32_t>(id.Number),
					 positions[at],
					 normals.empty() ? core::Vector3{} : normals[at]}
				);
			}
		}
		if (!scene::SetMorphShape(call.World(), call.Subject(), name, vertices))
			RaiseMotion(
				call, METHOD, "needs an EditableMesh that has every vertex, each listed once, in 256 targets"
			);
	}

	void FaceSay(ScriptCall &call) {
		constexpr const char *METHOD = "SayLine";
		(void)RequireRow<scene::FaceController>(call, METHOD, "a FaceController");
		RequireAnimationOwnership(call, call.Subject());
		std::vector<scene::FaceCue> cues;
		if (Given(call, 0)) {
			const ScriptValue list = TableArgument(call, 0, METHOD, "a list of { Time, Viseme, Weight? }");
			for (const ScriptValue &item : list.Items) {
				const ScriptValue *time = item.Tag == ValueTag::Map ? FieldOf(item, "Time") : nullptr;
				const ScriptValue *viseme = item.Tag == ValueTag::Map ? FieldOf(item, "Viseme") : nullptr;
				const ScriptValue *weight = item.Tag == ValueTag::Map ? FieldOf(item, "Weight") : nullptr;
				if (time == nullptr || viseme == nullptr || time->Tag != ValueTag::Number ||
					viseme->Tag != ValueTag::String ||
					viseme->Text.size() > assets::Mesh::MAXIMUM_MATERIAL_BYTES ||
					(weight != nullptr && weight->Tag != ValueTag::Number))
					RaiseMotion(
						call, METHOD, "every cue is { Time = number, Viseme = string, Weight = number? }"
					);
				cues.push_back(
					{static_cast<float>(time->Number),
					 core::Name(viseme->Text),
					 weight != nullptr ? static_cast<float>(weight->Number) : 1.0f}
				);
			}
		}
		const double duration = Given(call, 1) ? call.AsNumber(1) : 0.0;
		if (!scene::SayOnFace(call.World(), call.Subject(), cues, static_cast<float>(duration)))
			RaiseMotion(
				call, METHOD, "times go from 0 to 3600, weights from 0 to 4, and a line has 4096 cues"
			);
	}

	void FaceIsSpeaking(ScriptCall &call) {
		(void)RequireRow<scene::FaceController>(call, "IsSpeaking", "a FaceController");
		call.ReturnBoolean(scene::SpeechTimeOf(call.World(), call.Subject()).has_value());
	}

	void FaceSetPose(ScriptCall &call) {
		constexpr const char *METHOD = "SetPose";
		(void)RequireRow<scene::FaceController>(call, METHOD, "a FaceController");
		RequireAnimationOwnership(call, call.Subject());
		const core::Name name = TargetArgument(call, METHOD);
		std::vector<scene::MorphWeight> weights;
		if (Given(call, 1))
			weights = WeightsOf(call, TableArgument(call, 1, METHOD, "{ [target] = weight }"), METHOD);
		if (!scene::SetFacePose(call.World(), call.Subject(), name, weights))
			RaiseMotion(call, METHOD, "a pose moves at most 64 targets and a face holds 256 poses");
	}

	void FaceGetPose(ScriptCall &call) {
		(void)RequireRow<scene::FaceController>(call, "GetPose", "a FaceController");
		const core::Name name = TargetArgument(call, "GetPose");
		ScriptValue out(ValueTag::Map);
		for (const scene::MorphWeight &target : scene::FacePoseOf(call.World(), call.Subject(), name))
			out.Entries.emplace_back(target.Target.Text(), NumberValue(target.Weight));
		call.ReturnValue(out);
	}

	void FaceGetPoses(ScriptCall &call) {
		(void)RequireRow<scene::FaceController>(call, "GetPoses", "a FaceController");
		std::vector<std::string_view> names;
		for (const scene::FacePose &pose : scene::BuiltInFacePoses())
			names.push_back(pose.Name.Text());
		if (const auto *own = call.World().Get<scene::FacePoses>(call.Subject()))
			for (const scene::FacePose &pose : own->Poses)
				if (std::ranges::find(names, pose.Name.Text()) == names.end())
					names.push_back(pose.Name.Text());
		call.ReturnStrings(names);
	}
}
