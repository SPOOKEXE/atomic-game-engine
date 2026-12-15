#include <engine/core/Bytes.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/BodyMotion.hpp>
#include <engine/physics/HeldCharacters.hpp>
#include <engine/physics/PairFilter.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Query.hpp>
#include <engine/physics/Ragdolls.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/Ownership.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/characters/CharacterHold.hpp>
#include <engine/scene/characters/CharacterState.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Ragdoll.hpp>
#include <engine/scene/characters/Skinning.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <optional>
#include <vector>

namespace engine::physics {

	namespace {
		using core::CFrame;
		using core::Vector3;
		using ecs::Entity;

		// What the flesh takes out of a limb's motion, per second. Without it a
		// body on its back rocks for a long time.
		constexpr float LIMB_LINEAR_DAMPING = 0.05f;
		constexpr float LIMB_ANGULAR_DAMPING = 1.5f;

		// Steps between two tries to get up where there was no room.
		constexpr uint64_t RETRY_TICKS = 15;

		// How far above the ground a character is put down, in metres.
		constexpr float STANDING_GAP = 0.05f;

		// The last pose `ReportLimbPose` took for a controller's character.
		struct ReportedPose {
			uint64_t Tick = 0;
			std::vector<LimbPose> Limbs;
		};

		constexpr ecs::ComponentDoc REPORTED_POSE_DOCS[] = {
			{"physics.ReportedPose",
			 "On a `RagdollController`: where the machine of the player whose character it is last had each "
			 "limb's bone in the rig, so the character goes limp from that pose and not from rest. Server "
			 "only, never saved and never sent.",
			 true},
		};

		// Transient: a snapshot restored later must not fall from an old pose.
		void WriteReportedPoses(core::ByteWriter &, const void *, size_t) {}
		void ReadReportedPoses(core::ByteReader &, void *destination, size_t count) {
			auto *poses = static_cast<ReportedPose *>(destination);
			for (size_t index = 0; index < count; index++)
				poses[index] = ReportedPose{};
		}

		bool OlderBody(Entity a, Entity b) {
			return a.Id < b.Id;
		}

		std::vector<Entity> Controllers(ecs::Store &store) {
			std::vector<Entity> found;
			store.Each<const scene::RagdollController>([&](Entity controller,
														   const scene::RagdollController &row) {
				if (row.Limp || (row.Active && row.Enabled)) found.push_back(controller);
			});
			std::sort(found.begin(), found.end(), OlderBody);
			return found;
		}

		float CapsuleHalfHeight(const scene::Collider &collider) {
			return collider.Extent.Y +
				   (collider.Shape == scene::ShapeKind::Capsule ? collider.Extent.X : 0.0f);
		}

		// How far `turn` goes about each axis, as the solver measures it.
		Vector3 Twists(const CFrame &turn) {
			glm::quat by = turn.Rotation();
			if (by.w < 0.0f) by = -by;
			return {
				2.0f * std::atan2(by.x, by.w), 2.0f * std::atan2(by.y, by.w), 2.0f * std::atan2(by.z, by.w)
			};
		}

