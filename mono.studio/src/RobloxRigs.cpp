#include "RobloxRigs.hpp"

#include <engine/core/types/TweenInfo.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/meshes/Skinning.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <utility>
#include <vector>

namespace studio {

	namespace {
		using engine::bake::RobloxInstance;
		using engine::core::CFrame;
		using engine::core::EasingDirection;
		using engine::core::EasingStyle;
		using engine::ecs::Entity;
		using engine::ecs::Store;

		// Linear keys an eased span is sampled into.
		constexpr int EASED_KEYS = 8;

		// One key of one bone, and how it leads to the next.
		struct PoseKey {
			float Time = 0.0f;
			CFrame Frame;
			int64_t Style = 0;
			int64_t Direction = 0;
		};

		template <class T>
		const T *
		ValueOf(const RobloxInstance &node, std::string_view name, engine::bake::RobloxValueKind kind) {
			for (const engine::bake::RobloxProperty &property : node.Properties)
				if (property.Name == name && property.Value.Kind() == kind) return &property.Value.As<T>();
			return nullptr;
		}

		template <class Visit> void EachPose(const RobloxInstance &node, const Visit &visit) {
			for (const RobloxInstance &child : node.Children) {
				if (child.ClassName != "Pose") continue;
				visit(child);
				EachPose(child, visit);
			}
		}

		float TimeOf(const RobloxInstance &keyframe) {
			const double *time = ValueOf<double>(keyframe, "Time", engine::bake::RobloxValueKind::Number);
			return time == nullptr || !std::isfinite(*time) ? 0.0f
															: std::max(0.0f, static_cast<float>(*time));
		}

		// `Enum.PoseEasingStyle`, which numbers its styles its own way.
		EasingStyle StyleOf(int64_t style) {
			switch (style) {
			case 2:
				return EasingStyle::Elastic;
			case 3:
			case 5:
				return EasingStyle::Cubic;
			case 4:
				return EasingStyle::Bounce;
			default:
				return EasingStyle::Linear;
			}
		}

		void
		AppendKeys(std::vector<engine::assets::AnimationKeyframe> &out, const std::vector<PoseKey> &keys) {
			for (size_t index = 0; index < keys.size(); index++) {
				const PoseKey &key = keys[index];
				out.push_back({key.Time, key.Frame});
				if (index + 1 == keys.size() || key.Style == 0) continue;
				const PoseKey &next = keys[index + 1];
				const float span = next.Time - key.Time;
				// `Constant` holds until the next key.
				if (key.Style == 1) {
					const float last = std::nextafter(next.Time, key.Time);
					if (last > key.Time) out.push_back({last, key.Frame});
					continue;
				}
				const auto direction = key.Direction == 0	? EasingDirection::In
									   : key.Direction == 1 ? EasingDirection::Out
															: EasingDirection::InOut;
				for (int step = 1; step < EASED_KEYS; step++) {
					const float alpha = static_cast<float>(step) / EASED_KEYS;
					const float at = key.Time + span * alpha;
					if (at <= out.back().Time || at >= next.Time) continue;
					const float eased = engine::core::TweenInfo::Ease(alpha, StyleOf(key.Style), direction);
					out.push_back({at, key.Frame.Lerp(next.Frame, eased)});
				}
			}
		}

		size_t BonesHeld(const Store &store, Entity root, const std::vector<std::string_view> &names) {
			const RigSlots slots = RigSlotsOf(store, root);
			return static_cast<size_t>(std::ranges::count_if(names, [&](std::string_view name) {
				return slots.contains(name);
			}));
		}
	}

	RigSlots RigSlotsOf(const Store &store, Entity root) {
		RigSlots slots;
		store.EachDescendant(root, [&](Entity child) {
			if (const auto *bone = store.Get<engine::scene::Bone>(child);
				bone != nullptr && bone->Joint != engine::scene::NO_JOINT)
				slots.try_emplace(store.InstanceNameOf(child).Text(), bone->Joint);
		});
		return slots;
	}

