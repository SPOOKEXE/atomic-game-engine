// See `StepEnergy.hpp`.

#include "StepEnergy.hpp"

#include "Descent.hpp"

#include <algorithm>
#include <cmath>

namespace engine::deform::detail {

	namespace {
		double Squared(const Vector3 &v) {
			return double(v.X) * double(v.X) + double(v.Y) * double(v.Y) + double(v.Z) * double(v.Z);
		}

		// How far link `link` is past its rest, in double.
		double Stretch(const ParticleSystem &system, const Link &link) {
			return std::sqrt(Squared(system.Positions[link.B] - system.Positions[link.A])) -
				   double(link.Rest);
		}
	}

	std::vector<uint8_t> PinnedBy(const ParticleSystem &system) {
		std::vector<uint8_t> pinned(system.Count(), 0);
		for (const Anchor &anchor : system.Anchors)
			if (anchor.Particle < pinned.size() && anchor.Strength >= 1.0f) pinned[anchor.Particle] = 1;
		return pinned;
	}

	double KineticEnergy(const ParticleSystem &system, std::span<const uint8_t> pinned, float h) {
		const double perSquared = 0.5 / (double(h) * double(h));
		double kinetic = 0.0;
		for (size_t i = 0; i < system.Count(); ++i)
			if (Free(system, pinned, i))
				kinetic += perSquared * Squared(system.Positions[i] - system.Previous[i]) /
						   double(system.InverseMasses[i]);
		return kinetic;
	}

	EnergySums MeasureEnergy(
		const ParticleSystem &system, const Settings &settings, std::span<const uint8_t> pinned, float h
	) {
		EnergySums sums;
		const double inverseH = 1.0 / double(h);
		for (size_t i = 0; i < system.Count(); ++i) {
			if (!Free(system, pinned, i)) continue;
			const double mass = 1.0 / double(system.InverseMasses[i]);
			const Vector3 moved = system.Positions[i] - system.Previous[i];
			const Vector3 &at = system.Positions[i];
			sums.Kinetic += 0.5 * mass * Squared(moved) * inverseH * inverseH;
			sums.Potential -= mass * (double(settings.Gravity.X) * double(at.X) +
									  double(settings.Gravity.Y) * double(at.Y) +
									  double(settings.Gravity.Z) * double(at.Z));
			sums.Momentum[0] += mass * double(moved.X) * inverseH;
			sums.Momentum[1] += mass * double(moved.Y) * inverseH;
			sums.Momentum[2] += mass * double(moved.Z) * inverseH;
		}
		// A link between two boundary particles holds what it holds for good,
		// and is not the solver's error.
		auto hard = [&](const Link &link, double error) {
			if (Free(system, pinned, link.A) || Free(system, pinned, link.B))
				sums.HardError = std::max(sums.HardError, std::abs(error));
		};
		// A link stiffer than VBD holds softly stores only the solve's leftover
		// error, which swings by more than the motion it would judge (U11):
		// it is hard here under either solver.
		const float h2 = h * h;
		auto soft = [&](const Link &link) {
			return link.Compliance > 0.0f &&
				   !HeldHard(link.Compliance, system.InverseMasses[link.A], system.InverseMasses[link.B], h2);
		};
		for (const Link &link : system.Links) {
			if (link.Torn) continue;
			const double stretch = Stretch(system, link);
			if (soft(link))
				sums.Elastic[size_t(link.Kind)] += stretch * stretch / (2.0 * double(link.Compliance));
			else
				hard(link, stretch);
		}
		// Lab (S20): a cap past its knee stores its own spring's energy.
		for (size_t l = 0; l < system.LinkCaps.size(); ++l) {
			const ParticleSystem::LinkCap &cap = system.LinkCaps[l];
			const Link &link = system.Links[l];
			if (!(cap.Knee > 0.0f) || link.Torn) continue;
			const double past =
				std::sqrt(Squared(system.Positions[link.B] - system.Positions[link.A])) - double(cap.Knee);
			if (past > 0.0) sums.Elastic[size_t(link.Kind)] += past * past / (2.0 * double(cap.Compliance));
		}
		// A tether only pulls when longer than its rest.
		for (const Link &tether : system.Tethers) {
			if (tether.Torn) continue;
			const double stretch = std::max(Stretch(system, tether), 0.0);
			if (soft(tether))
				sums.Elastic[size_t(LinkKind::Tether)] +=
					stretch * stretch / (2.0 * double(tether.Compliance));
			else
				hard(tether, stretch);
		}
		return sums;
	}

