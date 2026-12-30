#include "../PartInternal.hpp"
#include "../PropertyTags.hpp"
#include "../deform/EnumField.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/characters/CharacterHold.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Ragdoll.hpp>
#include <engine/scene/meshes/Skinning.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <type_traits>
#include <utility>

namespace engine::scene {

	namespace {
		using core::CFrame;
		using core::Name;
		using core::Vector3;
		using ecs::Classes;
		using ecs::Components;
		using ecs::Entity;

		constexpr float LEAST_SIZE = 0.01f, MOST_SIZE = 100.0f;
		constexpr float MOST_OFFSET = 1000.0f;

		constexpr ecs::ComponentDoc RAGDOLL_COMPONENT_DOCS[] = {
			{"scene.RagdollController",
			 "On a `RagdollController`: whether its character is limp, is asked to be, or waits for room to "
			 "get up, and when a limp one gets up by itself."},
			{"scene.RagdollLimb",
			 "On a `RagdollLimb`: the bone one limb moves, the bone it hangs from, its shape, share of the "
			 "mass, joint limits and self-collision group. Saved by name."},
			{"scene.RagdollBody",
			 "On each body of a limp character: its controller, the bone it turns and where it sits on it."},
			{"scene.RagdollPose",
			 "On a bone a limb turns, where the character is drawn: the limb's place, the animated pose "
			 "under it and how much of each shows."},
		};

		constexpr ecs::PropertyDoc CONTROLLER_DOCS[] = {
			{"Enabled", "Whether the character may go limp. Turned off, a limp one gets up."},
			{"Active",
			 "Set it on the server to make the character go limp, or to get it up again. It stays limp "
			 "until there is room to stand."},
			{"AutoRecover", "Whether a live character that has come to rest gets up by itself."},
			{"MinimumTime", "The shortest time down before AutoRecover, in seconds."},
			{"RestSpeed", "How slow the body has to be for AutoRecover, in metres per second."},
			{"Mass", "The whole body's mass, in kilograms, shared out by each limb's MassShare."},
			{"Limp", "Whether the limbs are simulated now. Read only."},
			{"Blocked", "Whether the character would get up and has no room to. Read only."},
			{"Revision", "Moves each time the character goes limp and each time it gets up. Read only."},
		};

		constexpr ecs::PropertyDoc LIMB_DOCS[] = {
			{"Bone", "The name of the bone this limb moves."},
			{"ParentBone",
			 "The name of the bone whose limb this one hangs from. The limb with none carries the "
			 "character's root."},
			{"Group",
			 "Limbs of one group pass through each other. A limb and the one it hangs from always do."},
			{"Shape", "The body's collision shape."},
			{"Size", "The body's full size, in metres, at the rig's authored size."},
			{"Offset", "The middle of the body in its bone's frame."},
			{"LowerAngles",
			 "The least the bone may turn from rest about its X, Y and Z axes, in degrees. An axis whose "
			 "lower and upper are equal does not turn, and one of 180 each way turns freely."},
			{"UpperAngles", "The most the bone may turn from rest about its X, Y and Z axes, in degrees."},
			{"MassShare", "This limb's share of the controller's Mass, beside the other limbs'."},
		};

		bool FiniteVector(const Vector3 &value) {
			return std::isfinite(value.X) && std::isfinite(value.Y) && std::isfinite(value.Z);
		}

		bool SamePose(const CFrame &a, const CFrame &b) {
			return a.Position == b.Position && a.Rotation() == b.Rotation();
		}

		bool FiniteFrame(const CFrame &frame) {
			const glm::quat turn = frame.Rotation();
			return FiniteVector(frame.Position) && std::isfinite(turn.x) && std::isfinite(turn.y) &&
				   std::isfinite(turn.z) && std::isfinite(turn.w);
		}

		float Within(float value, float least, float most, float otherwise) {
			return std::isfinite(value) ? std::clamp(value, least, most) : otherwise;
		}