		// Holds `child` to `parent` at its bone's joint. The bone turns about the
		// axes it has at rest, and starts where it is: a joint already past its stop
		// keeps the stop there instead of springing back.
		void JoinLimb(
			ecs::Store &store,
			const scene::RagdollLimbUse &limb,
			const scene::RagdollLimbUse &hung,
			Entity child,
			Entity parent
		) {
			const auto attach = [&](Entity part, const CFrame &frame) {
				const Entity attachment = store.CreateInstance(scene::AttachmentClass(), "Joint");
				store.SetParent(attachment, part);
				store.Set(attachment, scene::Attachment{frame, {}});
				return attachment;
			};
			const CFrame held = limb.Limb.Offset.Inverse();
			const CFrame body = store.Get<scene::Transform>(parent)->Frame;
			const CFrame bone = store.Get<scene::Transform>(child)->Frame * held;
			const CFrame rest =
				scene::RestInRig(store, hung.Bone).Inverse() * scene::RestInRig(store, limb.Bone);
			CFrame socket = hung.Limb.Offset.Inverse() * rest;
			socket.Position = (body.Inverse() * bone).Position;

			const Entity joint =
				store.CreateInstance(ecs::Classes::Find(core::Name("BallSocketConstraint")), "Joint");
			store.SetParent(joint, child);
			scene::Constraint row = *store.Get<scene::Constraint>(joint);
			row.Attachment0 = attach(parent, socket);
			row.Attachment1 = attach(child, held);
			row.DisableCollisions = true;
			const Vector3 now = Twists((body * socket).Inverse() * bone);
			const float turned[3] = {now.X, now.Y, now.Z};
			const Vector3 &low = limb.Limb.LowerAngles, &high = limb.Limb.UpperAngles;
			const float lower[3] = {low.X, low.Y, low.Z}, upper[3] = {high.X, high.Y, high.Z};
			constexpr float RADIANS = std::numbers::pi_v<float> / 180.0f;
			for (size_t axis = 0; axis < scene::CONSTRAINT_AXES; axis++) {
				if (lower[axis] >= upper[axis]) {
					row.Angular[axis] = scene::ConstraintMotion::Locked;
				} else if (lower[axis] <= -180.0f && upper[axis] >= 180.0f) {
					row.Angular[axis] = scene::ConstraintMotion::Free;
				} else {
					row.Angular[axis] = scene::ConstraintMotion::Limited;
					row.AngularLower[axis] = std::min(lower[axis] * RADIANS, turned[axis]);
					row.AngularUpper[axis] = std::max(upper[axis] * RADIANS, turned[axis]);
				}
			}
			store.Set(joint, row);
		}

		// Where each limb's bone is for a fall that starts now: as the player's
		// machine last had it when that is recent, and as the rig is here if not.
		std::vector<CFrame>
		LimbBones(ecs::Store &store, Entity controller, const std::vector<scene::RagdollLimbUse> &limbs) {
			std::vector<CFrame> bones;
			for (const scene::RagdollLimbUse &limb : limbs)
				bones.push_back(scene::ResolveBone(store, limb.Bone));
			const ReportedPose *report = store.Get<ReportedPose>(controller);
			const uint64_t now = store.Time().Tick;
			if (report == nullptr || report->Limbs.size() != limbs.size() || report->Tick > now ||
				static_cast<float>(now - report->Tick) * store.Time().Delta > REPORTED_POSE_SECONDS)
				return bones;
			const CFrame rig = bones[0] * scene::PosedInRig(store, limbs[0].Bone).Inverse();
			for (size_t at = 0; at < limbs.size(); at++) {
				const auto found =
					std::find_if(report->Limbs.begin(), report->Limbs.end(), [&](const LimbPose &pose) {
						return pose.Bone == limbs[at].Bone;
					});
				if (found == report->Limbs.end()) return bones;
				bones[at] = rig * found->InRig;
			}
			return bones;
		}

