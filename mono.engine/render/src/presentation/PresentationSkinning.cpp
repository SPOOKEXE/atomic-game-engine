#include <engine/core/FrameGraph.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/meshes/Skinning.hpp>

#include <cmath>
#include <limits>

namespace engine::render {
	void CollectSkinPalettes(ecs::Store &store, DrawList &drawList) {
		ENGINE_PROFILE_CAT("build skin palettes", engine::core::ProfileCategory::Bones);
		drawList.JointFrames.clear();
		// An editor's previewed bones are skinned from the preview's frames.
		const auto *preview = store.Resource<scene::AnimationPreview>();
		for (scene::DrawInstance &instance : drawList.Instances) {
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
			instance.SkinFirst = static_cast<uint32_t>(drawList.JointFrames.size());
			instance.SkinCount = skeleton->JointCount;
			drawList.JointFrames.resize(drawList.JointFrames.size() + skeleton->JointCount);
			store.EachDescendant(rig, [&](ecs::Entity descendant) {
				const scene::Bone *bone = store.Get<scene::Bone>(descendant);
				if (bone != nullptr && bone->Joint < skeleton->JointCount) {
					core::CFrame skinning = scene::SkinningFrameOf(*bone);
					if (preview != nullptr) {
						const auto previewed = preview->WorldFrames.find(descendant);
						if (previewed != preview->WorldFrames.end())
							skinning = previewed->second * bone->InverseBind;
					}
					auto frame = instance.Frame.Inverse() * skinning * ride;
					frame.Position = frame.Position * (1.0f / poseScale);
					drawList.JointFrames[instance.SkinFirst + bone->Joint] = frame;
				}
			});
		}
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
