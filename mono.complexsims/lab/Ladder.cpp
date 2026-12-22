// See `Ladder.hpp`.

#include "Ladder.hpp"

#include <algorithm>
#include <cmath>

namespace complexsims {

	namespace {
		// Each particle an anchor of strength 1 holds, marked.
		std::vector<uint8_t> HeldMask(const Cloth &cloth) {
			std::vector<uint8_t> held(cloth.System().Count(), 0);
			for (const auto &[particle, target] : cloth.HeldTargets())
				held[particle] = 1;
			return held;
		}

		// A particle's velocity over the last substep, studs/s.
		Vector3 VelocityOf(const Scene &scene, uint32_t i) {
			const deform::ParticleSystem &system = scene.Net.System();
			return (system.Positions[i] - system.Previous[i]) / scene.Substep();
		}

		float SpeedOf(const Scene &scene, uint32_t i) {
			return VelocityOf(scene, i).Magnitude();
		}

		// The fastest particle that is neither pinned nor held, studs/s.
		float Fastest(const Scene &scene) {
			const deform::ParticleSystem &system = scene.Net.System();
			const std::vector<uint8_t> held = HeldMask(scene.Net);
			float most = 0.0f;
			for (uint32_t i = 0; i < uint32_t(system.Count()); ++i)
				if (system.InverseMasses[i] > 0.0f && !held[i]) most = std::max(most, SpeedOf(scene, i));
			return most;
		}

		size_t CountPieces(const deform::ParticleSystem &system) {
			std::vector<uint32_t> labels;
			FindPieces(system, PieceRule::StretchSeam, labels);
			size_t count = 0;
			for (uint32_t i = 0; i < uint32_t(labels.size()); ++i)
				count += labels[i] == i;
			return count;
		}
	}

	Rung RunRung(const Options &options) {
		Scene scene = MakeScene(options);
		PieceWatch watch;
		watch.Update(scene.Net);
		Rung rung;
		rung.Mass = options.BallMass.value_or(1.0f);
		rung.Tear = scene.Net.Lattice.TearStretch > 1.0f ? scene.Net.Lattice.TearStretch : 0.0f;
		// The ball's height over the plane the tick it first existed, and
		// whether it is between a bounce and the top of its rise.
		float dropFrom = 0.0f, top = 0.0f;
		bool seen = false, rising = false;
		std::vector<int> speckOf(scene.Net.System().Count(), -1);
		std::vector<Vector3> freedAt;
		while (!scene.Done()) {
			const Sample &s = scene.Advance();
			const deform::ParticleSystem &system = scene.Net.System();
			if (s.HasBall) {
				const float height = s.BallPosition.Dot(scene.Out) - scene.Plane;
				const float up = s.BallVelocity.Dot(scene.Out);
				if (!seen) dropFrom = height;
				seen = true;
				rung.Depth = std::max(rung.Depth, -height);
				if (!rising && up > 0.0f) {
					rising = true;
					top = height;
				}
				if (rising) {
					top = std::max(top, height);
					// A turn inside the sheet's dip is the sheet, not a bounce.
					if (up <= 0.0f) {
						if (top > 0.0f && dropFrom > 0.0f) {
							rung.Apexes.push_back(top / dropFrom);
							rung.ApexTicks.push_back(s.Tick);
						}
						rising = false;
					}
				}
			}
			const bool found = watch.Update(scene.Net);
			const std::vector<Piece> pieces = ListPieces(system, watch.Labels);
			if (s.HasBall && scene.Result.FirstTear >= 0 && rung.ThroughAfter < 0.0f) {
				std::vector<uint8_t> held(system.Count(), 0);
				for (const Piece &piece : pieces)
					held[piece.Id] = piece.Held;
				const float ball = s.BallPosition.Dot(scene.Out);
				float lowest = ball + 1e30f;
				for (uint32_t i = 0; i < uint32_t(system.Count()); ++i)
					if (held[watch.Labels[i]]) lowest = std::min(lowest, system.Positions[i].Dot(scene.Out));
				if (ball <= lowest - 5.0f)
					rung.ThroughAfter = float(s.Tick - scene.Result.FirstTear) * scene.Dt();
			}
			if (found) {
				// Free single particles that were not yet specks.
				for (const Piece &piece : pieces) {
					if (piece.Held || piece.Particles != 1 || speckOf[piece.Id] >= 0) continue;
					speckOf[piece.Id] = int(rung.Specks.size());
					const float speed = SpeedOf(scene, piece.Id);
					rung.Specks.push_back({piece.Id, s.Tick, speed, speed, 0.0f});
					freedAt.push_back(system.Positions[piece.Id]);
				}
			}
			for (Speck &speck : rung.Specks)
				speck.MostSpeed = std::max(speck.MostSpeed, SpeedOf(scene, speck.Particle));
		}
		const deform::ParticleSystem &system = scene.Net.System();
		for (size_t k = 0; k < rung.Specks.size(); ++k)
			rung.Specks[k].Travel = (system.Positions[rung.Specks[k].Particle] - freedAt[k]).Magnitude();
		rung.PeakLink = scene.Result.PeakLink;
		rung.PeakTick = scene.Result.PeakTick;
		rung.Torn = scene.Result.Torn;
		rung.FirstTear = scene.Result.FirstTear;
		rung.Finds = watch.Finds;
		rung.Pieces = ListPieces(system, watch.Labels);
		std::stable_sort(rung.Pieces.begin(), rung.Pieces.end(), [](const Piece &a, const Piece &b) {
			return a.Particles > b.Particles;
		});
		const std::vector<std::pair<uint32_t, Vector3>> held = scene.Net.HeldTargets();
		if (!held.empty()) {
			const uint32_t rim = watch.Labels[held.front().first];
			for (const auto &[particle, target] : held)
				rung.RimWhole = rung.RimWhole && watch.Labels[particle] == rim;
			for (const Piece &piece : rung.Pieces)
				if (piece.Id == rim) rung.RimWhole = rung.RimWhole && piece.Held;
		}
		return rung;
	}

