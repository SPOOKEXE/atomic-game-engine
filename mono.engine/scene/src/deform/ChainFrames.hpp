#pragma once

// The world frames of a few bones, and of every bone above them, read from the
// store once. Solving a chain asks for each of its bones several times while
// it turns them, and `ResolveBone` walks the whole way up each time.

#include <engine/core/types/CFrame.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/characters/Animation.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::scene {
	class ChainFrames {
	  public:
		// Reads `chain` and all that is above it. A bone `preview` poses is read
		// from there, as the palette reads it. Every entry must have a `Bone`.
		ChainFrames(
			const ecs::Store &store, std::span<const ecs::Entity> chain, const AnimationPreview *preview
		) {
			if (preview != nullptr && preview->Poses.empty()) preview = nullptr;
			Chain.reserve(chain.size());
			for (const ecs::Entity bone : chain)
				Chain.push_back(NodeOf(store, bone, preview));
		}

		const core::CFrame &Rest(size_t at) const {
			return Nodes[Chain[at]].Rest;
		}

		const core::CFrame &Pose(size_t at) const {
			return Nodes[Chain[at]].Pose;
		}

		// Gives the chain's bone `at` a new pose here. The store is the caller's.
		void SetPose(size_t at, const core::CFrame &pose) {
			Node &node = Nodes[Chain[at]];
			node.Pose = pose;
			node.Local = node.Rest * pose;
		}

		// Its world frame from the poses as they are here: `ResolveBone`,
		// multiplied in the same order so that it is the same to the last bit.
		core::CFrame World(size_t at) const {
			const Node *node = &Nodes[Chain[at]];
			core::CFrame frame = node->Local;
			while (node->Above != NONE) {
				node = &Nodes[node->Above];
				frame = node->Local * frame;
			}
			return node->OnRig ? node->Rig * frame : frame;
		}

		// The frame its rest pose is measured from.
		core::CFrame Parent(size_t at) const {
			return World(at) * Nodes[Chain[at]].Local.Inverse();
		}

	  private:
		static constexpr uint32_t NONE = UINT32_MAX;

		struct Node {
			ecs::Entity Bone;
			core::CFrame Rest, Pose, Local;
			// The next bone up, or `NONE` at the top, which stands on `Rig`
			// when there is a skeleton over it.
			uint32_t Above = NONE;
			bool OnRig = false;
			core::CFrame Rig;
		};

		// The node of `bone`, read with everything above it that is not yet here.
		uint32_t NodeOf(const ecs::Store &store, ecs::Entity bone, const AnimationPreview *preview) {
			const uint32_t first = Find(bone);
			if (first != NONE) return first;
			uint32_t below = Add(store, bone, preview);
			const uint32_t added = below;
			for (ecs::Entity walk = store.ParentOf(bone); walk != ecs::NULL_ENTITY;
				 walk = store.ParentOf(walk)) {
				if (store.Get<Bone>(walk) != nullptr) {
					const uint32_t known = Find(walk);
					const uint32_t above = known != NONE ? known : Add(store, walk, preview);
					Nodes[below].Above = above;
					if (known != NONE) break;
					below = above;
					continue;
				}
				if (store.Get<Skeleton>(walk) != nullptr) {
					const Transform *placement = store.Get<Transform>(walk);
					Nodes[below].OnRig = true;
					Nodes[below].Rig = placement != nullptr ? placement->Frame : core::CFrame();
					break;
				}
			}
			return added;
		}

		// Newest first, as a chain's next bone hangs from the one just read.
		uint32_t Find(ecs::Entity bone) const {
			for (size_t at = Nodes.size(); at-- > 0;)
				if (Nodes[at].Bone == bone) return static_cast<uint32_t>(at);
			return NONE;
		}

		uint32_t Add(const ecs::Store &store, ecs::Entity bone, const AnimationPreview *preview) {
			const Bone *row = store.Get<Bone>(bone);
			Node node;
			node.Bone = bone;
			node.Rest = row->Rest;
			node.Pose = row->Transform;
			if (preview != nullptr)
				if (const auto posed = preview->Poses.find(bone); posed != preview->Poses.end())
					node.Pose = posed->second;
			node.Local = node.Rest * node.Pose;
			Nodes.push_back(node);
			return static_cast<uint32_t>(Nodes.size() - 1);
		}

		std::vector<Node> Nodes;
		std::vector<uint32_t> Chain;
	};
}