	Entity RigForSequence(Store &store, Entity instance, const RobloxInstance &sequence) {
		std::vector<std::string_view> names;
		for (const RobloxInstance &keyframe : sequence.Children)
			EachPose(keyframe, [&](const RobloxInstance &pose) { names.push_back(pose.Name); });
		std::ranges::sort(names);
		names.erase(std::unique(names.begin(), names.end()), names.end());

		Entity best = engine::ecs::NULL_ENTITY;
		size_t most = 0;
		const auto consider = [&](Entity root) {
			const auto *skeleton = store.Get<engine::scene::Skeleton>(root);
			if (skeleton == nullptr || skeleton->JointCount == 0) return;
			if (const size_t held = BonesHeld(store, root, names); held > most) {
				most = held;
				best = root;
			}
		};
		for (Entity walk = store.ParentOf(instance); walk != engine::ecs::NULL_ENTITY;
			 walk = store.ParentOf(walk)) {
			if (!store.IsA(walk, engine::scene::ModelClass())) continue;
			store.EachDescendant(walk, consider);
			if (best != engine::ecs::NULL_ENTITY) return best;
		}
		std::vector<Entity> rigs;
		store.Query<const engine::scene::Skeleton>().Each([&](Entity root, const engine::scene::Skeleton &) {
			rigs.push_back(root);
		});
		for (const Entity root : rigs)
			consider(root);
		return best;
	}

	engine::assets::AnimationData
	ReadKeyframeSequence(const RobloxInstance &sequence, const RigSlots &slots) {
		using engine::bake::RobloxValueKind;
		engine::assets::AnimationData clip;
		std::vector<const RobloxInstance *> keyframes;
		for (const RobloxInstance &child : sequence.Children)
			if (child.ClassName == "Keyframe") keyframes.push_back(&child);
		std::ranges::stable_sort(keyframes, {}, [](const RobloxInstance *key) { return TimeOf(*key); });

		std::map<uint16_t, std::vector<PoseKey>> channels;
		for (const RobloxInstance *keyframe : keyframes) {
			const float time = TimeOf(*keyframe);
			clip.Duration = std::max(clip.Duration, time);
			EachPose(*keyframe, [&](const RobloxInstance &pose) {
				const auto slot = slots.find(pose.Name);
				const double *weight = ValueOf<double>(pose, "Weight", RobloxValueKind::Number);
				const CFrame *frame = ValueOf<CFrame>(pose, "CFrame", RobloxValueKind::CFrame);
				if (slot == slots.end() || frame == nullptr || (weight != nullptr && *weight <= 0.0)) return;
				const int64_t *style = ValueOf<int64_t>(pose, "EasingStyle", RobloxValueKind::Integer);
				const int64_t *direction =
					ValueOf<int64_t>(pose, "EasingDirection", RobloxValueKind::Integer);
				auto &keys = channels[slot->second];
				if (!keys.empty() && keys.back().Time >= time) return;
				keys.push_back(
					{time, *frame, style == nullptr ? 0 : *style, direction == nullptr ? 0 : *direction}
				);
			});
			for (const RobloxInstance &marker : keyframe->Children)
				if (marker.ClassName == "KeyframeMarker" && !marker.Name.empty() &&
					marker.Name.size() <= engine::assets::Animation::MAXIMUM_NAME_BYTES &&
					clip.Markers.size() < engine::assets::Animation::MAXIMUM_MARKERS)
					clip.Markers.push_back({marker.Name, time});
		}
		for (const auto &[joint, keys] : channels) {
			engine::assets::AnimationChannel channel;
			channel.Joint = joint;
			AppendKeys(channel.Keys, keys);
			clip.Channels.push_back(std::move(channel));
		}
		return clip;
	}

	void SkinToRig(
		const engine::bake::RobloxMesh &mesh,
		const RigSlots &slots,
		uint16_t fallback,
		engine::scene::EditableMeshGeometry &geometry
	) {
		std::vector<uint16_t> slotOf;
		for (size_t index = 0; index < mesh.Bones.size(); index++) {
			uint16_t slot = fallback;
			size_t walk = index;
			// As many steps as there are bones, so a looped file still ends.
			for (size_t step = 0; step < mesh.Bones.size() && walk < mesh.Bones.size(); step++) {
				if (const auto found = slots.find(mesh.Bones[walk].Name); found != slots.end()) {
					slot = found->second;
					break;
				}
				walk = mesh.Bones[walk].Parent;
			}
			slotOf.push_back(slot);
		}
		geometry.Joints.resize(mesh.Joints.size());
		geometry.Weights.resize(mesh.Weights.size());
		for (size_t vertex = 0; vertex < mesh.Joints.size(); vertex++)
			for (size_t slot = 0; slot < 4; slot++) {
				geometry.Joints[vertex][slot] = slotOf[mesh.Joints[vertex][slot]];
				geometry.Weights[vertex][slot] = static_cast<float>(mesh.Weights[vertex][slot]) / 255.0f;
			}
	}
}
