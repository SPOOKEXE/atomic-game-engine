#include "MotionDatabases.hpp"

#include <engine/assets/AnimationPose.hpp>
#include <engine/assets/AnimationRetarget.hpp>
#include <engine/assets/CompressedAnimation.hpp>
#include <engine/assets/LocomotionSet.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/characters/MotionMatching.hpp>
#include <engine/scene/meshes/Skinning.hpp>

#include <algorithm>
#include <memory>
#include <mutex>
#include <utility>

namespace engine::script {
	namespace {
		// A clip as an `AnimationBuffer` keeps it: within `bound` when that is above
		// zero and can be met, plain keys otherwise. Empty when it cannot be written.
		std::vector<std::byte>
		ClipBytes(std::span<const assets::MeshJoint> joints, const assets::AnimationData &clip, float bound) {
			core::ByteWriter writer;
			assets::CompressedAnimation packed;
			std::string ignored;
			assets::CompressionSettings settings;
			settings.MaximumError = bound;
			const bool small =
				bound > 0.0f && assets::CompressAnimation(joints, clip, settings, packed, ignored);
			if (!(small ? packed.Write(writer) : assets::Animation::Write(writer, clip))) return {};
			return writer.TakeBytes();
		}

		ecs::Entity CreateAnimationHolding(
			ecs::Store &store,
			ecs::Entity parent,
			std::string_view name,
			core::Name rig,
			std::span<const std::byte> bytes
		) {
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
			if (buffer == ecs::NULL_ENTITY || !scene::SetAnimationBuffer(store, buffer, bytes))
				return ecs::NULL_ENTITY;
			store.Set(animation, scene::AnimationClip{{}, rig, buffer});
			return animation;
		}

		// The built-in walking on one rig, finished and ready to be put in any world.
		struct BakedLocomotion {
			struct Clip {
				std::string Name;
				bool Looped = false;
				std::vector<std::byte> Bytes;
			};
			std::vector<Clip> Clips;
			assets::PoseDatabaseSettings Settings;
			std::vector<std::byte> Library;
		};

		// Everything a bake reads that is not authored in code.
		std::vector<std::byte> LocomotionKey(std::span<const assets::MeshJoint> target, float bound) {
			core::ByteWriter writer;
			const auto frame = [&](const core::CFrame &value) {
				for (const float number :
					 {value.Position.X,
					  value.Position.Y,
					  value.Position.Z,
					  value.QuaternionX,
					  value.QuaternionY,
					  value.QuaternionZ,
					  value.QuaternionW})
					writer.WriteFloat(number);
			};
			writer.WriteFloat(bound);
			for (const assets::MeshJoint &joint : target) {
				writer.WriteString(joint.Name);
				writer.WriteUInt16(joint.Parent);
				frame(joint.Rest);
				frame(joint.InverseBind);
			}
			return writer.TakeBytes();
		}

		// The last few bakes of this process, newest first. A world that starts again,
		// a second player's world or a Studio play test asks for the same one.
		class LocomotionBakes {
		  public:
			std::shared_ptr<const BakedLocomotion> Find(std::span<const std::byte> key) {
				const std::scoped_lock lock(Guard);
				const auto found = std::ranges::find_if(Kept, [&](const Entry &entry) {
					return std::ranges::equal(entry.Key, key);
				});
				if (found == Kept.end()) return nullptr;
				std::rotate(Kept.begin(), found, found + 1);
				return Kept.front().Baked;
			}

			void Keep(std::vector<std::byte> key, std::shared_ptr<const BakedLocomotion> baked) {
				const std::scoped_lock lock(Guard);
				// Two worlds may have baked the same one at once.
				std::erase_if(Kept, [&](const Entry &entry) { return entry.Key == key; });
				Kept.insert(Kept.begin(), {std::move(key), std::move(baked)});
				if (Kept.size() > MOST) Kept.pop_back();
			}

		  private:
			static constexpr size_t MOST = 8;
			struct Entry {
				std::vector<std::byte> Key;
				std::shared_ptr<const BakedLocomotion> Baked;
			};
			std::mutex Guard;
			std::vector<Entry> Kept;
		};

		LocomotionBakes &Bakes() {
			static LocomotionBakes bakes;
			return bakes;
		}