		// `limb` with every number in range, at `scale` times its authored size.
		RagdollLimb Checked(RagdollLimb limb, float scale) {
			if (!FiniteFrame(limb.Offset)) limb.Offset = CFrame();
			Vector3 &at = limb.Offset.Position;
			at =
				Vector3{
					std::clamp(at.X, -MOST_OFFSET, MOST_OFFSET),
					std::clamp(at.Y, -MOST_OFFSET, MOST_OFFSET),
					std::clamp(at.Z, -MOST_OFFSET, MOST_OFFSET)
				} *
				scale;
			const auto size = [scale](float value) {
				return Within(value * scale, LEAST_SIZE, MOST_SIZE, 1.0f);
			};
			limb.Size = {size(limb.Size.X), size(limb.Size.Y), size(limb.Size.Z)};
			const auto angles = [](float &lower, float &upper) {
				lower = Within(lower, -180.0f, 180.0f, 0.0f);
				upper = Within(upper, -180.0f, 180.0f, 0.0f);
				if (upper < lower) std::swap(lower, upper);
			};
			angles(limb.LowerAngles.X, limb.UpperAngles.X);
			angles(limb.LowerAngles.Y, limb.UpperAngles.Y);
			angles(limb.LowerAngles.Z, limb.UpperAngles.Z);
			limb.MassShare = Within(limb.MassShare, 0.001f, 1000.0f, 1.0f);
			if (limb.Shape != ShapeKind::Sphere && limb.Shape != ShapeKind::Capsule &&
				limb.Shape != ShapeKind::Cylinder)
				limb.Shape = ShapeKind::Box;
			return limb;
		}

		// A field physics writes and a script reads.
		template <auto Member> ecs::PropertyDescriptor Told(std::string_view name) {
			using Value = std::remove_cvref_t<decltype(std::declval<RagdollController>().*Member)>;
			ecs::PropertyDescriptor property;
			property.Name = Name(name);
			property.Type = std::is_same_v<Value, bool> ? ecs::PropertyType::Bool : ecs::PropertyType::Int32;
			property.Size = sizeof(Value);
			property.Kind = ecs::PropertyKind::Computed;
			property.Writable = false;
			property.Reads = &ecs::ComponentSet::Intern({Components::Of<RagdollController>()});
			property.Writes = &ecs::ComponentSet::Intern({});
			property.Get = [](const ecs::Store &store, Entity instance, void *out) {
				const RagdollController *row = store.Get<RagdollController>(instance);
				if (row == nullptr) return false;
				*static_cast<Value *>(out) = row->*Member;
				return true;
			};
			property.Set = [](ecs::Store &, Entity, const void *) { return false; };
			return property;
		}

		std::vector<std::pair<Name, Entity>> BonesOf(const ecs::Store &store, Entity root) {
			std::vector<std::pair<Name, Entity>> bones;
			store.EachDescendant(root, [&](Entity found) {
				if (store.Has<Bone>(found)) bones.emplace_back(store.InstanceNameOf(found), found);
			});
			return bones;
		}

		// The names are text in a file and on the wire: an interned id is this
		// process's own.
		void WriteLimbs(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *rows = static_cast<const RagdollLimb *>(source);
			for (size_t at = 0; at < count; at++) {
				const RagdollLimb &row = rows[at];
				writer.WriteRaw(&row.Offset, sizeof(row.Offset));
				writer.WriteRaw(&row.Size, sizeof(row.Size));
				writer.WriteRaw(&row.LowerAngles, sizeof(row.LowerAngles));
				writer.WriteRaw(&row.UpperAngles, sizeof(row.UpperAngles));
				writer.WriteFloat(row.MassShare);
				writer.WriteName(row.Bone);
				writer.WriteName(row.ParentBone);
				writer.WriteName(row.Group);
				writer.WriteUInt8(static_cast<uint8_t>(row.Shape));
			}
		}

		void ReadLimbs(core::ByteReader &reader, void *destination, size_t count) {
			auto *rows = static_cast<RagdollLimb *>(destination);
			for (size_t at = 0; at < count; at++) {
				RagdollLimb &row = rows[at];
				reader.ReadRaw(&row.Offset, sizeof(row.Offset));
				reader.ReadRaw(&row.Size, sizeof(row.Size));
				reader.ReadRaw(&row.LowerAngles, sizeof(row.LowerAngles));
				reader.ReadRaw(&row.UpperAngles, sizeof(row.UpperAngles));
				row.MassShare = reader.ReadFloat();
				row.Bone = reader.ReadName();
				row.ParentBone = reader.ReadName();
				row.Group = reader.ReadName();
				row.Shape = static_cast<ShapeKind>(reader.ReadUInt8());
			}
		}

		// One bone of a rig as it is being posed.
		struct PosedBone {
			Entity Instance;
			uint16_t Joint = NO_JOINT;
			uint16_t Parent = NO_JOINT;
		};

