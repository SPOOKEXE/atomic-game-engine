#include "MotionDatabases.hpp"

#include <engine/assets/AnimationPose.hpp>
#include <engine/assets/AnimationRetarget.hpp>
#include <engine/assets/CompressedAnimation.hpp>
#include <engine/assets/LocomotionSet.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/characters/MotionMatching.hpp>
#include <engine/scene/meshes/Skinning.hpp>

#include <algorithm>
#include <utility>

namespace engine::script {
	std::vector<assets::MeshJoint> RigJoints(const ecs::Store &store, ecs::Entity rig) {
		const scene::Skeleton *skeleton = store.Get<scene::Skeleton>(rig);
		if (skeleton == nullptr || skeleton->JointCount == 0) return {};
		std::vector<assets::MeshJoint> joints(skeleton->JointCount);
		size_t filled = 0;
		store.EachDescendant(rig, [&](ecs::Entity entity) {
			const scene::Bone *bone = store.Get<scene::Bone>(entity);
			if (bone == nullptr || bone->Joint >= joints.size() || !joints[bone->Joint].Name.empty()) return;
			assets::MeshJoint &joint = joints[bone->Joint];
			joint.Name = store.InstanceNameOf(entity).Text();
			joint.Parent =
				bone->ParentJoint == scene::NO_JOINT ? assets::MeshJoint::NO_PARENT : bone->ParentJoint;
			joint.Rest = bone->Rest;
			joint.InverseBind = bone->InverseBind;
			filled++;
		});
		if (filled != joints.size() || !assets::ValidRig(joints)) return {};
		return joints;
	}

	std::optional<assets::AnimationData> ClipDataOf(const ecs::Store &store, ecs::Entity animation) {
		const scene::AnimationClip *clip = store.Get<scene::AnimationClip>(animation);
		const scene::AnimationBuffer *buffer = clip != nullptr && store.Alive(clip->Buffer)
												   ? store.Get<scene::AnimationBuffer>(clip->Buffer)
												   : nullptr;
		if (buffer == nullptr) return std::nullopt;
		core::ByteReader reader(buffer->Data);
		assets::AnimationData data;
		if (!assets::Animation::Read(reader, data) || !reader.AtEnd()) return std::nullopt;
		return data;
	}

	ecs::Entity CreateAnimation(
		ecs::Store &store,
		ecs::Entity parent,
		std::string_view name,
		core::Name rig,
		std::span<const assets::MeshJoint> joints,
		const assets::AnimationData &clip,
		float bound
	) {
		core::ByteWriter writer;
		assets::CompressedAnimation packed;
		std::string ignored;
		assets::CompressionSettings settings;
		settings.MaximumError = bound;
		const bool small = bound > 0.0f && assets::CompressAnimation(joints, clip, settings, packed, ignored);
		if (!(small ? packed.Write(writer) : assets::Animation::Write(writer, clip))) return ecs::NULL_ENTITY;

		const bool local = store.AdoptOnly() || ecs::IsClientLocalInstance(store, parent);
		const auto create = [&](const char *className, std::string_view called, ecs::Entity under) {
			const ecs::ClassId id = ecs::Classes::Find(core::Name(className));
			const ecs::Entity made =
				local ? store.CreatePredictedInstance(id, called) : store.CreateInstance(id, called);
			if (made == ecs::NULL_ENTITY) return made;
			if (local) store.Set(made, ecs::ClientLocal{});
			if (!store.SetParent(made, under)) return ecs::NULL_ENTITY;
			return made;
		};
		const ecs::Entity animation = create("Animation", name, parent);
		if (animation == ecs::NULL_ENTITY) return ecs::NULL_ENTITY;
		const ecs::Entity buffer = create("AnimationBuffer", "Clip", animation);
		if (buffer == ecs::NULL_ENTITY || !scene::SetAnimationBuffer(store, buffer, writer.Bytes()))
			return ecs::NULL_ENTITY;
		store.Set(animation, scene::AnimationClip{{}, rig, buffer});
		return animation;
	}

