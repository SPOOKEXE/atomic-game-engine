#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/characters/CharacterState.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Intent.hpp>
#include <engine/scene/characters/LocalIntent.hpp>

#include <cmath>
#include <cstring>

namespace engine::scene {

	namespace {
		using core::CFrame;
		using core::Vector3;

		bool FiniteDirection(const Vector3 &value) {
			return std::isfinite(value.X) && std::isfinite(value.Y) && std::isfinite(value.Z);
		}

		// The resource, made on first write. Null where there is no local player
		// to write it for.
		LocalMoveIntent *LocalIntentOf(ecs::Store &store) {
			if (store.Resource<LocalPlayer>() == nullptr) return nullptr;
			if (!store.HasResource<LocalMoveIntent>()) store.SetResource(LocalMoveIntent{});
			return store.ResourceMutable<LocalMoveIntent>();
		}

		// The local active character's root, or null.
		ecs::Entity LocalActiveRoot(const ecs::Store &store) {
			const auto *local = store.Resource<LocalPlayer>();
			if (local == nullptr) return ecs::NULL_ENTITY;
			const auto *rig = store.Get<Character>(CharacterOf(store, local->Instance));
			return rig == nullptr ? ecs::NULL_ENTITY : rig->Root;
		}

		// The part of `vector` across `up`, unit length, or zero when it lies
		// along `up`.
		Vector3 Across(const Vector3 &vector, const Vector3 &up) {
			const Vector3 flat = vector - up * vector.Dot(up);
			return flat.Magnitude() > 1e-4f ? flat.Unit() : Vector3{};
		}
	}

	ecs::Entity LocalActiveHumanoid(const ecs::Store &store) {
		const auto *local = store.Resource<LocalPlayer>();
		if (local == nullptr) return ecs::NULL_ENTITY;
		const auto *rig = store.Get<Character>(CharacterOf(store, local->Instance));
		return rig == nullptr ? ecs::NULL_ENTITY : rig->Humanoid;
	}

	bool SetLocalMove(ecs::Store &store, const Vector3 &direction, bool relativeToCamera) {
		if (!FiniteDirection(direction)) return false;
		LocalMoveIntent *intent = LocalIntentOf(store);
		if (intent == nullptr) return false;
		Vector3 world = relativeToCamera ? CameraRelative(store, direction) : direction;
		const float length = world.Magnitude();
		if (length > 1.0f) world = world * (1.0f / length);
		intent->Direction = world;

		// Stamped with the crossing this direction was read against, which the
		// host uses to turn it if the body has crossed again since.
		PortalTransit went;
		intent->HasTransit = DrawnTransitOf(store, LocalActiveRoot(store), went);
		intent->TransitSerial = intent->HasTransit ? went.Serial : 0;
		intent->TransitFrame = intent->HasTransit ? went.Frame : CFrame{};
		return true;
	}

	bool DrawnTransitOf(const ecs::Store &store, ecs::Entity part, PortalTransit &out) {
		if (const auto *drawn = store.Resource<RenderPose>(); drawn != nullptr && drawn->Root == part &&
															  part != ecs::NULL_ENTITY &&
															  drawn->PredictedTransits != 0) {
			out = {drawn->TransitFrame, drawn->TransitScale, drawn->TransitSerial};
			return true;
		}
		const auto *went = store.Get<PortalTransit>(part);
		if (went == nullptr) return false;
		out = *went;
		return true;
	}

	bool SetLocalFacing(ecs::Store &store, const Vector3 &direction) {
		if (!FiniteDirection(direction)) return false;
		LocalMoveIntent *intent = LocalIntentOf(store);
		if (intent == nullptr) return false;
		const float length = direction.Magnitude();
		intent->Facing = length > 0.0f ? direction * (1.0f / length) : Vector3{};
		return true;
	}

	bool SetLocalJump(ecs::Store &store, bool held) {
		LocalMoveIntent *intent = LocalIntentOf(store);
		if (intent == nullptr) return false;
		intent->JumpHeld = held;
		intent->JumpPending = intent->JumpPending || held;
		return true;
	}

	bool LocalJumpWanted(const ecs::Store &store) {
		const auto *intent = store.Resource<LocalMoveIntent>();
		return intent != nullptr && (intent->JumpHeld || intent->JumpPending);
	}

	void ConsumeLocalJump(ecs::Store &store) {
		if (auto *intent = store.ResourceMutable<LocalMoveIntent>(); intent != nullptr && intent->JumpPending)
			intent->JumpPending = false;
	}

	namespace {
		// The intent to write an edit of `humanoid` into, starting over when the
		// last edits were another body's.
		LocalMoveIntent *EditsFor(ecs::Store &store, ecs::Entity humanoid) {
			if (humanoid == ecs::NULL_ENTITY || humanoid != LocalActiveHumanoid(store)) return nullptr;
			LocalMoveIntent *intent = LocalIntentOf(store);
			if (intent == nullptr) return nullptr;
			if (intent->EditedHumanoid != humanoid) {
				intent->EditsHipHeight = false;
				intent->EditsPlatformStand = false;
			}
			intent->EditedHumanoid = humanoid;
			intent->EditTick = 0;
			return intent;
		}
	}

	bool SetLocalHipHeight(ecs::Store &store, ecs::Entity humanoid, float height) {
		LocalMoveIntent *intent = EditsFor(store, humanoid);
		if (intent == nullptr) return false;
		intent->HipHeight = height;
		intent->EditsHipHeight = true;
		return true;
	}