		// Poses the bones of one rig that carry a `RagdollPose`, parents first.
		size_t PoseRig(ecs::Store &store, Entity rig, std::span<const Entity> limp, float step) {
			const Transform *placed = store.Get<Transform>(rig);
			if (placed == nullptr) return 0;
			std::vector<PosedBone> bones;
			store.EachDescendant(rig, [&](Entity found) {
				if (const Bone *bone = store.Get<Bone>(found))
					bones.push_back({found, bone->Joint, bone->ParentJoint});
			});
			std::stable_sort(bones.begin(), bones.end(), [](const PosedBone &a, const PosedBone &b) {
				return a.Joint < b.Joint;
			});
			std::vector<std::pair<uint16_t, CFrame>> world;
			size_t posed = 0;
			for (const PosedBone &entry : bones) {
				CFrame parent = placed->Frame;
				for (const auto &[joint, frame] : world)
					if (joint == entry.Parent) parent = frame;
				const Bone row = *store.Get<Bone>(entry.Instance);
				CFrame turned = row.Transform;
				if (const RagdollPose *held = store.Get<RagdollPose>(entry.Instance)) {
					RagdollPose pose = *held;
					const bool falling = std::find(limp.begin(), limp.end(), entry.Instance) != limp.end();
					if (!SamePose(row.Transform, pose.Written)) pose.Animated = row.Transform;
					pose.Weight = std::clamp(pose.Weight + (falling ? step : -step), 0.0f, 1.0f);
					const CFrame limb = (parent * row.Rest).Inverse() * pose.World;
					turned = pose.Weight >= 1.0f ? limb : pose.Animated.Lerp(limb, pose.Weight);
					pose.Written = turned;
					if (!SamePose(turned, row.Transform))
						store.GetMutable<Bone>(entry.Instance)->Transform = turned;
					if (!falling && pose.Weight <= 0.0f)
						store.Remove<RagdollPose>(entry.Instance);
					else
						store.Set(entry.Instance, pose);
					posed++;
				}
				world.emplace_back(entry.Joint, parent * row.Rest * turned);
			}
			return posed;
		}
	}

	ecs::Entity RagdollHumanoid(const ecs::Store &store, ecs::Entity controller) {
		const Entity parent = store.ParentOf(controller);
		if (store.Has<Humanoid>(parent)) return parent;
		const Character *rig = store.Get<Character>(parent);
		return rig != nullptr && store.Has<Humanoid>(rig->Humanoid) ? rig->Humanoid : ecs::NULL_ENTITY;
	}

	std::vector<RagdollLimb> R6RagdollLimbs() {
		const auto limb = [](size_t bone,
							 const Vector3 &size,
							 const Vector3 &offset,
							 const Vector3 &lower,
							 const Vector3 &upper,
							 float share) {
			constexpr size_t TORSO = 1;
			RagdollLimb made;
			made.Bone = Name(R6_BONE_NAMES[bone]);
			if (bone != TORSO) made.ParentBone = Name(R6_BONE_NAMES[TORSO]);
			made.Size = size;
			made.Offset = CFrame(offset);
			made.LowerAngles = lower;
			made.UpperAngles = upper;
			made.MassShare = share;
			return made;
		};
		// Arms and legs a little thinner than they are drawn, and arms that do not
		// swing in, so that no limb rests on another where they hang. The torso sits forward of the hips, or
		// a character that stood still would balance on its legs. A positive turn about X swings a hanging
		// limb forwards.
		const Vector3 arm{0.8f, 1.9f, 0.8f}, leg{0.9f, 2.0f, 0.9f};
		return {
			limb(1, {2.0f, 2.0f, 1.0f}, {0.0f, 0.0f, -0.1f}, {}, {}, 0.46f),
			limb(2, {1.5f, 1.0f, 1.5f}, {0.0f, 0.5f, 0.0f}, {-40, -60, -35}, {40, 60, 35}, 0.08f),
			limb(3, arm, {-0.5f, -0.5f, 0.0f}, {-60, -60, -120}, {170, 60, 0}, 0.05f),
			limb(4, arm, {0.5f, -0.5f, 0.0f}, {-60, -60, 0}, {170, 60, 120}, 0.05f),
			limb(5, leg, {0.0f, -1.0f, 0.0f}, {-40, -30, -60}, {110, 30, 15}, 0.18f),
			limb(6, leg, {0.0f, -1.0f, 0.0f}, {-40, -30, -15}, {110, 30, 60}, 0.18f),
		};
	}