	bool BuildMotionDatabase(
		ecs::Store &store,
		ecs::Entity database,
		std::span<const assets::MeshJoint> joints,
		std::span<const std::string> looped,
		const assets::PoseDatabaseSettings &settings,
		std::string &error
	) {
		std::vector<std::pair<std::string, assets::AnimationData>> clips;
		error.clear();
		store.EachChild(database, [&](ecs::Entity child) {
			if (!error.empty() || store.Get<scene::AnimationClip>(child) == nullptr) return;
			const std::string name(store.InstanceNameOf(child).Text());
			std::optional<assets::AnimationData> data = ClipDataOf(store, child);
			if (!data) {
				error = "'" + name + "' has no AnimationBuffer with a readable clip";
				return;
			}
			clips.emplace_back(name, std::move(*data));
		});
		if (!error.empty()) return false;
		for (const std::string &name : looped)
			if (std::ranges::find(clips, name, &std::pair<std::string, assets::AnimationData>::first) ==
				clips.end()) {
				error = "no Animation called '" + name + "' is a child of the database";
				return false;
			}
		// By name, so the same clips bake to the same bytes in whatever order
		// they were parented.
		std::ranges::sort(clips, {}, &std::pair<std::string, assets::AnimationData>::first);
		std::vector<assets::PoseDatabaseSource> sources;
		sources.reserve(clips.size());
		for (const auto &[name, clip] : clips)
			sources.push_back({name, &clip, std::ranges::find(looped, name) != looped.end()});
		assets::PoseDatabase baked;
		if (!assets::BuildPoseDatabase(joints, sources, settings, baked, error)) return false;
		core::ByteWriter writer;
		if (!baked.Write(writer) || !scene::SetMotionDatabase(store, database, writer.Bytes())) {
			error = "the library does not fit in a MotionDatabase";
			return false;
		}
		return true;
	}

	bool BuildLocomotionDatabase(
		ecs::Store &store, ecs::Entity database, ecs::Entity rig, float bound, std::string &error
	) {
		const std::vector<assets::MeshJoint> source = assets::LocomotionRig();
		std::vector<assets::MeshJoint> target = source;
		core::Name rigName(assets::LOCOMOTION_RIG);
		assets::RetargetMap map;
		bool moved = false;
		if (rig != ecs::NULL_ENTITY) {
			target = RigJoints(store, rig);
			if (target.empty()) {
				error = "the rig has no Skeleton whose Bones number every joint";
				return false;
			}
			rigName = store.Get<scene::Skeleton>(rig)->Rig;
			moved = !std::ranges::equal(source, target, [](const auto &left, const auto &right) {
				return left.Name == right.Name && left.Parent == right.Parent &&
					   (left.Rest.Position - right.Rest.Position).Magnitude() < 1e-4f &&
					   left.Rest.Rotation() == right.Rest.Rotation();
			});
			if (moved) map.Bones = assets::MatchBones(source, target);
		}

		std::vector<assets::LocomotionClip> clips = assets::MakeLocomotionSet();
		if (moved)
			for (assets::LocomotionClip &clip : clips) {
				assets::AnimationData onto;
				if (!assets::RetargetClip(source, target, map, clip.Clip, onto, error)) return false;
				clip.Clip = std::move(onto);
			}
		// What each source joint is called on the target.
		const auto called = [&](std::string name) {
			if (moved)
				for (const assets::RetargetBone &bone : map.Bones)
					if (bone.Source == name) return bone.Target;
			return name;
		};
		assets::PoseDatabaseSettings settings;
		settings.LeftFoot = called(settings.LeftFoot);
		settings.RightFoot = called(settings.RightFoot);
		settings.Hips = called(settings.Hips);

		std::vector<ecs::Entity> replaced;
		store.EachChild(database, [&](ecs::Entity child) {
			const std::string_view name = store.InstanceNameOf(child).Text();
			if (store.Get<scene::AnimationClip>(child) != nullptr &&
				std::ranges::any_of(clips, [&](const auto &clip) { return clip.Name == name; }))
				replaced.push_back(child);
		});
		for (const ecs::Entity child : replaced)
			store.DestroyInstance(child);
		std::vector<std::string> looped;
		for (const assets::LocomotionClip &clip : clips) {
			if (CreateAnimation(store, database, clip.Name, rigName, target, clip.Clip, bound) ==
				ecs::NULL_ENTITY) {
				error = "could not create the Animation '" + clip.Name + "'";
				return false;
			}
			if (clip.Looped) looped.push_back(clip.Name);
		}
		return BuildMotionDatabase(store, database, target, looped, settings, error);
	}
}