	MendProbe ProbeMend(const Options &options, float wait, bool nearOnly) {
		Scene scene = MakeScene(options);
		MendProbe probe;
		const int waitTicks = int(std::lround(wait * float(scene.Opt.Rate)));
		while (!scene.Done()) {
			const Sample &s = scene.Advance();
			if (scene.Result.FirstTear >= 0 && s.Tick >= scene.Result.FirstTear + waitTicks) break;
		}
		if (scene.Result.FirstTear < 0 || scene.Done()) return probe;
		probe.Tore = true;
		probe.MendTick = scene.Tick;
		probe.FastestBefore = Fastest(scene);
		std::vector<Vector3> before(scene.Net.System().Count());
		for (uint32_t i = 0; i < uint32_t(before.size()); ++i)
			before[i] = VelocityOf(scene, i);
		const std::vector<Vector3> from = scene.Net.System().Positions;
		probe.PiecesBefore = CountPieces(scene.Net.System());
		// Lab: the port has no Mend (Cloth.hpp leaves script Mend out), so the
		// probe writes the links itself, as ClothSystem's Mend does. The
		// proper hook is a `Cloth::Mend` in lab/Cloth.cpp.
		deform::ParticleSystem &system = const_cast<deform::ParticleSystem &>(scene.Net.System());
		const float tear = scene.Net.Lattice.TearStretch;
		std::vector<size_t> mended;
		for (size_t l = 0; l < system.Links.size(); ++l) {
			deform::Link &link = system.Links[l];
			if (!link.Torn || link.Kind == deform::LinkKind::Tether || !(link.Rest > 0.0f)) continue;
			const float stretch =
				(system.Positions[link.B] - system.Positions[link.A]).Magnitude() / link.Rest;
			if (nearOnly && tear > 1.0f && stretch > tear) {
				++probe.Skipped;
				continue;
			}
			link.Torn = false;
			mended.push_back(l);
			probe.LongestMended = std::max(probe.LongestMended, stretch);
		}
		probe.Mended = mended.size();
		probe.PiecesMended = CountPieces(system);
		scene.Advance();
		probe.FastestAfter = Fastest(scene);
		const std::vector<uint8_t> held = HeldMask(scene.Net);
		for (uint32_t i = 0; i < uint32_t(before.size()); ++i)
			if (system.InverseMasses[i] > 0.0f && !held[i]) {
				probe.Kick = std::max(probe.Kick, (VelocityOf(scene, i) - before[i]).Magnitude());
				probe.Moved = std::max(probe.Moved, (system.Positions[i] - from[i]).Magnitude());
			}
		for (const size_t l : mended) {
			const deform::Link &link = system.Links[l];
			probe.Retorn += link.Torn;
			probe.LongestAfter = std::max(
				probe.LongestAfter,
				(system.Positions[link.B] - system.Positions[link.A]).Magnitude() / link.Rest
			);
		}
		probe.PiecesAfter = CountPieces(system);
		return probe;
	}
}