	std::vector<RagdollLimbUse> RagdollLimbs(const ecs::Store &store, ecs::Entity controller) {
		const Entity root = RootOfHumanoid(store, RagdollHumanoid(store, controller));
		const Skeleton *skeleton = store.Get<Skeleton>(root);
		if (skeleton == nullptr) return {};

		std::vector<RagdollLimb> described;
		store.EachChild(controller, [&](Entity child) {
			const RagdollLimb *limb = store.Get<RagdollLimb>(child);
			if (limb != nullptr && described.size() < MAXIMUM_RAGDOLL_LIMBS) described.push_back(*limb);
		});
		if (described.empty()) described = R6RagdollLimbs();

		const std::vector<std::pair<Name, Entity>> bones = BonesOf(store, root);
		const float scale = Within(skeleton->PoseScale, 0.01f, 100.0f, 1.0f);
		std::vector<RagdollLimbUse> limbs;
		std::vector<bool> used(described.size(), false);
		// Each round takes the first that hangs from something already taken, so the
		// authored order decides between two for one bone.
		for (bool grew = true; grew;) {
			grew = false;
			for (size_t at = 0; at < described.size(); at++) {
				const RagdollLimb &limb = described[at];
				if (used[at] || !limb.Bone.IsValid()) continue;
				RagdollLimbUse use;
				if (limbs.empty()) {
					if (limb.ParentBone.IsValid()) continue;
				} else {
					const auto parent = std::find_if(limbs.begin(), limbs.end(), [&](const auto &taken) {
						return limb.ParentBone.IsValid() && taken.Limb.Bone == limb.ParentBone;
					});
					if (parent == limbs.end()) continue;
					use.Parent = static_cast<size_t>(parent - limbs.begin());
				}
				used[at] = true;
				const bool twice = std::any_of(limbs.begin(), limbs.end(), [&](const auto &taken) {
					return taken.Limb.Bone == limb.Bone;
				});
				const auto bone = std::find_if(bones.begin(), bones.end(), [&](const auto &named) {
					return named.first == limb.Bone;
				});
				if (twice || bone == bones.end()) continue;
				use.Limb = Checked(limb, scale);
				use.Bone = bone->second;
				limbs.push_back(use);
				grew = true;
				break;
			}
		}
		return limbs;
	}

	std::vector<ecs::Entity> RagdollBodies(const ecs::Store &store, ecs::Entity controller) {
		std::vector<std::pair<uint32_t, Entity>> found;
		store.EachChild(controller, [&](Entity child) {
			const RagdollBody *body = store.Get<RagdollBody>(child);
			if (body != nullptr && body->Controller == controller) found.emplace_back(body->Index, child);
		});
		std::sort(found.begin(), found.end(), [](const auto &a, const auto &b) {
			return a.first != b.first ? a.first < b.first : a.second.Id < b.second.Id;
		});
		std::vector<Entity> bodies;
		for (const auto &[index, body] : found)
			bodies.push_back(body);
		return bodies;
	}

	core::CFrame RagdollBoneFrame(const ecs::Store &store, ecs::Entity body) {
		const Transform *placed = store.Get<Transform>(body);
		const RagdollBody *limb = store.Get<RagdollBody>(body);
		return placed == nullptr || limb == nullptr ? CFrame() : placed->Frame * limb->Offset.Inverse();
	}

	core::CFrame RestInRig(const ecs::Store &store, ecs::Entity bone) {
		CFrame frame;
		for (Entity walk = bone; const Bone *joint = store.Get<Bone>(walk); walk = store.ParentOf(walk))
			frame = joint->Rest * frame;
		return frame;
	}

	core::CFrame PosedInRig(const ecs::Store &store, ecs::Entity bone) {
		CFrame frame;
		for (Entity walk = bone; const Bone *joint = store.Get<Bone>(walk); walk = store.ParentOf(walk))
			frame = joint->Rest * joint->Transform * frame;
		return frame;
	}

	ecs::Entity RagdollControllerOf(const ecs::Store &store, ecs::Entity humanoid) {
		Entity found;
		const auto look = [&](Entity child) {
			if (found == ecs::NULL_ENTITY && store.Has<RagdollController>(child) &&
				RagdollHumanoid(store, child) == humanoid)
				found = child;
		};
		store.EachChild(store.ParentOf(humanoid), look);
		store.EachChild(humanoid, look);
		return found;
	}