		// Moves the built-in walking onto `target`, compresses it and builds its
		// library. Clips are independent, so they are worked on at once, and each
		// writes only its own place.
		std::shared_ptr<const BakedLocomotion> BakeLocomotion(
			std::span<const assets::MeshJoint> source,
			std::span<const assets::MeshJoint> target,
			bool moved,
			float bound,
			std::string &error
		) {
			std::vector<assets::LocomotionClip> clips;
			{
				ENGINE_PROFILE_CAT("make locomotion clips", core::ProfileCategory::Animation);
				clips = assets::MakeLocomotionSet();
			}
			assets::RetargetMap map;
			if (moved) map.Bones = assets::MatchBones(source, target);

			auto baked = std::make_shared<BakedLocomotion>();
			baked->Clips.resize(clips.size());
			std::vector<std::string> errors(clips.size());
			// What a reader of the bytes gets, which is what the library is built from.
			std::vector<assets::AnimationData> stored(clips.size());
			{
				ENGINE_PROFILE_CAT("compress locomotion clips", core::ProfileCategory::Animation);
				parallel::Jobs::For(
					clips.size(),
					1,
					[&](size_t begin, size_t end) {
						for (size_t index = begin; index < end; index++) {
							assets::LocomotionClip &clip = clips[index];
							if (moved) {
								assets::AnimationData onto;
								if (!assets::RetargetClip(
										source, target, map, clip.Clip, onto, errors[index]
									)) {
									if (errors[index].empty())
										errors[index] = "the clip does not fit the rig";
									continue;
								}
								clip.Clip = std::move(onto);
							}
							BakedLocomotion::Clip &made = baked->Clips[index];
							made.Name = clip.Name;
							made.Looped = clip.Looped;
							made.Bytes = ClipBytes(target, clip.Clip, bound);
							core::ByteReader reader(made.Bytes);
							if (made.Bytes.empty() || !assets::Animation::Read(reader, stored[index]) ||
								!reader.AtEnd())
								errors[index] = "could not store the clip '" + clip.Name + "'";
						}
					},
					2
				);
			}
			for (std::string &failed : errors)
				if (!failed.empty()) {
					error = std::move(failed);
					return nullptr;
				}

			// What each source joint is called on the target.
			const auto called = [&](std::string name) {
				for (const assets::RetargetBone &bone : map.Bones)
					if (bone.Source == name) return bone.Target;
				return name;
			};
			baked->Settings.LeftFoot = called(baked->Settings.LeftFoot);
			baked->Settings.RightFoot = called(baked->Settings.RightFoot);
			baked->Settings.Hips = called(baked->Settings.Hips);

			std::vector<assets::PoseDatabaseSource> sources;
			sources.reserve(clips.size());
			for (size_t index = 0; index < clips.size(); index++)
				sources.push_back({clips[index].Name, &stored[index], clips[index].Looped});
			// In the order `BuildMotionDatabase` takes them.
			std::ranges::sort(sources, {}, &assets::PoseDatabaseSource::Name);
			assets::PoseDatabase library;
			core::ByteWriter writer;
			if (!assets::BuildPoseDatabase(target, sources, baked->Settings, library, error)) return nullptr;
			if (!library.Write(writer)) {
				error = "the library cannot be stored";
				return nullptr;
			}
			baked->Library = writer.TakeBytes();
			return baked;
		}
	}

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
		const std::vector<std::byte> bytes = ClipBytes(joints, clip, bound);
		return bytes.empty() ? ecs::NULL_ENTITY : CreateAnimationHolding(store, parent, name, rig, bytes);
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
		}

		std::vector<std::byte> key = LocomotionKey(target, bound);
		std::shared_ptr<const BakedLocomotion> baked = Bakes().Find(key);
		if (baked == nullptr) {
			ENGINE_PROFILE_CAT("bake locomotion", core::ProfileCategory::Animation);
			baked = BakeLocomotion(source, target, moved, bound, error);
			if (baked == nullptr) return false;
			Bakes().Keep(std::move(key), baked);
		}

		ENGINE_PROFILE_CAT("place locomotion clips", core::ProfileCategory::Animation);
		std::vector<ecs::Entity> replaced;
		// Clips of the caller's own, which the finished library does not hold.
		bool others = false;
		store.EachChild(database, [&](ecs::Entity child) {
			if (store.Get<scene::AnimationClip>(child) == nullptr) return;
			const std::string_view name = store.InstanceNameOf(child).Text();
			if (std::ranges::any_of(baked->Clips, [&](const auto &clip) { return clip.Name == name; }))
				replaced.push_back(child);
			else
				others = true;
		});
		for (const ecs::Entity child : replaced)
			store.DestroyInstance(child);
		std::vector<std::string> looped;
		for (const BakedLocomotion::Clip &clip : baked->Clips) {
			if (CreateAnimationHolding(store, database, clip.Name, rigName, clip.Bytes) == ecs::NULL_ENTITY) {
				error = "could not create the Animation '" + clip.Name + "'";
				return false;
			}
			if (clip.Looped) looped.push_back(clip.Name);
		}
		if (others) return BuildMotionDatabase(store, database, target, looped, baked->Settings, error);
		if (!scene::SetMotionDatabase(store, database, baked->Library)) {
			error = "the library does not fit in a MotionDatabase";
			return false;
		}
		return true;
	}
}
