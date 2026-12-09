// See `Inertia.hpp`.

#include "Inertia.hpp"

#include <algorithm>
#include <cmath>

namespace engine::deform::detail {

	namespace {
		float Length(const Vector3 &v) {
			return std::sqrt(v.MagnitudeSquared());
		}

		// Moves every particle, and where each moving anchor's target started
		// this step, rigidly: none of it is felt.
		void Carry(ParticleSystem &system, const CFrame &move, std::span<const uint32_t> only) {
			auto carry = [&](size_t i) {
				system.Positions[i] = move.PointToWorldSpace(system.Positions[i]);
				system.Previous[i] = move.PointToWorldSpace(system.Previous[i]);
			};
			if (only.empty()) {
				for (size_t i = 0; i < system.Count(); ++i)
					carry(i);
			} else {
				for (const uint32_t i : only)
					if (i < system.Count()) carry(i);
			}
			for (Anchor &anchor : system.Anchors)
				if (anchor.From &&
					(only.empty() || std::binary_search(only.begin(), only.end(), anchor.Particle)))
					anchor.From = move.PointToWorldSpace(*anchor.From);
		}
	}

	InertiaOutcome ApplyInertia(
		ParticleSystem &system,
		const scene::DeformInertia &inertia,
		std::optional<CFrame> &last,
		const CFrame &now,
		float dt,
		std::span<Vector3> lastPlaces,
		Settings &settings,
		std::span<const uint32_t> only
	) {
		settings.MaxSpeed = std::max(0.0f, inertia.ParticleSpeedLimit);
		if (only.empty()) system.Accelerations.clear();
		if (!last || !(dt > 0.0f)) {
			last = now;
			return InertiaOutcome::Felt;
		}
		const CFrame was = *last;
		last = now;
		const CFrame move = now * was.Inverse();
		const float moved = Length(now.Position - was.Position);
		Vector3 axis;
		float angle = 0.0f;
		move.ToAxisAngle(axis, angle);
		angle = std::abs(angle);
		const float degrees = angle * 180.0f / 3.14159265f;

		const bool jumped = (inertia.TeleportDistance > 0.0f && moved > inertia.TeleportDistance) ||
							(inertia.TeleportRotation > 0.0f && degrees > inertia.TeleportRotation);
		if (jumped && inertia.TeleportMode != scene::DeformTeleportMode::None) {
			if (inertia.TeleportMode == scene::DeformTeleportMode::Reset) return InertiaOutcome::Reset;
			Carry(system, move, only);
			for (Vector3 &place : lastPlaces)
				place = move.PointToWorldSpace(place);
			return InertiaOutcome::Kept;
		}

		// The share of the move carried rigidly, for translation and rotation.
		auto carried = [&](float speed, float limit) {
			const float excess = limit > 0.0f && speed > limit ? 1.0f - limit / speed : 0.0f;
			return excess + (1.0f - excess) * (1.0f - std::clamp(inertia.WorldInertia, 0.0f, 1.0f));
		};
		const float shareT = carried(moved / dt, inertia.WorldSpeedLimit);
		const float shareR = carried(degrees / dt, inertia.WorldRotationLimit);
		if (shareT > 0.0f || shareR > 0.0f) {
			const CFrame partway(
				was.Position + (now.Position - was.Position) * shareT, Between(was, now, shareR).Rotation()
			);
			Carry(system, partway * was.Inverse(), only);
		}

		// A frame turning at w carries the cloth round with it; the pull out
		// from the axis the cloth would feel, scaled.
		if (inertia.CentrifugalScale > 0.0f && shareR > 0.0f && angle > 1e-6f) {
			const Vector3 spin = axis.Unit() * (angle * shareR / dt);
			const float rate = spin.MagnitudeSquared();
			const Vector3 unit = axis.Unit();
			system.Accelerations.resize(system.Count());
			auto pull = [&](size_t i) {
				const Vector3 r = system.Positions[i] - now.Position;
				const Vector3 out = r - unit * r.Dot(unit);
				system.Accelerations[i] = out * (inertia.CentrifugalScale * rate);
			};
			if (only.empty()) {
				for (size_t i = 0; i < system.Count(); ++i)
					pull(i);
			} else {
				for (const uint32_t i : only)
					if (i < system.Count()) pull(i);
			}
		}
		return InertiaOutcome::Felt;
	}

	void ApplyLocalInertia(
		ParticleSystem &system,
		float localInertia,
		const CFrame &lastFrame,
		const CFrame &now,
		std::span<const uint32_t> particles,
		std::span<const Vector3> lastPlaces,
		std::span<const Vector3> places
	) {
		const float share = 1.0f - std::clamp(localInertia, 0.0f, 1.0f);
		if (share <= 0.0f) return;
		const CFrame move = now * lastFrame.Inverse();
		for (size_t k = 0; k < particles.size() && k < lastPlaces.size() && k < places.size(); ++k) {
			const uint32_t p = particles[k];
			if (p >= system.Count() || system.InverseMasses[p] == 0.0f) continue;
			const Vector3 local = places[k] - move.PointToWorldSpace(lastPlaces[k]);
			system.Positions[p] = system.Positions[p] + local * share;
			system.Previous[p] = system.Previous[p] + local * share;
		}
	}
}