	bool SetLocalPlatformStand(ecs::Store &store, ecs::Entity humanoid, bool standing) {
		LocalMoveIntent *intent = EditsFor(store, humanoid);
		if (intent == nullptr) return false;
		intent->PlatformStand = standing;
		intent->EditsPlatformStand = true;
		return true;
	}

	const LocalMoveIntent *LocalEditsOf(const ecs::Store &store, ecs::Entity humanoid) {
		const auto *intent = store.Resource<LocalMoveIntent>();
		if (intent == nullptr || humanoid == ecs::NULL_ENTITY || intent->EditedHumanoid != humanoid ||
			!(intent->EditsHipHeight || intent->EditsPlatformStand))
			return nullptr;
		return intent;
	}

	float HipHeightOf(const ecs::Store &store, ecs::Entity humanoid) {
		if (const auto *edits = LocalEditsOf(store, humanoid); edits != nullptr && edits->EditsHipHeight)
			return edits->HipHeight;
		const Humanoid *row = store.Get<Humanoid>(humanoid);
		return row != nullptr ? row->HipHeight : 0.0f;
	}

	bool PlatformStandOf(const ecs::Store &store, ecs::Entity humanoid) {
		if (const auto *edits = LocalEditsOf(store, humanoid); edits != nullptr && edits->EditsPlatformStand)
			return edits->PlatformStand;
		const Humanoid *row = store.Get<Humanoid>(humanoid);
		return row != nullptr && row->PlatformStand;
	}

	void NoteLocalEditsSent(ecs::Store &store, uint64_t tick) {
		const auto *intent = store.Resource<LocalMoveIntent>();
		if (intent == nullptr || intent->EditTick != 0 ||
			LocalEditsOf(store, intent->EditedHumanoid) == nullptr)
			return;
		store.ResourceMutable<LocalMoveIntent>()->EditTick = tick;
	}

	void SettleLocalEdits(ecs::Store &store, uint64_t oldestPending) {
		const auto *held = store.Resource<LocalMoveIntent>();
		if (held == nullptr || held->EditTick == 0 || (oldestPending != 0 && oldestPending <= held->EditTick))
			return;
		LocalMoveIntent *intent = store.ResourceMutable<LocalMoveIntent>();
		intent->EditsHipHeight = false;
		intent->EditsPlatformStand = false;
		intent->EditedHumanoid = ecs::NULL_ENTITY;
		intent->EditTick = 0;
	}

	Vector3 CameraRelative(const ecs::Store &store, const Vector3 &direction) {
		const auto *active = store.Resource<ActiveCamera>();
		const auto *placed = active == nullptr ? nullptr : store.Get<Transform>(active->Entity);
		if (placed == nullptr) return direction;

		const auto *root = store.Get<Transform>(LocalActiveRoot(store));
		const Vector3 up = root == nullptr ? Vector3::YAxis : root->Frame.UpVector();
		const CFrame &eye = placed->Frame;
		Vector3 forward = Across(eye.LookVector(), up);
		if (forward == Vector3{}) {
			// Looking straight along the up axis: the screen's top is forward
			// when looking down and backward when looking up.
			const float sign = eye.LookVector().Dot(up) < 0.0f ? 1.0f : -1.0f;
			forward = Across(eye.UpVector() * sign, up);
		}
		const Vector3 right = forward.Cross(up);
		// One that swims goes where the camera looks, down and up too.
		static const core::Name SWIMMING("Swimming");
		if (CharacterStateOf(store, LocalActiveHumanoid(store)) == SWIMMING) forward = eye.LookVector();
		return right * direction.X + up * direction.Y - forward * direction.Z;
	}

	bool ApplyLocalIntent(ecs::Store &store) {
		const auto *local = store.Resource<LocalPlayer>();
		const auto *intent = store.Resource<LocalMoveIntent>();
		if (local == nullptr || intent == nullptr) return false;
		const ecs::Entity humanoid = LocalActiveHumanoid(store);
		const uint32_t lease = PlayerDriverOf(store, humanoid, local->Instance);
		if (lease == 0) return false;
		const Vector3 direction = intent->Direction;
		const Vector3 facing = intent->Facing;
		const bool written = WriteIntent(store, humanoid, lease, direction, LocalJumpWanted(store), facing);
		if (written) ConsumeLocalJump(store);
		return written;
	}

	bool RenderFrameOf(const ecs::Store &store, ecs::Entity part, CFrame &frame) {
		const auto *row = store.Get<Transform>(part);
		if (row == nullptr) return false;
		if (const auto *drawn = store.Resource<RenderPose>();
			drawn != nullptr && drawn->Root != ecs::NULL_ENTITY) {
			if (part == drawn->Root) {
				frame = drawn->Frame;
				return true;
			}
			const auto *limb = store.Get<CharacterLimb>(part);
			const auto *root = store.Get<Transform>(drawn->Root);
			if (limb != nullptr && limb->Root == drawn->Root && root != nullptr) {
				frame = drawn->Frame * root->Frame.ToObjectSpace(row->Frame);
				return true;
			}
		}
		// A replica records no last tick. It draws the parts its own scripts made
		// where they are.
		const auto *previous = store.AdoptOnly() ? nullptr : store.Get<PreviousTransform>(part);
		// One that stands has its frame to the bit. A blend of two equal frames has another last digit
		// with every alpha, and all that hangs on the part would look moved in each picture.
		const bool stands =
			previous == nullptr || std::memcmp(&previous->Frame, &row->Frame, sizeof(CFrame)) == 0;
		frame = stands ? row->Frame : previous->Frame.NLerp(row->Frame, store.Time().Alpha);
		return true;
	}
}