		// The bodies and joints of `limbs`, at `bones` and moving as the root did.
		// Nothing when the world would not make one.
		std::vector<Entity> MakeLimbs(
			ecs::Store &store,
			Entity controller,
			const std::vector<scene::RagdollLimbUse> &limbs,
			const std::vector<CFrame> &bones,
			const scene::CharacterHold &hold,
			const CFrame &root,
			const Vector3 &velocity,
			const Vector3 &spin
		) {
			const float mass = store.Get<scene::RagdollController>(controller)->Mass;
			float shares = 0.0f;
			for (const scene::RagdollLimbUse &limb : limbs)
				shares += limb.Limb.MassShare;
			std::vector<Entity> bodies;
			for (size_t at = 0; at < limbs.size(); at++) {
				const scene::RagdollLimb &limb = limbs[at].Limb;
				scene::PartDesc desc;
				desc.Frame = bones[at] * limb.Offset;
				desc.Size = limb.Size;
				desc.Shape = limb.Shape;
				desc.Simulated = true;
				const Entity body = scene::MakePart(store, desc);
				if (body == ecs::NULL_ENTITY) {
					for (const Entity made : bodies)
						store.DestroyInstance(made);
					return {};
				}
				(void)store.SetInstanceName(body, limb.Bone.Text());
				// No copy of the character has its limbs, and no client
				// needs the joints between them.
				store.Set(body, ecs::NotArchivable{});
				store.Set(body, ecs::WithholdDescendants{});
				store.Set(
					body,
					scene::RagdollBody{controller, limbs[at].Bone, limb.Offset, static_cast<uint32_t>(at)}
				);
				store.GetMutable<scene::Visual>(body)->Transparency = 1.0f;
				scene::RigidBody *weight = store.GetMutable<scene::RigidBody>(body);
				weight->Mass = std::max(mass, 0.1f) * limb.MassShare / shares;
				weight->LinearDamping = LIMB_LINEAR_DAMPING;
				weight->AngularDamping = LIMB_ANGULAR_DAMPING;
				scene::Collider *collider = store.GetMutable<scene::Collider>(body);
				collider->Layer = hold.Layer;
				collider->Mask = hold.Mask;
				store.Set(
					body, scene::Motion{velocity + spin.Cross(desc.Frame.Position - root.Position), spin}
				);
				store.SetParent(body, controller);
				bodies.push_back(body);
			}
			for (size_t at = 1; at < limbs.size(); at++)
				JoinLimb(store, limbs[at], limbs[limbs[at].Parent], bodies[at], bodies[limbs[at].Parent]);
			for (size_t first = 0; first < limbs.size(); first++)
				for (size_t second = first + 1; second < limbs.size(); second++)
					if (limbs[first].Limb.Group.IsValid() &&
						limbs[first].Limb.Group == limbs[second].Limb.Group)
						(void)SetPairExcluded(store, bodies[first], bodies[second], true);
			return bodies;
		}

		bool GoLimp(ecs::Store &store, Entity controller, Entity humanoid) {
			const std::vector<scene::RagdollLimbUse> limbs = scene::RagdollLimbs(store, controller);
			const Entity root = scene::RootOfHumanoid(store, humanoid);
			const scene::Transform *placed = store.Get<scene::Transform>(root);
			if (limbs.empty() || placed == nullptr) return false;
			const CFrame at = placed->Frame;
			const Vector3 velocity = LinearVelocity(store, root), spin = AngularVelocity(store, root);
			const Entity seat = scene::HoldOf(store, humanoid) == nullptr
									? ecs::NULL_ENTITY
									: scene::HoldOf(store, humanoid)->By;
			if (!scene::HoldCharacter(store, humanoid, scene::HoldKind::Ragdoll, controller)) return false;
			const std::vector<CFrame> bones = LimbBones(store, controller, limbs);
			store.Remove<ReportedPose>(controller);
			const std::vector<Entity> bodies = MakeLimbs(
				store, controller, limbs, bones, *store.Get<scene::CharacterHold>(root), at, velocity, spin
			);
			if (bodies.empty()) return false;
			// Out of a seat it starts inside the car, which must not squeeze it out.
			for (const Entity part : scene::ConstrainedAssembly(store, store.ParentOf(seat)))
				for (const Entity body : bodies)
					(void)SetPairExcluded(store, body, part, true);
			return true;
		}

		// The speed of everything together, weighed by mass.
		Vector3 WholeVelocity(const ecs::Store &store, const std::vector<Entity> &bodies) {
			Vector3 momentum;
			float mass = 0.0f;
			for (const Entity body : bodies) {
				const scene::RigidBody *weight = store.Get<scene::RigidBody>(body);
				if (weight == nullptr) continue;
				momentum = momentum + LinearVelocity(store, body) * weight->Mass;
				mass += weight->Mass;
			}
			return mass > 0.0f ? momentum * (1.0f / mass) : Vector3{};
		}

		// Where the root goes for its first body, with its bone at rest.
		CFrame RootOf(const ecs::Store &store, Entity body) {
			return scene::RagdollBoneFrame(store, body) *
				   scene::RestInRig(store, store.Get<scene::RagdollBody>(body)->Bone).Inverse();
		}

