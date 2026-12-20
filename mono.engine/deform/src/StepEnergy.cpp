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

		// 1 / (2 Compliance) for a link the meter counts soft at a substep
		// whose square is `h2`, 0 for one it counts hard. A link stiffer than
		// VBD holds softly stores only the solve's leftover error, which
		// swings by more than the motion it would judge (U11): it is hard here
		// under either solver.
		double Softness(const ParticleSystem &system, const Link &link, float h2) {
			const bool soft =
				link.Compliance > 0.0f &&
				!HeldHard(link.Compliance, system.InverseMasses[link.A], system.InverseMasses[link.B], h2);
			return soft ? 1.0 / (2.0 * double(link.Compliance)) : 0.0;
		}

		// Each particle's 1 / InverseMasses, 0 for none.
		std::vector<double> Reciprocals(const ParticleSystem &system) {
			std::vector<double> reciprocals(system.Count());
			for (size_t i = 0; i < system.Count(); ++i)
				reciprocals[i] =
					system.InverseMasses[i] != 0.0f ? 1.0 / double(system.InverseMasses[i]) : 0.0;
			return reciprocals;
		}

		// Zeroes the masses of the particles an anchor of strength 1 holds,
		// and of the sleeping ones (cloth-pieces.md PS13): a sleeper keeps
		// its place and its links' lengths, so it is boundary as a pin is,
		// and a wake or a sleep between steps sets `Fresh`.
		void Unanchored(const ParticleSystem &system, std::vector<double> &masses) {
			for (const Anchor &anchor : system.Anchors)
				if (anchor.Particle < masses.size() && anchor.Strength >= 1.0f) masses[anchor.Particle] = 0.0;
			if (system.Asleep.size() == masses.size()) [[unlikely]]
				for (size_t i = 0; i < masses.size(); ++i)
					if (system.Asleep[i]) masses[i] = 0.0;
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

	std::vector<double> MassesOf(const ParticleSystem &system) {
		std::vector<double> masses = Reciprocals(system);
		Unanchored(system, masses);
		return masses;
	}

	void Weigh(StepEnergy &energy, const ParticleSystem &system, float h) {
		// Only a write that sets `Fresh` changes masses or compliances.
		if (energy.Fresh || energy.KeptH != h || energy.Reciprocals.size() != system.Count() ||
			energy.Soft.size() != system.Links.size() + system.Tethers.size()) {
			energy.Reciprocals = Reciprocals(system);
			const float h2 = h * h;
			energy.Soft.clear();
			for (const Link &link : system.Links)
				energy.Soft.push_back(Softness(system, link, h2));
			for (const Link &tether : system.Tethers)
				energy.Soft.push_back(Softness(system, tether, h2));
			energy.KeptH = h;
		}
		// Anchors are set again every step.
		energy.Masses = energy.Reciprocals;
		Unanchored(system, energy.Masses);
		energy.Mass = 0.0;
		for (const double mass : energy.Masses)
			if (mass != 0.0) energy.Mass += mass;
	}

	EnergySums MeasureEnergy(
		const ParticleSystem &system,
		const Settings &settings,
		std::span<const double> masses,
		std::span<const double> soft,
		float h
	) {
		EnergySums sums;
		// Locals rather than `sums`' members, so no sum waits on a store.
		double squares = 0.0, potential = 0.0, movingX = 0.0, movingY = 0.0, movingZ = 0.0;
		const double gx = double(settings.Gravity.X), gy = double(settings.Gravity.Y),
					 gz = double(settings.Gravity.Z);
		for (size_t i = 0; i < system.Count(); ++i) {
			const double mass = masses[i];
			if (mass == 0.0) continue;
			const Vector3 moved = system.Positions[i] - system.Previous[i];
			const Vector3 &at = system.Positions[i];
			squares += mass * Squared(moved);
			potential -= mass * (gx * double(at.X) + gy * double(at.Y) + gz * double(at.Z));
			movingX += mass * double(moved.X);
			movingY += mass * double(moved.Y);
			movingZ += mass * double(moved.Z);
		}
		const double inverseH = 1.0 / double(h);
		sums.Squares = squares;
		sums.Moving = {movingX, movingY, movingZ};
		sums.Kinetic = 0.5 * squares * inverseH * inverseH;
		sums.Potential = potential;
		sums.Momentum = {movingX * inverseH, movingY * inverseH, movingZ * inverseH};
		const float h2 = h * h;
		const size_t links = system.Links.size();
		auto softness = [&](size_t at, const Link &link) {
			return soft.empty() ? Softness(system, link, h2) : soft[at];
		};
		// One sum a kind, each in a register of its own: kinds alternate
		// link by link (`BuildLattice`), so one array would chain every add
		// through memory. Each kind still adds in link order.
		double stretchSum = 0.0, shearSum = 0.0, bendSum = 0.0, seamSum = 0.0, tetherSum = 0.0,
			   hardError = 0.0;
		// A link between two boundary particles holds what it holds for good,
		// and is not the solver's error.
		auto hard = [&](const Link &link, double error) {
			if (masses[link.A] != 0.0 || masses[link.B] != 0.0)
				hardError = std::max(hardError, std::abs(error));
		};
		for (size_t l = 0; l < links; ++l) {
			const Link &link = system.Links[l];
			if (link.Torn) continue;
			const double stretch = Stretch(system, link), per = softness(l, link);
			if (per == 0.0) {
				hard(link, stretch);
				continue;
			}
			const double stored = stretch * stretch * per;
			switch (link.Kind) {
			case LinkKind::Stretch:
				stretchSum += stored;
				break;
			case LinkKind::Shear:
				shearSum += stored;
				break;
			case LinkKind::Bend:
				bendSum += stored;
				break;
			case LinkKind::Seam:
				seamSum += stored;
				break;
			case LinkKind::Tether:
				tetherSum += stored;
				break;
			}
		}
		// An elastic cap past its knee holds its own spring's energy, counted
		// with its link's kind.
		for (size_t l = 0; l < system.LinkCaps.size(); ++l) {
			const LinkCap &cap = system.LinkCaps[l];
			const Link &link = system.Links[l];
			if (!(cap.Knee > 0.0f) || link.Torn) continue;
			const double past =
				std::sqrt(Squared(system.Positions[link.B] - system.Positions[link.A])) - double(cap.Knee);
			if (!(past > 0.0)) continue;
			const double stored = past * past / (2.0 * double(cap.Compliance));
			switch (link.Kind) {
			case LinkKind::Stretch:
				stretchSum += stored;
				break;
			case LinkKind::Shear:
				shearSum += stored;
				break;
			case LinkKind::Bend:
				bendSum += stored;
				break;
			case LinkKind::Seam:
				seamSum += stored;
				break;
			case LinkKind::Tether:
				tetherSum += stored;
				break;
			}
		}
		// A tether only pulls when longer than its rest.
		for (size_t t = 0; t < system.Tethers.size(); ++t) {
			const Link &tether = system.Tethers[t];
			if (tether.Torn) continue;
			const double stretch = std::max(Stretch(system, tether), 0.0), per = softness(links + t, tether);
			if (per != 0.0)
				tetherSum += stretch * stretch * per;
			else
				hard(tether, stretch);
		}
		sums.Elastic[size_t(LinkKind::Stretch)] = stretchSum;
		sums.Elastic[size_t(LinkKind::Shear)] = shearSum;
		sums.Elastic[size_t(LinkKind::Bend)] = bendSum;
		sums.Elastic[size_t(LinkKind::Seam)] = seamSum;
		sums.Elastic[size_t(LinkKind::Tether)] = tetherSum;
		sums.HardError = hardError;
		return sums;
	}

	void CountPrediction(
		StepEnergy &energy,
		const ParticleSystem &system,
		const Settings &settings,
		float h,
		const EnergySums *at
	) {
		// As `ParticleSystem::Substep` and `SubstepDescent` predict.
		const float keep = std::pow(std::clamp(settings.Damping, 0.0f, 1.0f), h);
		const float drag = 1.0f - std::exp(-std::max(0.0f, settings.WindDrag) * h);
		// Closed: each term below is exactly 0.
		if (keep == 1.0f && drag == 0.0f && !(settings.MaxSpeed > 0.0f)) return;
		const double perSquared = 0.5 / (double(h) * double(h));
		const std::span<const double> masses = energy.Masses;
		if (!(settings.MaxSpeed > 0.0f)) {
			// Kept is k d and dragged (1 - a) k d + a W h, so each term is a
			// sum of m |d|^2, m d and m over the free particles.
			double squares = 0.0, movingX = 0.0, movingY = 0.0, movingZ = 0.0;
			if (at != nullptr) {
				squares = at->Squares;
				movingX = at->Moving[0];
				movingY = at->Moving[1];
				movingZ = at->Moving[2];
			} else {
				for (size_t i = 0; i < system.Count(); ++i) {
					const double m = masses[i];
					if (m == 0.0) continue;
					const Vector3 moved = system.Positions[i] - system.Previous[i];
					squares += m * Squared(moved);
					movingX += m * double(moved.X);
					movingY += m * double(moved.Y);
					movingZ += m * double(moved.Z);
				}
			}
			const double k = keep, a = drag, wx = double(settings.Wind.X) * double(h),
						 wy = double(settings.Wind.Y) * double(h), wz = double(settings.Wind.Z) * double(h);
			const double windward = movingX * wx + movingY * wy + movingZ * wz;
			energy.Damping += perSquared * (1.0 - k * k) * squares;
			energy.Air += perSquared * (((1.0 - a) * (1.0 - a) - 1.0) * k * k * squares +
										2.0 * (1.0 - a) * a * k * windward +
										a * a * (wx * wx + wy * wy + wz * wz) * energy.Mass);
			return;
		}
		for (size_t i = 0; i < system.Count(); ++i) {
			if (masses[i] == 0.0) continue;
			const Vector3 moved = system.Positions[i] - system.Previous[i];
			const Vector3 kept = moved * keep;
			const Vector3 dragged = kept + (settings.Wind * h - kept) * drag;
			Vector3 limited = dragged;
			const float most = settings.MaxSpeed * h, length = std::sqrt(dragged.MagnitudeSquared());
			if (length > most) limited = dragged * (most / length);
			const double weight = perSquared * masses[i];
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
