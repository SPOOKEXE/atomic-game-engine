#include <engine/core/FrameGraph.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/MotorRigs.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/meshes/Skinning.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace engine::scene {

	namespace {
		using core::CFrame;
		using core::Vector3;
		using ecs::Entity;

		// One motor of a rig, ordered so that a motor comes after the one that
		// moves its `Part0`.
		struct Link {
			Entity Motor;
			JointInstance Joint;
		};

		// The model a rig's root sits in that something animates, or null.
		Entity AnimatedModel(const ecs::Store &store, Entity root) {
			for (Entity walk = store.ParentOf(root); walk != ecs::NULL_ENTITY; walk = store.ParentOf(walk)) {
				if (!store.IsA(walk, ModelClass())) continue;
				bool animated = false;
				store.EachDescendant(walk, [&](Entity child) {
					animated = animated || store.Has<Humanoid>(child) || store.Has<Animator>(child);
				});
				return animated ? walk : ecs::NULL_ENTITY;
			}
			return ecs::NULL_ENTITY;
		}

		// The mesh a part draws when it carries skin weights, or null.
		const EditableMesh *SkinnedMeshOf(const ecs::Store &store, Entity part) {
			const auto *mesh = store.Get<Visual>(part);
			uint64_t id = 0;
			if (mesh == nullptr || !EditableMeshInstanceOf(mesh->Mesh, id)) return nullptr;
			const Entity source(id);
			const auto *geometry = store.Alive(source) ? store.Get<EditableMesh>(source) : nullptr;
			return geometry != nullptr && !geometry->Joints.empty() ? geometry : nullptr;
		}

		Entity BoneNamed(const ecs::Store &store, Entity parent, std::string_view name) {
			Entity found = ecs::NULL_ENTITY;
			store.EachChild(parent, [&](Entity child) {
				if (found == ecs::NULL_ENTITY && store.Has<Bone>(child) &&
					store.InstanceNameOf(child).Text() == name)
					found = child;
			});
			return found;
		}

		void SetFlag(ecs::Store &store, Entity part, const core::Name &property, bool value) {
			(void)store.SetProperty(part, property, &value, sizeof(value));
		}

		// Numbers every bone under `root` and names the rig after its joints.
		bool NumberBones(ecs::Store &store, Entity root) {
			std::vector<Entity> bones;
			std::vector<CFrame> rested;
			uint64_t hash = 14695981039346656037ull;
			const auto mix = [&hash](uint64_t value) { hash = (hash ^ value) * 1099511628211ull; };
			const auto append = [&](Entity parent, size_t slot, const CFrame &frame) {
				std::vector<Entity> children;
				store.EachChild(parent, [&](Entity child) {
					if (store.Has<Bone>(child)) children.push_back(child);
				});
				std::stable_sort(children.begin(), children.end(), [&](Entity left, Entity right) {
					return store.InstanceNameOf(left).Text() < store.InstanceNameOf(right).Text();
				});
				for (const Entity child : children) {
					bones.push_back(child);
					rested.push_back(frame * store.Get<Bone>(child)->Rest);
					mix(slot);
					const std::string_view name = store.InstanceNameOf(child).Text();
					for (const char letter : name)
						mix(static_cast<unsigned char>(letter));
				}
			};
			append(root, NO_JOINT, CFrame());
			for (size_t slot = 0; slot < bones.size(); slot++)
				append(bones[slot], slot, CFrame(rested[slot]));

			if (store.Get<Skeleton>(root) == nullptr) {
				char name[32];
				std::snprintf(name, sizeof(name), "Rig-%016llx", static_cast<unsigned long long>(hash));
				Skeleton skeleton;
				skeleton.Rig = core::Name(name);
				store.Set(root, skeleton);
			}
			if (const std::string refused = BindSkeletonBones(store, root, bones); !refused.empty()) {
				ENGINE_WARN("motor rig '{}': {}", store.InstanceNameOf(root).Text(), refused);
				return false;
			}
			for (size_t slot = 0; slot < bones.size(); slot++)
				store.GetMutable<Bone>(bones[slot])->InverseBind = rested[slot].Inverse();
			return true;
		}

		// Gives a humanoid's root the capsule it stands on.
		void
		StandOnCapsule(ecs::Store &store, Entity root, Humanoid &humanoid, const std::vector<Entity> &limbs) {
			Collider *collider = store.GetMutable<Collider>(root);
			const auto *bounds = store.Get<Bounds>(root);
			const auto *placed = store.Get<Transform>(root);
			if (collider == nullptr || bounds == nullptr || placed == nullptr) return;
			float reach = bounds->HalfExtent.Y + humanoid.HipHeight;
			// A rig that states no hip height stands on its own limbs.
			if (humanoid.HipHeight <= 0.0f) {
				for (const Entity limb : limbs) {
					const auto *size = store.Get<Bounds>(limb);
					const auto *at = store.Get<Transform>(limb);
					if (size == nullptr || at == nullptr) continue;
					const Vector3 centre = placed->Frame.PointToObjectSpace(at->Frame.Position);
					reach = std::max(reach, size->HalfExtent.Y - centre.Y);
				}
			}
			humanoid.CapsuleHipHeight = humanoid.HipHeight;
			humanoid.StoodHipHeight = humanoid.HipHeight;
			const float radius = std::min(std::max(bounds->HalfExtent.X, bounds->HalfExtent.Z), reach);
			collider->Shape = ShapeKind::Capsule;
			collider->Extent = Vector3{radius, reach - radius, radius};
		}

		size_t BindRig(ecs::Store &store, Entity root, const std::vector<Link> &links) {
			const Entity model = AnimatedModel(store, root);
			if (model == ecs::NULL_ENTITY) return 0;
			const Entity holder = store.FindFirstChildWhichIsA(model, HumanoidClass(), true);

			// Each moved part's bone, and where the part sits in it.
			std::unordered_map<Entity, std::pair<Entity, CFrame>> held;
			std::vector<Entity> limbs;
			for (const Link &link : links) {
				const auto parent = held.find(link.Joint.Part0);
				const bool top = parent == held.end();
				const Entity above = top ? root : parent->second.first;
				const std::string_view name = store.InstanceNameOf(link.Joint.Part1).Text();
				Entity bone = BoneNamed(store, above, name);
				if (bone == ecs::NULL_ENTITY) {
					bone = ecs::Store::IsPredicted(root) ? store.CreatePredictedInstance(BoneClass(), name)
														 : store.CreateInstance(BoneClass(), name);
					if (bone == ecs::NULL_ENTITY) return 0;
					store.SetParent(bone, above);
				}
				store.GetMutable<Bone>(bone)->Rest =
					top ? link.Joint.C0 : parent->second.second * link.Joint.C0;
				held.emplace(link.Joint.Part1, std::pair{bone, link.Joint.C1.Inverse()});
				limbs.push_back(link.Joint.Part1);
			}
			if (!NumberBones(store, root)) return 0;

			static const core::Name anchored("Anchored");
			static const core::Name collides("CanCollide");
			for (const Link &link : links) {
				const Entity part = link.Joint.Part1;
				const auto [bone, offset] = held.at(part);
				store.Set(part, CharacterLimb{root, bone, offset, 0});
				SkinMotorLimb(store, part);
				SetFlag(store, part, anchored, true);
				if (holder != ecs::NULL_ENTITY) SetFlag(store, part, collides, false);
				store.GetMutable<MotorJoint>(link.Motor)->Bone = bone;
				// Physics reads the joint list by what changed in it.
				(void)store.GetMutable<JointInstance>(link.Motor);
			}

			if (holder != ecs::NULL_ENTITY) {
				Humanoid *humanoid = store.GetMutable<Humanoid>(holder);
				if (humanoid->RootPart == ecs::NULL_ENTITY) humanoid->RootPart = root;
				StandOnCapsule(store, root, *humanoid, limbs);
			}
			store.EachDescendant(model, [&](Entity child) {
				const auto *animator = store.Get<Animator>(child);
				if (animator != nullptr && animator->Rig == ecs::NULL_ENTITY)
					store.GetMutable<Animator>(child)->Rig = root;
			});
			return links.size();
		}
	}

	namespace {
		MotorRigState StateOf(ecs::Store &store) {
			return {
				store.ComponentMutationVersion(ecs::Components::Of<MotorJoint>()),
				store.ComponentMutationVersion(ecs::Components::Of<JointInstance>()),
				store.CountMatching<Humanoid>() + store.CountMatching<Animator>()
			};
		}

		bool SameFrame(const CFrame &left, const CFrame &right) {
			return left.Position == right.Position && left.Rotation() == right.Rotation();
		}

		// Moves a bound motor's bone to a `C0` or `C1` written since it was bound.
		void FollowJoint(ecs::Store &store, const Link &link) {
			const Entity entity = store.Get<MotorJoint>(link.Motor)->Bone;
			const Bone *bone = store.Get<Bone>(entity);
			const auto *limb = store.Get<CharacterLimb>(link.Joint.Part1);
			if (bone == nullptr || limb == nullptr || limb->Bone != entity) return;
			const auto *above = store.Get<CharacterLimb>(link.Joint.Part0);
			const CFrame rest = above == nullptr || above->Bone == ecs::NULL_ENTITY
									? link.Joint.C0
									: above->Offset * link.Joint.C0;
			const CFrame offset = link.Joint.C1.Inverse();
			if (!SameFrame(bone->Rest, rest)) store.GetMutable<Bone>(entity)->Rest = rest;
			if (!SameFrame(limb->Offset, offset))
				store.GetMutable<CharacterLimb>(link.Joint.Part1)->Offset = offset;
		}
	}

	ecs::ClassId Motor6DClass() {
		EnsureClassTree();
		return ecs::Classes::Find(core::Name("Motor6D"));
	}

	bool MovesBone(const ecs::Store &store, ecs::Entity joint) {
		const auto *motor = store.Get<MotorJoint>(joint);
		return motor != nullptr && motor->Bone != ecs::NULL_ENTITY;
	}

	void SkinMotorLimb(ecs::Store &store, ecs::Entity part) {
		const EditableMesh *mesh = SkinnedMeshOf(store, part);
		const auto *limb = store.Get<CharacterLimb>(part);
		const Skeleton *rig = limb == nullptr ? nullptr : store.Get<Skeleton>(limb->Root);
		if (mesh == nullptr || rig == nullptr) return;
		Skeleton skin;
		skin.Rig = rig->Rig;
		if (const auto *bounds = store.Get<Bounds>(part)) {
			const auto [low, high] =
				std::ranges::minmax(mesh->Positions, {}, [](const Vector3 &at) { return at.Y; });
			if (high.Y - low.Y > 1e-6f) skin.PoseScale = bounds->HalfExtent.Y * 2.0f / (high.Y - low.Y);
		}
		store.Set(part, skin);
	}

	size_t BindMotorRigs(ecs::Store &store) {
		const auto *seen = store.Resource<MotorRigState>();
		if (seen != nullptr && *seen == StateOf(store)) return 0;

		// Which unbound motor moves each part, and each part's motors outward.
		std::unordered_map<Entity, std::vector<Link>> outward;
		std::unordered_set<Entity> moved;
		std::vector<Link> posed;
		const bool replica = store.AdoptOnly();
		store.Query<const MotorJoint, const JointInstance>().Each(
			[&](Entity motor, const MotorJoint &held, const JointInstance &joint) {
				if (held.Bone != ecs::NULL_ENTITY) {
					posed.push_back({motor, joint});
					return;
				}
				if (!joint.Enabled || joint.Part0 == joint.Part1 || !store.Has<Transform>(joint.Part0) ||
					!store.Has<Transform>(joint.Part1) || (replica && !ecs::Store::IsPredicted(joint.Part1)))
					return;
				// The first motor of a part moves it; a second would be a loop.
				if (moved.insert(joint.Part1).second) outward[joint.Part0].push_back({motor, joint});
			}
		);

		for (const Link &link : posed)
			FollowJoint(store, link);

		std::vector<Entity> roots;
		for (const auto &[part, links] : outward)
			if (!moved.contains(part)) roots.push_back(part);
		std::sort(roots.begin(), roots.end(), [](Entity left, Entity right) { return left.Id < right.Id; });

		size_t bound = 0;
		for (const Entity root : roots) {
			std::vector<Link> links = outward.at(root);
			for (size_t index = 0; index < links.size(); index++)
				if (const auto next = outward.find(links[index].Joint.Part1); next != outward.end())
					links.insert(links.end(), next->second.begin(), next->second.end());
			bound += BindRig(store, root, links);
		}
		store.SetResource(StateOf(store));
		return bound;
	}

	void RegisterMotorRigSystems(ecs::Scheduler &scheduler, ecs::Phase phase) {
		if (scheduler.HasSystem("character.motor-rigs", phase)) return;
		scheduler.Add("character.motor-rigs", phase, [](ecs::Store &store) { (void)BindMotorRigs(store); });
		scheduler.SetCategory("character.motor-rigs", core::ProfileCategory::Bones);
	}
}