		// Stands the character up over its first body, or leaves everything as it is.
		bool GetUp(ecs::Store &store, Entity humanoid, const std::vector<Entity> &bodies) {
			const Entity root = scene::RootOfHumanoid(store, humanoid);
			const scene::Collider *capsule = store.Get<scene::Collider>(root);
			const scene::CharacterHold *hold = store.Get<scene::CharacterHold>(root);
			if (capsule == nullptr || hold == nullptr || !store.HasResource<PhysicsWorld>()) return false;
			std::vector<Entity> ignored = bodies;
			ignored.push_back(root);
			std::sort(ignored.begin(), ignored.end(), OlderBody);

			StandingSearch search;
			search.Ignore = ignored;
			search.From = RootOf(store, bodies.front());
			search.From.Position = store.Get<scene::Transform>(bodies.front())->Frame.Position;
			PhysicsQueryParams ground;
			ground.Mask = hold->Mask;
			ground.Triggers = QueryTriggers::Exclude;
			ground.Ignore = ignored;
			const float height = CapsuleHalfHeight(*capsule) + STANDING_GAP;
			if (const auto hit =
					Raycast(store, core::Ray{search.From.Position, {0.0f, -1.0f, 0.0f}}, height, ground))
				search.Lift = height - hit->Distance;
			const std::optional<CFrame> at = FindStandingFrame(store, root, search);
			if (!at) return false;
			const Vector3 velocity = WholeVelocity(store, bodies);
			for (const Entity body : bodies)
				store.DestroyInstance(body);
			return scene::ReleaseCharacter(store, humanoid, *at, velocity);
		}

		void ChangeController(ecs::Store &store, Entity controller, bool limp, bool active) {
			scene::RagdollController *row = store.GetMutable<scene::RagdollController>(controller);
			row->Limp = limp;
			row->Active = active;
			row->Blocked = false;
			row->Revision++;
		}
	}

	bool ReportLimbPose(ecs::Store &store, ecs::Entity humanoid, std::span<const LimbPose> pose) {
		const Entity controller = scene::RagdollControllerOf(store, humanoid);
		const scene::RagdollController *row = store.Get<scene::RagdollController>(controller);
		if (row == nullptr || !row->Enabled || row->Limp || pose.size() > scene::MAXIMUM_RAGDOLL_LIMBS)
			return false;
		const std::vector<scene::RagdollLimbUse> limbs = scene::RagdollLimbs(store, controller);
		if (limbs.empty() || pose.size() != limbs.size()) return false;
		float reach = 0.0f;
		for (const scene::RagdollLimbUse &limb : limbs)
			reach = std::max(
				reach,
				scene::RestInRig(store, limb.Bone).Position.Magnitude() + limb.Limb.Size.Magnitude() * 0.5f
			);
		ReportedPose kept;
		kept.Tick = store.Time().Tick;
		for (const scene::RagdollLimbUse &limb : limbs) {
			const auto match = [&](const LimbPose &one) { return one.Bone == limb.Bone; };
			const auto found = std::find_if(pose.begin(), pose.end(), match);
			if (found == pose.end() || std::find_if(found + 1, pose.end(), match) != pose.end()) return false;
			const CFrame &at = found->InRig;
			const glm::quat turn = at.Rotation();
			const float length = glm::length(turn);
			if (!std::isfinite(at.Position.X) || !std::isfinite(at.Position.Y) ||
				!std::isfinite(at.Position.Z) || !std::isfinite(length) || std::abs(length - 1.0f) > 0.01f ||
				at.Position.Magnitude() > reach + REPORTED_POSE_SLACK)
				return false;
			kept.Limbs.push_back({limb.Bone, CFrame(at.Position, turn / length)});
		}
		store.Set(controller, std::move(kept));
		return true;
	}

	void RegisterReportedPoses() {
		ecs::Components::Document(REPORTED_POSE_DOCS);
		ecs::Components::Register<ReportedPose>(
			"physics.ReportedPose", WriteReportedPoses, ReadReportedPoses
		);
	}