	void CountPrediction(
		StepEnergy &energy,
		const ParticleSystem &system,
		const Settings &settings,
		std::span<const uint8_t> pinned,
		float h
	) {
		// As `ParticleSystem::Substep` and `SubstepDescent` predict.
		const float keep = std::pow(std::clamp(settings.Damping, 0.0f, 1.0f), h);
		const float drag = 1.0f - std::exp(-std::max(0.0f, settings.WindDrag) * h);
		// Closed: each term below is exactly 0.
		if (keep == 1.0f && drag == 0.0f && !(settings.MaxSpeed > 0.0f)) return;
		const double perSquared = 0.5 / (double(h) * double(h));
		if (!(settings.MaxSpeed > 0.0f)) {
			// Kept is k d and dragged (1 - a) k d + a W h, so each term is a
			// sum of m |d|^2, m d and m over the free particles.
			double squares = 0.0, mass = 0.0;
			std::array<double, 3> moving{};
			for (size_t i = 0; i < system.Count(); ++i) {
				if (!Free(system, pinned, i)) continue;
				const double m = 1.0 / double(system.InverseMasses[i]);
				const Vector3 moved = system.Positions[i] - system.Previous[i];
				squares += m * Squared(moved);
				moving[0] += m * double(moved.X);
				moving[1] += m * double(moved.Y);
				moving[2] += m * double(moved.Z);
				mass += m;
			}
			const double k = keep, a = drag, wx = double(settings.Wind.X) * double(h),
						 wy = double(settings.Wind.Y) * double(h), wz = double(settings.Wind.Z) * double(h);
			const double windward = moving[0] * wx + moving[1] * wy + moving[2] * wz;
			energy.Damping += perSquared * (1.0 - k * k) * squares;
			energy.Air += perSquared *
						  (((1.0 - a) * (1.0 - a) - 1.0) * k * k * squares +
						   2.0 * (1.0 - a) * a * k * windward + a * a * (wx * wx + wy * wy + wz * wz) * mass);
			return;
		}
		for (size_t i = 0; i < system.Count(); ++i) {
			if (!Free(system, pinned, i)) continue;
			const Vector3 moved = system.Positions[i] - system.Previous[i];
			const Vector3 kept = moved * keep;
			const Vector3 dragged = kept + (settings.Wind * h - kept) * drag;
			Vector3 limited = dragged;
			if (settings.MaxSpeed > 0.0f) {
				const float most = settings.MaxSpeed * h, length = std::sqrt(dragged.MagnitudeSquared());
				if (length > most) limited = dragged * (most / length);
			}
			const double weight = perSquared / double(system.InverseMasses[i]);
			energy.Damping += weight * (Squared(moved) - Squared(kept));
			energy.Air += weight * (Squared(dragged) - Squared(kept));
			energy.MaxSpeed += weight * (Squared(dragged) - Squared(limited));
		}
	}

	EnergyInputs UncountedInputs(const ParticleSystem &system, std::span<const Collider> colliders) {
		EnergyInputs inputs;
		for (const Anchor &anchor : system.Anchors)
			if ((anchor.Strength > 0.0f && anchor.Strength < 1.0f) ||
				(anchor.From && !(*anchor.From == anchor.Target)))
				inputs.AnchorWork = true;
		for (const Collider &collider : colliders)
			if (collider.Mass <= 0.0f && collider.From &&
				!(collider.From->Position == collider.Frame.Position &&
				  collider.From->Rotation() == collider.Frame.Rotation()))
				inputs.MovingShape = true;
		inputs.Inertia = !system.Accelerations.empty();
		inputs.ShapeKeeping =
			!system.Volumes.empty() || !system.VolumeGroups.empty() || !system.Clusters.empty();
		return inputs;
	}
}