	size_t PoseRagdolls(ecs::Store &store) {
		std::vector<Entity> limp;
		std::vector<std::pair<Entity, CFrame>> held;
		store.Each<const RagdollBody>([&](Entity body, const RagdollBody &limb) {
			if (store.Has<Bone>(limb.Bone) && store.Has<Transform>(body))
				held.emplace_back(limb.Bone, RagdollBoneFrame(store, body));
		});
		for (const auto &[bone, frame] : held) {
			RagdollPose pose;
			if (const RagdollPose *before = store.Get<RagdollPose>(bone))
				pose = *before;
			else
				pose.Animated = pose.Written = store.Get<Bone>(bone)->Transform;
			pose.World = frame;
			store.Set(bone, pose);
			limp.push_back(bone);
		}

		std::vector<Entity> rigs;
		store.Each<const RagdollPose>([&](Entity bone, const RagdollPose &) {
			Entity rig = bone;
			while (store.Has<Bone>(rig))
				rig = store.ParentOf(rig);
			if (std::find(rigs.begin(), rigs.end(), rig) == rigs.end()) rigs.push_back(rig);
		});
		if (rigs.empty()) return 0;
		ENGINE_PROFILE_CAT("scene.ragdolls.pose", core::ProfileCategory::Bones);
		ENGINE_DELTA("scene.ragdolls.rigs.pose");
		const float step = std::max(store.Time().FrameDelta, 0.0f) / RAGDOLL_BLEND_SECONDS;
		size_t posed = 0;
		for (const Entity rig : rigs)
			posed += PoseRig(store, rig, limp, step);
		return posed;
	}

	void RegisterRagdollComponents() {
		Components::Register<RagdollController>("scene.RagdollController");
		Components::Register<RagdollLimb>("scene.RagdollLimb", WriteLimbs, ReadLimbs);
		Components::Register<RagdollBody>("scene.RagdollBody");
		Components::Register<RagdollPose>("scene.RagdollPose");
		Components::Document(RAGDOLL_COMPONENT_DOCS);
	}

	void RegisterRagdollClasses() {
		const ecs::ClassId instance = Classes::Find(Name("Instance"));
		const ecs::ClassId controller =
			Classes::Register("RagdollController", instance, std::array{Components::Of<RagdollController>()});
		Classes::Property<&RagdollController::Enabled>(controller, "Enabled");
		Classes::Property<&RagdollController::Active>(controller, "Active");
		Classes::Property<&RagdollController::AutoRecover>(controller, "AutoRecover");
		Classes::ClampedProperty<&RagdollController::MinimumTime, 0.0f, 3600.0f>(controller, "MinimumTime");
		Classes::ClampedProperty<&RagdollController::RestSpeed, 0.0f, 1000.0f>(controller, "RestSpeed");
		Classes::ClampedProperty<&RagdollController::Mass, 0.1f, 100000.0f>(controller, "Mass");
		Classes::Computed(controller, Told<&RagdollController::Limp>("Limp"));
		Classes::Computed(controller, Told<&RagdollController::Blocked>("Blocked"));
		Classes::Computed(controller, Told<&RagdollController::Revision>("Revision"));
		TagDeclaredProperties(controller, Name("Physics"));
		Classes::Document(controller, CONTROLLER_DOCS);

		const ecs::ClassId limb =
			Classes::Register("RagdollLimb", instance, std::array{Components::Of<RagdollLimb>()});
		Classes::Property<&RagdollLimb::Bone>(limb, "Bone");
		Classes::Property<&RagdollLimb::ParentBone>(limb, "ParentBone");
		Classes::Property<&RagdollLimb::Group>(limb, "Group");
		Classes::Computed(
			limb,
			deform_detail::EnumField<RagdollLimb, &RagdollLimb::Shape, part_detail::ShapeKindEnum>("Shape")
		);
		Classes::Property<&RagdollLimb::Size>(limb, "Size");
		Classes::Property<&RagdollLimb::Offset>(limb, "Offset");
		Classes::Property<&RagdollLimb::LowerAngles>(limb, "LowerAngles");
		Classes::Property<&RagdollLimb::UpperAngles>(limb, "UpperAngles");
		Classes::ClampedProperty<&RagdollLimb::MassShare, 0.001f, 1000.0f>(limb, "MassShare");
		TagDeclaredProperties(limb, Name("Physics"));
		Classes::Document(limb, LIMB_DOCS);
	}
}
