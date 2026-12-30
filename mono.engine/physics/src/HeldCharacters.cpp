#include "HeldCharacters.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/BodyMotion.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Query.hpp>
#include <engine/scene/Ownership.hpp>
#include <engine/scene/characters/CharacterHold.hpp>
#include <engine/scene/characters/CharacterState.hpp>
#include <engine/scene/characters/Ragdoll.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/vehicles/Seats.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace engine::physics {

	namespace {
		using core::CFrame;
		using core::Vector3;
		using ecs::Entity;

		// Where a place to stand is looked for, in metres from the start: rings of
		// eight, at heights of half a metre. Each ring is tried at every height in
		// turn, or out of a vehicle each height at every ring.
		constexpr std::array<float, 4> RINGS{0.0f, 1.5f, 2.75f, 4.0f};
		constexpr size_t RING_DIRECTIONS = 8;
		// The farthest out of a vehicle a place beside it is looked for, in metres.
		constexpr float FARTHEST_ASIDE = 12.0f;
		constexpr size_t HEIGHTS = 8;
		constexpr float HEIGHT_STEP = 0.5f;

		// Kept between the capsule and what it stands beside, in metres.
		constexpr float CLEARANCE = 0.02f;

		// How far above the ground a character is put down, in metres.
		constexpr float STANDING_GAP = 0.05f;

		float CapsuleHalfHeight(const scene::Collider &collider) {
			return collider.Extent.Y +
				   (collider.Shape == scene::ShapeKind::Capsule ? collider.Extent.X : 0.0f);
		}

		bool ById(Entity a, Entity b) {
			return a.Id < b.Id;
		}

		// `frame` upright, with its heading. One that points straight up or down
		// faces the way its top does.
		CFrame Upright(const CFrame &frame, const Vector3 &up) {
			Vector3 ahead = frame.LookVector();
			if (up != Vector3::YAxis) {
				Vector3 level = ahead - up * ahead.Dot(up);
				if (level.MagnitudeSquared() < 1e-4f)
					level = frame.UpVector() - up * frame.UpVector().Dot(up);
				return CFrame::FromMatrix(frame.Position, level.Unit().Cross(up), up);
			}
			if (ahead.X * ahead.X + ahead.Z * ahead.Z < 1e-4f) ahead = frame.UpVector();
			const float yaw = std::atan2(-ahead.X, -ahead.Z);
			return CFrame(frame.Position) * CFrame::FromAxisAngle({0.0f, 1.0f, 0.0f}, yaw);
		}

		// The velocity of the point `at` of the part `part`.
		Vector3 VelocityAt(const ecs::Store &store, Entity part, const Vector3 &at) {
			const auto *placed = store.Get<scene::Transform>(part);
			if (placed == nullptr) return Vector3::Zero;
			return LinearVelocity(store, part) +
				   AngularVelocity(store, part).Cross(at - placed->Frame.Position);
		}

		struct Held {
			Entity Root;
			scene::CharacterHold Hold;
		};

		std::vector<Held> HeldCharacters(ecs::Store &store) {
			std::vector<Held> held;
			store.Each<const scene::CharacterHold>([&](Entity root, const scene::CharacterHold &hold) {
				held.push_back({root, hold});
			});
			std::sort(held.begin(), held.end(), [](const Held &a, const Held &b) {
				return ById(a.Root, b.Root);
			});
			return held;
		}

		// Whether whoever took the character still has it.
		bool StillHeld(const ecs::Store &store, const scene::CharacterHold &hold) {
			if (hold.Kind == scene::HoldKind::Seat) {
				const scene::Seat *seat = store.Get<scene::Seat>(hold.By);
				return seat != nullptr && seat->Occupant == hold.Humanoid;
			}
			// Getting up from a platform stand is `StepPlatformStands`'s.
			if (hold.Kind == scene::HoldKind::Platform) return true;
			const auto *ragdoll = store.Get<scene::RagdollController>(hold.By);
			return ragdoll != nullptr && ragdoll->Limp &&
				   scene::RagdollHumanoid(store, hold.By) == hold.Humanoid;
		}
	}

	std::optional<CFrame>
	FindStandingFrame(const ecs::Store &store, Entity root, const StandingSearch &search) {
		const scene::Collider *collider = store.Get<scene::Collider>(root);
		if (collider == nullptr || !HasPhysicsWorld(store)) return std::nullopt;
		scene::Collider capsule = *collider;
		if (const auto *hold = store.Get<scene::CharacterHold>(root)) capsule.Mask = hold->Mask;
		if (capsule.Shape == scene::ShapeKind::Capsule) {
			capsule.Extent.X += CLEARANCE;
			capsule.Extent.Z += CLEARANCE;
		}

		PhysicsQueryParams standing;
		standing.Mask = capsule.Mask;
		standing.Triggers = QueryTriggers::Exclude;
		std::vector<Entity> ignored(search.Ignore.begin(), search.Ignore.end());
		ignored.push_back(root);
		std::sort(ignored.begin(), ignored.end(), ById);
		standing.Ignore = ignored;

		PhysicsQueryParams way = standing;
		std::vector<Entity> passed = ignored;
		passed.insert(passed.end(), search.Through.begin(), search.Through.end());
		std::sort(passed.begin(), passed.end(), ById);
		way.Ignore = passed;

		const CFrame start = Upright(search.From, search.Up);
		const auto fits = [&](const Vector3 &offset) -> std::optional<CFrame> {
			const CFrame at = start * CFrame(offset);
			std::array<Entity, 1> found{};
			if (OverlapShape(store, capsule, at, standing, found).Written != 0) return std::nullopt;
			const Vector3 gone = at.Position - start.Position;
			const float far = gone.Magnitude();
			if (far > 0.0f && Raycast(store, core::Ray{start.Position, gone * (1.0f / far)}, far, way))
				return std::nullopt;
			return at;
		};
		const auto around = [&](float radius, size_t level) -> std::optional<CFrame> {
			const float height = search.Lift + static_cast<float>(level) * HEIGHT_STEP;
			// The left first, then round both ways from there.
			for (size_t step = 0; step < (radius > 0.0f ? RING_DIRECTIONS : 1); step++) {
				const float turn =
					static_cast<float>(step % 2 == 0 ? step / 2 : RING_DIRECTIONS - step / 2 - 1);
				const float angle = turn * 2.0f * 3.14159265f / static_cast<float>(RING_DIRECTIONS);
				if (const auto at = fits({-radius * std::cos(angle), height, -radius * std::sin(angle)}))
					return at;
			}
			return std::nullopt;
		};
		const auto ring = [&](float radius) -> std::optional<CFrame> {
			for (size_t level = 0; level < HEIGHTS; level++)
				if (const auto at = around(radius, level)) return at;
			return std::nullopt;
		};
		if (!search.Aside) {
			for (const float radius : RINGS)
				if (const auto at = ring(radius)) return at;
			return std::nullopt;
		}

		// Out of a vehicle: beside it at the lowest height there is, the rings and
		// then one just clear of the widest part of it, before its roof.
		float reach = 0.0f;
		for (const Entity part : search.Through) {
			const auto *placed = store.Get<scene::Transform>(part);
			const auto *shape = store.Get<scene::Collider>(part);
			if (placed == nullptr || shape == nullptr) continue;
			const Vector3 apart = placed->Frame.Position - start.Position;
			reach = std::max(
				reach,
				(search.Up == Vector3::YAxis ? std::hypot(apart.X, apart.Z)
											 : (apart - search.Up * apart.Dot(search.Up)).Magnitude()) +
					std::hypot(shape->Extent.X, shape->Extent.Y, shape->Extent.Z)
			);
		}
		reach = std::min(reach + std::max(capsule.Extent.X, capsule.Extent.Z), FARTHEST_ASIDE);
		for (size_t level = 0; level < HEIGHTS; level++) {
			for (const float radius : RINGS)
				if (radius > 0.0f)
					if (const auto at = around(radius, level)) return at;
			if (reach > RINGS.back())
				if (const auto at = around(reach, level)) return at;
		}
		return ring(0.0f);
	}

	std::optional<CFrame> FindGetUpFrame(
		const ecs::Store &store,
		Entity root,
		const CFrame &from,
		const spatial::LayerMask &mask,
		std::span<const Entity> ignore,
		const Vector3 &up
	) {
		const scene::Collider *capsule = store.Get<scene::Collider>(root);
		if (capsule == nullptr || !HasPhysicsWorld(store)) return std::nullopt;
		StandingSearch search;
		search.Ignore = ignore;
		search.From = from;
		search.Up = up;
		PhysicsQueryParams ground;
		ground.Mask = mask;
		ground.Triggers = QueryTriggers::Exclude;
		ground.Ignore = ignore;
		const float height = CapsuleHalfHeight(*capsule) + STANDING_GAP;
		if (const auto hit = Raycast(store, core::Ray{from.Position, -up}, height, ground))
			search.Lift = height - hit->Distance;
		return FindStandingFrame(store, root, search);
	}

	size_t CarrySeated(ecs::Store &store) {
		if (store.AdoptOnly()) return 0;
		ENGINE_PROFILE_CAT("character.seats.carry", core::ProfileCategory::Physics);
		static const core::Name SEATED(scene::SEATED_STATE);
		size_t placed = 0;
		for (const Held &held : HeldCharacters(store)) {
			if (held.Hold.Kind != scene::HoldKind::Seat || !StillHeld(store, held.Hold)) continue;
			const Entity part = store.ParentOf(held.Hold.By);
			const CFrame at = scene::SeatedFrame(store, held.Hold.By);
			store.Set(held.Root, scene::Transform{at});
			store.Set(
				held.Root, scene::Motion{VelocityAt(store, part, at.Position), AngularVelocity(store, part)}
			);
			const auto *state = store.Get<scene::CharacterState>(held.Hold.Humanoid);
			scene::CommitCharacterState(
				store,
				held.Hold.Humanoid,
				SEATED,
				store.Time().Delta,
				state == nullptr ? 0 : state->RequestCount,
				0.0f
			);
			placed++;
		}
		return placed;
	}

	size_t ReleaseHeldCharacters(ecs::Store &store) {
		if (store.AdoptOnly()) return 0;
		size_t released = 0;
		for (const Held &held : HeldCharacters(store)) {
			if (StillHeld(store, held.Hold)) continue;
			const auto *placed = store.Get<scene::Transform>(held.Root);
			if (placed == nullptr) continue;
			const Entity part =
				store.Has<scene::Seat>(held.Hold.By) ? store.ParentOf(held.Hold.By) : ecs::NULL_ENTITY;
			std::vector<Entity> through = scene::ConstrainedAssembly(store, part);
			if (through.empty() && part != ecs::NULL_ENTITY) through.push_back(part);
			StandingSearch search;
			search.From = placed->Frame;
			search.Through = through;
			search.Aside = part != ecs::NULL_ENTITY;
			search.Up =
				scene::WeightOf(store, scene::WorldGravityOf(store), held.Root, placed->Frame.Position).Up;
			const auto at = FindStandingFrame(store, held.Root, search);
			if (!at) continue;
			released +=
				scene::ReleaseCharacter(store, held.Hold.Humanoid, *at, VelocityAt(store, part, at->Position))
					? 1
					: 0;
		}
		return released;
	}
}