	size_t StepRagdolls(ecs::Store &store) {
		if (store.AdoptOnly()) return 0;
		const std::vector<Entity> controllers = Controllers(store);
		if (controllers.empty()) return 0;
		ENGINE_PROFILE_CAT("character.ragdolls", core::ProfileCategory::Physics);
		size_t limp = 0, changed = 0;
		for (const Entity controller : controllers)
			limp += store.Get<scene::RagdollController>(controller)->Limp ? 1 : 0;
		for (const Entity controller : controllers) {
			const scene::RagdollController row = *store.Get<scene::RagdollController>(controller);
			const Entity humanoid = scene::RagdollHumanoid(store, controller);
			const bool wanted = row.Enabled && row.Active;
			if (!row.Limp) {
				if (limp >= MAXIMUM_RAGDOLLS || !GoLimp(store, controller, humanoid)) continue;
				ChangeController(store, controller, true, true);
				limp++, changed++;
				continue;
			}
			const scene::CharacterHold *hold = scene::HoldOf(store, humanoid);
			const std::vector<Entity> bodies = scene::RagdollBodies(store, controller);
			const bool holds = hold != nullptr && hold->By == controller;
			if (!holds || bodies.empty() || store.Get<scene::RagdollBody>(bodies.front())->Index != 0) {
				// It belongs to another character now, or lost the body it goes with.
				// `ReleaseHeldCharacters` stands up whoever it still holds.
				for (const Entity body : bodies)
					store.DestroyInstance(body);
				ChangeController(store, controller, false, row.Active && !holds);
				limp--, changed++;
				continue;
			}
			const scene::Humanoid &steering = *store.Get<scene::Humanoid>(humanoid);
			if (wanted || scene::IsDead(steering)) {
				if (row.Blocked) store.GetMutable<scene::RagdollController>(controller)->Blocked = false;
				continue;
			}
			if (row.Blocked && (store.Time().Tick + controller.Id) % RETRY_TICKS != 0) continue;
			if (GetUp(store, humanoid, bodies)) {
				ChangeController(store, controller, false, false);
				limp--, changed++;
			} else if (!row.Blocked) {
				store.GetMutable<scene::RagdollController>(controller)->Blocked = true;
			}
		}
		return changed;
	}

	size_t CarryRagdolls(ecs::Store &store) {
		if (store.AdoptOnly()) return 0;
		const std::vector<Entity> controllers = Controllers(store);
		if (controllers.empty()) return 0;
		ENGINE_PROFILE_CAT("character.ragdolls.carry", core::ProfileCategory::Physics);
		static const core::Name LIMP(scene::RAGDOLL_STATE);
		size_t carried = 0;
		for (const Entity controller : controllers) {
			const scene::RagdollController row = *store.Get<scene::RagdollController>(controller);
			const Entity humanoid = scene::RagdollHumanoid(store, controller);
			const scene::CharacterHold *hold = scene::HoldOf(store, humanoid);
			const std::vector<Entity> bodies = scene::RagdollBodies(store, controller);
			if (!row.Limp || hold == nullptr || hold->By != controller || bodies.empty()) continue;
			const Entity root = scene::RootOfHumanoid(store, humanoid);
			const CFrame at = RootOf(store, bodies.front());
			const CFrame before = store.Get<scene::Transform>(root)->Frame;
			// A body at rest leaves its root's row alone, so nothing is sent for it.
			if (!(at.Position == before.Position) || at.Rotation() != before.Rotation())
				store.Set(root, scene::Transform{at});
			const Vector3 spin = AngularVelocity(store, bodies.front());
			const Vector3 velocity =
				LinearVelocity(store, bodies.front()) +
				spin.Cross(at.Position - store.Get<scene::Transform>(bodies.front())->Frame.Position);
			if (!(velocity == LinearVelocity(store, root)) || !(spin == AngularVelocity(store, root)))
				store.Set(root, scene::Motion{velocity, spin});

			const auto *state = store.Get<scene::CharacterState>(humanoid);
			scene::CommitCharacterState(
				store, humanoid, LIMP, store.Time().Delta, state == nullptr ? 0 : state->RequestCount, 0.0f
			);
			carried++;
			if (!row.Active || !row.AutoRecover || scene::IsDead(*store.Get<scene::Humanoid>(humanoid)))
				continue;
			const float down = store.Get<scene::CharacterState>(humanoid)->Elapsed;
			if (down >= row.MinimumTime && WholeVelocity(store, bodies).Magnitude() <= row.RestSpeed)
				store.GetMutable<scene::RagdollController>(controller)->Active = false;
		}
		return carried;
	}
}
