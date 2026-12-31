#include "presentation/PresentationSourceRows.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/MembershipJournal.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/meshes/Skinning.hpp>

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace engine::render {
	namespace {
		// Takes `joints`, the pose of `tick`, into `pose` and turns them into the
		// ones to draw at `alpha`.
		//
		// @param forPicture Whether it was posed for this very picture, so it is drawn as it is.
		// @return Whether the next picture of the same tick may look different.
		bool BlendSkinPose(
			SkinPose &pose, std::span<core::CFrame> joints, uint64_t tick, float alpha, bool forPicture
		) {
			const auto take = [&joints](std::vector<core::CFrame> &into) {
				into.assign(joints.begin(), joints.end());
			};
			// The next picture's pose is written before that picture, which tells of itself.
			if (forPicture) {
				take(pose.Now);
				pose.Last = pose.Now;
				pose.Tick = tick;
				pose.Gap = 1;
				pose.EveryPicture = pose.Repeated = pose.Moved = false;
				return false;
			}
			if (pose.Now.size() != joints.size() || tick < pose.Tick) {
				take(pose.Now);
				pose.Last = pose.Now;
				pose.Tick = tick;
				pose.Gap = 1;
				pose.EveryPicture = pose.Repeated = pose.Moved = false;
				return false;
			}
			if (tick == pose.Tick) {
				pose.Repeated = true;
				if (!std::ranges::equal(joints, pose.Now, SamePresentedFrame)) {
					pose.Moved = pose.EveryPicture = true;
					take(pose.Now);
				}
			} else {
				// Nobody writes it for every picture any more once it was the same in
				// two pictures of a tick or on two ticks.
				if ((pose.Repeated && !pose.Moved) ||
					std::ranges::equal(joints, pose.Now, SamePresentedFrame))
					pose.EveryPicture = false;
				// A pose that stood still was the same on the ticks nobody drew.
				const bool still = std::ranges::equal(pose.Last, pose.Now, SamePresentedFrame);
				pose.Gap = still ? 1 : tick - pose.Tick;
				std::swap(pose.Last, pose.Now);
				take(pose.Now);
				pose.Tick = tick;
				pose.Repeated = pose.Moved = false;
			}
			if (pose.EveryPicture) return true;
			const float gap = static_cast<float>(pose.Gap);
			const float along = (gap - 1.0f + alpha) / gap;
			bool moving = false;
			for (size_t joint = 0; joint < joints.size(); joint++) {
				if (SamePresentedFrame(pose.Last[joint], pose.Now[joint])) continue;
				moving = true;
				joints[joint] = pose.Last[joint].NLerp(pose.Now[joint], along);
			}
			return moving;
		}
	}

	void CollectSkinPalettes(ecs::Store &store, DrawList &drawList, float alpha, bool sameRows) {
		ENGINE_PROFILE_CAT("build skin palettes", engine::core::ProfileCategory::Bones);
		drawList.JointFrames.clear();
		drawList.PosesMove = false;
		const uint64_t tick = store.Time().Tick;
		const uint64_t collection = ++drawList.SkinCollections;
		size_t worn = 0;
		// An editor's previewed bones are skinned from the preview's frames.
		const auto *preview = store.Resource<scene::AnimationPreview>();
		const auto *scripted = store.Resource<scene::ScriptedPoses>();
		if (scripted != nullptr && scripted->Bones.empty()) scripted = nullptr;
		if (!sameRows) {
			drawList.SkinnedRows.clear();
			for (uint32_t row = 0; row < drawList.Instances.size(); row++) {
				scene::DrawInstance &instance = drawList.Instances[row];
				instance.SkinFirst = 0;
				instance.SkinCount = 0;
				if (store.Get<scene::Skeleton>(ecs::Entity(instance.Source)) != nullptr)
					drawList.SkinnedRows.push_back(row);
			}
		}
		const ecs::ComponentId hierarchy = ecs::Components::Of<ecs::Hierarchy>();
		static const std::array bones{ecs::Components::Of<scene::Bone>()};
		const uint64_t layout = ecs::MembershipStamp(store, bones).Value();
		const uint64_t parents = store.ComponentMutationVersion(hierarchy);
		// Parents a caller can still write through a reference tell of no change.
		const bool escaped = store.ComponentMutationEscaped(hierarchy);
		for (const uint32_t row : drawList.SkinnedRows) {
			scene::DrawInstance &instance = drawList.Instances[row];
			instance.SkinFirst = 0;
			instance.SkinCount = 0;
			const ecs::Entity source(instance.Source);
			const scene::Skeleton *skeleton = store.Get<scene::Skeleton>(source);
			if (skeleton == nullptr) continue;
			// A skinned part of a motor rig has no bones: it wears its root's, bound
			// in the root's frame at the place it rests there.
			const float poseScale = skeleton->PoseScale;
			const scene::CharacterLimb *limb =
				skeleton->JointCount == 0 ? store.Get<scene::CharacterLimb>(source) : nullptr;
			const ecs::Entity rig = limb == nullptr ? source : limb->Root;
			const scene::Bone *carrier = limb == nullptr ? nullptr : store.Get<scene::Bone>(limb->Bone);
			const core::CFrame ride = limb == nullptr	   ? core::CFrame()
									  : carrier == nullptr ? limb->Offset
														   : carrier->InverseBind.Inverse() * limb->Offset;
			skeleton = store.Get<scene::Skeleton>(rig);
			if (skeleton == nullptr || skeleton->JointCount == 0 ||
				skeleton->JointCount > scene::MAX_JOINTS || !std::isfinite(poseScale) || poseScale <= 0)
				continue;
			SkinPose &pose = drawList.SkinPoses[source.Id];
			if (pose.Collection == collection) {
				instance.SkinFirst = pose.First;
				instance.SkinCount = skeleton->JointCount;
				continue;
			}
			if (pose.Collection + 1 != collection || pose.Cuts != instance.Cuts) pose = {};
			// Bones stand where the part is on this tick, and the row is drawn
			// between ticks or where a client predicts it. A palette taken from the
			// tick's own frame lets the row carry its bones along.
			const scene::Transform *stands = store.Get<scene::Transform>(source);
			const core::CFrame placed = stands == nullptr ? core::CFrame() : stands->Frame;
			const glm::quat back = glm::conjugate(placed.Rotation());
			instance.SkinFirst = static_cast<uint32_t>(drawList.JointFrames.size());
			instance.SkinCount = skeleton->JointCount;
			drawList.JointFrames.resize(drawList.JointFrames.size() + skeleton->JointCount);
			bool forPicture = false;
			// Walked again only when something was made, gone or moved.
			if (escaped || pose.BonesOf != rig || pose.BonesLayout != layout ||
				pose.BonesParents != parents) {
				pose.Bones.clear();
				pose.BonesOf = rig;
				pose.BonesLayout = layout;
				pose.BonesParents = parents;
				store.EachDescendant(rig, [&](ecs::Entity descendant) {
					if (store.Has<scene::Bone>(descendant)) pose.Bones.push_back(descendant);
				});
			}
			for (const ecs::Entity descendant : pose.Bones) {
				const scene::Bone *bone = store.Get<scene::Bone>(descendant);
				if (bone != nullptr && bone->Joint < skeleton->JointCount) {
					core::CFrame posed = bone->WorldFrame;
					if (scripted != nullptr && !forPicture) {
						const auto written = scripted->Bones.find(descendant);
						forPicture = written != scripted->Bones.end() && written->second.ForPicture;
					}
					if (preview != nullptr) {
						const auto previewed = preview->WorldFrames.find(descendant);
						if (previewed != preview->WorldFrames.end()) posed = previewed->second;
					}
					// The part's place comes off before anything is turned. Far from the world's
					// zero every other order rounds each bone by itself, by millimetres at 8 km.
					const core::CFrame held(
						placed.PointToObjectSpace(posed.Position), glm::normalize(back * posed.Rotation())
					);
					auto frame = held * bone->InverseBind * ride;
					frame.Position = frame.Position * (1.0f / poseScale);
					drawList.JointFrames[instance.SkinFirst + bone->Joint] = frame;
				}
			}
			pose.Collection = collection;
			pose.First = instance.SkinFirst;
			pose.Cuts = instance.Cuts;
			worn++;
			const auto joints =
				std::span(drawList.JointFrames).subspan(instance.SkinFirst, instance.SkinCount);
			if (BlendSkinPose(pose, joints, tick, alpha, forPicture)) drawList.PosesMove = true;
		}
		if (drawList.SkinPoses.size() != worn)
			std::erase_if(drawList.SkinPoses, [collection](const auto &entry) {
				return entry.second.Collection != collection;
			});
		ENGINE_DELTA_ROWS("render.draws.skin", drawList.SkinnedRows.size(), worn);
		core::FrameGraph::Count(
			"skin joints", core::ProfileCategory::Bones, static_cast<double>(drawList.JointFrames.size())
		);
	}

	void RebaseSkinPalettes(
		std::span<scene::DrawInstance> instances,
		std::span<const core::CFrame> source,
		std::vector<core::CFrame> &destination
	) {
		for (scene::DrawInstance &instance : instances) {
			const uint64_t end = static_cast<uint64_t>(instance.SkinFirst) + instance.SkinCount;
			if (instance.SkinCount == 0 || end > source.size() ||
				destination.size() > std::numeric_limits<uint32_t>::max() - instance.SkinCount) {
				instance.SkinFirst = 0;
				instance.SkinCount = 0;
				continue;
			}
			const size_t first = instance.SkinFirst;
			instance.SkinFirst = static_cast<uint32_t>(destination.size());
			destination.insert(destination.end(), source.begin() + first, source.begin() + end);
		}
	}
}
