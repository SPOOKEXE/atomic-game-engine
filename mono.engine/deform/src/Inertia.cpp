// See `Inertia.hpp`.

#include "Inertia.hpp"

#include <engine/scene/deform/InertiaShaping.hpp>

#include <algorithm>
#include <cmath>

namespace engine::deform::detail {

	namespace {
		// Moves every particle, and where each moving anchor's target started
		// this step, by `move`: rigidly, so none of it is felt.
		template <typename Move> void Carry(ParticleSystem &system, const Move &move) {
			for (size_t i = 0; i < system.Count(); ++i) {
				system.Positions[i] = move(system.Positions[i]);
				system.Previous[i] = move(system.Previous[i]);
			}
			for (Anchor &anchor : system.Anchors)
				if (anchor.From) anchor.From = move(*anchor.From);
		}
	}

	InertiaOutcome ApplyInertia(
		ParticleSystem &system,
		const scene::DeformInertia &inertia,
		std::optional<CFrame> &last,
		const CFrame &now,
		float dt,
		std::span<Vector3> lastPlaces,
		Settings &settings
	) {
		settings.MaxSpeed = std::max(0.0f, inertia.ParticleSpeedLimit);
		system.Accelerations.clear();
		if (!last || !(dt > 0.0f)) {
			last = now;
			return InertiaOutcome::Felt;
		}
		const CFrame was = *last;
		last = now;
		const scene::InertiaMotion motion = scene::ShapeInertia(inertia, was, now, dt);
		if (motion.Teleported && inertia.TeleportMode != scene::DeformTeleportMode::None) {
			if (inertia.TeleportMode == scene::DeformTeleportMode::Reset) return InertiaOutcome::Reset;
			Carry(system, [&](const Vector3 &p) { return motion.Delta.PointToWorldSpace(p); });
			for (Vector3 &place : lastPlaces)
				place = motion.Delta.PointToWorldSpace(place);
			return InertiaOutcome::Kept;
		}
		if (scene::Carries(motion))
			Carry(system, [&](const Vector3 &p) { return scene::CarryPoint(motion, p, 0.0f, 1.0f); });
		// A frame turning at w carries the cloth round with it; the pull out
		// from the axis the cloth would feel, scaled.
		if (motion.CentrifugalScale > 0.0f && motion.CarriedSpin != 0.0f) {
			system.Accelerations.resize(system.Count());
			for (size_t i = 0; i < system.Count(); ++i)
				system.Accelerations[i] = scene::CentrifugalAt(motion, system.Positions[i], 1.0f);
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
