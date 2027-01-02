// The VBD substep: `ParticleSystem::SubstepDescent`, with `Descent.hpp`.
//
// Vertex block descent (Chen, Liu, Yang and Yuksel 2024, arXiv 2403.06321):
// each free particle in turn takes one Newton step on the energy of everything
// touching it, holding its neighbours still,
//
//     H dx = f,  H = m/h^2 I + sum of each term's Hessian,
//                f = -m/h^2 (x - y) - sum of each term's gradient,
//
// with `y` where inertia alone would take it. Particles are coloured so no
// link joins two of one colour, and a colour is solved at once.
//
// Links, tethers and contacts are augmented Lagrangian constraints (Giles,
// Diaz and Yuksel 2025, "Augmented Vertex Block Descent"): each has a penalty
// `k` and a multiplier `lambda`, its force is `k C + lambda`, and after every
// iteration `lambda <- k C + lambda` and `k <- k + beta |C|`. A link with
// compliance `a` keeps it as XPBD means it: the force is
// `(k C + lambda) / (1 + k a)`, which settles on `C / a`, so a soft link stays
// as soft as authored while a stiff one is held by its multiplier rather than
// by iterating down a chain. Multipliers carry over from one substep to the
// next, which is what stops a hanging or sawn strip stretching. Friction is
// a tangential multiplier clamped to the friction coefficient times the
// normal force, so it holds (static) until the slope asks for more.
//
// Colliders are met swept from where they began the substep, as planes in
// their own frame: by particles, by links (sphere and capsule cores, boxes
// smaller than a cell) and with EdgeCollision by the faces (a shape's points
// over a face). A collider with a mass is one more block: its offset (its
// shove, `ColliderShoves`) takes a Newton step on its inertia and every
// contact pressing it after each sweep, and every contact meets it there. A
// particle against a fixed shape (`Grounds`) gives a pushable one nothing
// into that shape: the pushable one takes that part of their contact whole.
//
// Volumes and clusters are projected the XPBD way after each iteration.
//
// Deterministic: a colour's particles read only committed positions and write
// their own slot, multipliers are updated per constraint, and contacts are
// found in index order; the job system changes when, never what.

#include "Descent.hpp"
#include "Four.hpp"
#include "LinkSearch.hpp"
#include "NearLists.hpp"
#include "ParticleGeometry.hpp"
#include "StepProfile.hpp"

#include <engine/core/math/Segments.hpp>
#include <engine/core/math/Triangles.hpp>
#include <engine/deform/ParticleSystem.hpp>
#include <engine/parallel/Jobs.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <tuple>
#include <utility>

namespace engine::deform {

	namespace {
		using detail::ClosestLocal;
		using detail::Descent;
		using detail::Dual;
		using detail::Enter;
		using detail::Four;
		using detail::LinkEnd;
		using detail::ParticleLength;
		using detail::ParticleLerp;
		using detail::PhaseTimer;
		using detail::StepPhase;
		using detail::Touch;
		using detail::TouchKind;
		using detail::TurnBetween;
		namespace segments = core::math::segments;
		namespace triangles = core::math::triangles;

		// AVBD's warm start: the share of a multiplier kept from one substep
		// to the next (its alpha times gamma) and the share of a penalty
		// (gamma). The leak is what keeps the multipliers from winding up
		// when one sweep a substep cannot converge a long chain (the
		// multiplier then acts as an integrator on a lightly damped mode).
		constexpr float MULTIPLIER_KEPT = 0.99f;
		constexpr float PENALTY_KEPT = 0.99f;
		// AVBD's alpha: the share of an error already there when a substep
		// begins that its iterations leave to the position-only sweep after
		// them, so an old error is taken out without becoming speed.
		constexpr float STABILISATION = 0.99f;
		// Penalties in units of the constraint's own mass over h^2: where one
		// starts, how much it grows per iteration for each unit of error left
		// (relative to the rest length or offset; AVBD's beta), and the most it
		// reaches, which keeps a particle's 3x3 well within float precision.
		// Contacts grow slower and less far: a contact multiplier that grows
		// faster than the cloth can answer it pushes the particle off and
		// back, and its friction grips with it.
		constexpr float PENALTY_START = 1.0f;
		constexpr float PENALTY_GROWTH = 10.0f;
		constexpr float PENALTY_MOST = 1e4f;
		constexpr float CONTACT_GROWTH = 1.0f;
		constexpr float CONTACT_MOST = 100.0f;
		// Stiffness-proportional (Rayleigh) damping, in seconds: a link damps
		// its ends' motion along it by this times its stiffness. Overdamps the
		// stiff stretching modes (thousands of radians a second) that would
		// otherwise ring, and leaves folding and swinging alone.
		constexpr float RAYLEIGH_SECONDS = 1e-4f;
		// Contact is searched again once more particles than this share reach
		// the bound offset contact sets on their motion.
		constexpr float RESEARCH_SHARE = 0.01f;
		// How many times the first guess may be walked toward in steps of the
		// bound before iterating.
		constexpr int GUESS_SEARCHES = 4;
		// Self contact is searched this many contact radii around each feature.
		constexpr float QUERY_RADII = 2.0f;
		// Particles per pooled range when a colour is solved on the job system,
		// and the fewest a colour must hold to be handed over. Measured in
		// `engine.deform.bench.cloth-solvers` (bench preset, 24 logical
		// processors, 4 substeps of 3 iterations): a 128 x 128 lattice (colours
		// of about 1300) takes 30 ms a step dispatched and 33 inline, and
		// longer dispatched than inline when other work has the cores. Ranges
		// of 256 take as long. A 64 x 64 one (colours of about 300, 8 ms) has
		// too little in a colour to be worth waking a worker for.
		constexpr size_t COLOUR_GRAIN = 64;
		constexpr size_t COLOUR_MINIMUM = 1024;

		// A symmetric 3x3: a particle's Hessian.
		struct Symmetric {
			float XX = 0.0f, XY = 0.0f, XZ = 0.0f, YY = 0.0f, YZ = 0.0f, ZZ = 0.0f;

			void AddDiagonal(float s) {
				XX += s;
				YY += s;
				ZZ += s;
			}

			// s n n^T.
			void AddOuter(const Vector3 &n, float s) {
				XX += s * n.X * n.X;
				XY += s * n.X * n.Y;
				XZ += s * n.X * n.Z;
				YY += s * n.Y * n.Y;
				YZ += s * n.Y * n.Z;
				ZZ += s * n.Z * n.Z;
			}

			// s (I - n n^T): across `n`.
			void AddAcross(const Vector3 &n, float s) {
				AddDiagonal(s);
				AddOuter(n, -s);
			}
		};

		// A link solved as a pull or push toward a length of its own.
		bool IsPlain(const Link &link) {
			return !link.Torn && link.Kind != LinkKind::Tether && link.Rest >= 1e-6f;
		}

		// H x = f for a symmetric positive definite H, by LDL^T; no move when
		// H is singular.
		Vector3 SolveSymmetric(const Symmetric &h, const Vector3 &f) {
			const float d0 = h.XX;
			if (!(d0 > 1e-20f)) return {};
			const float l10 = h.XY / d0, l20 = h.XZ / d0;
			const float d1 = h.YY - l10 * l10 * d0;
			if (!(d1 > 1e-20f)) return {};
			const float l21 = (h.YZ - l20 * l10 * d0) / d1;
			const float d2 = h.ZZ - l20 * l20 * d0 - l21 * l21 * d1;
			if (!(d2 > 1e-20f)) return {};
			const float y0 = f.X, y1 = f.Y - l10 * y0, y2 = f.Z - l20 * y0 - l21 * y1;
			const float x2 = y2 / d2;
			const float x1 = y1 / d1 - l21 * x2;
			const float x0 = y0 / d0 - l10 * x1 - l20 * x2;
			return {x0, x1, x2};
		}

		// Each particle's entries of `links` (by index), counting-sorted so
		// every particle lists its links in link order.
		void IncidenceOf(
			size_t count,
			const std::vector<Link> &links,
			std::vector<uint32_t> &start,
			std::vector<uint32_t> &items
		) {
			start.assign(count + 1, 0);
			for (const Link &link : links) {
				++start[link.A + 1];
				++start[link.B + 1];
			}
			for (size_t i = 0; i < count; ++i)
				start[i + 1] += start[i];
			items.resize(start[count]);
			std::vector<uint32_t> fill(start.begin(), start.end() - 1);
			for (uint32_t l = 0; l < links.size(); ++l) {
				items[fill[links[l].A]++] = l;
				items[fill[links[l].B]++] = l;
			}
		}

		uint64_t GraphSignature(const ParticleSystem &system) {
			uint64_t hash = 1469598103934665603ull;
			auto mix = [&](uint64_t value) { hash = (hash ^ value) * 1099511628211ull; };
			mix(system.Count());
			mix(system.Links.size());
			mix(system.Tethers.size());
			for (const Link &link : system.Links)
				mix(uint64_t(link.A) << 32 | link.B);
			for (const Link &tether : system.Tethers)
				mix(uint64_t(tether.A) << 32 | tether.B);
			return hash;
		}

		// Links and tethers per particle, the colouring, and the multipliers,
		// rebuilt when the particles or what joins them change. Greedy in
		// particle order, so the colours are the same every build.
		void PrepareGraph(const ParticleSystem &system, Descent &state) {
			const uint64_t signature = GraphSignature(system);
			if (signature == state.Signature && state.LinkDuals.size() == system.Links.size()) return;
			state.Signature = signature;
			const size_t n = system.Count();
			IncidenceOf(n, system.Links, state.LinkStart, state.LinkItems);
			IncidenceOf(n, system.Tethers, state.TetherStart, state.TetherItems);
			state.LinkDuals.assign(system.Links.size(), Dual{});
			state.TetherDuals.assign(system.Tethers.size(), Dual{});

			std::vector<uint32_t> colour(n, 0);
			std::vector<uint32_t> taken;
			uint32_t colours = 0;
			for (uint32_t i = 0; i < n; ++i) {
				auto mark = [&](const std::vector<Link> &links,
								const std::vector<uint32_t> &start,
								const std::vector<uint32_t> &items) {
					for (uint32_t k = start[i]; k < start[i + 1]; ++k) {
						const Link &link = links[items[k]];
						const uint32_t other = link.A == i ? link.B : link.A;
						if (other < i) taken[colour[other]] = i + 1;
					}
				};
				taken.resize(colours + 1, 0);
				mark(system.Links, state.LinkStart, state.LinkItems);
				mark(system.Tethers, state.TetherStart, state.TetherItems);
				uint32_t c = 0;
				while (c < colours && taken[c] == i + 1)
					++c;
				colour[i] = c;
				colours = std::max(colours, c + 1);
			}
			state.ColourStart.assign(colours + 1, 0);
			for (uint32_t i = 0; i < n; ++i)
				++state.ColourStart[colour[i] + 1];
			for (uint32_t c = 0; c < colours; ++c)
				state.ColourStart[c + 1] += state.ColourStart[c];
			state.ColourItems.resize(n);
			std::vector<uint32_t> fill(state.ColourStart.begin(), state.ColourStart.end() - 1);
			for (uint32_t i = 0; i < n; ++i)
				state.ColourItems[fill[colour[i]]++] = i;
		}

		auto KeyOf(const Touch &touch) {
			return std::tuple(touch.Kind, touch.KeyA, touch.KeyB);
		}

		// A contact as it stands: how far inside its offset (`Depth`, above 0
		// when pressing), the direction that separates it, each particle's
		// share of that direction, and the slide friction acts against.
		struct TouchNow {
			float Depth = 0.0f;
			Vector3 Normal;
			float Shares[4] = {};
			Vector3 Slide;
		};

		// `atStart` measures against where the surface was when the substep
		// began (with `positions` the particles' then), for what was already
		// pressing in before anything moved.
		TouchNow Measure(
			const Touch &touch,
			const std::vector<Vector3> &positions,
			const std::vector<Vector3> &start,
			const Descent &state,
			bool atStart = false
		) {
			TouchNow now;
			const uint32_t *p = touch.Particles;
			Vector3 motion;
			switch (touch.Kind) {
			case TouchKind::Shape:
			case TouchKind::Link:
			case TouchKind::Face: {
				// The shape where it stands, moved by what contacts gave it.
				const uint32_t c = touch.Shape;
				const detail::FrameMath &frame = atStart ? state.ShapeStart[c] : state.ShapeEnd[c];
				const Vector3 surface =
					frame.PointToWorldSpace(touch.Point) + (atStart ? state.StartShoves[c] : state.Shoves[c]);
				Vector3 point;
				for (int k = 0; k < touch.Count; ++k) {
					point = point + positions[p[k]] * touch.Blend[k];
					now.Shares[k] = touch.Blend[k];
				}
				now.Normal = frame.VectorToWorldSpace(touch.Normal);
				now.Depth = touch.Offset - now.Normal.Dot(point - surface);
				motion =
					surface - (state.ShapeStart[c].PointToWorldSpace(touch.Point) + state.StartShoves[c]);
				break;
			}
			case TouchKind::Plane:
				now.Normal = touch.Normal;
				now.Depth =
					touch.Offset -
					touch.Normal.Dot(positions[p[0]] - (atStart ? touch.Point - touch.Motion : touch.Point));
				now.Shares[0] = 1.0f;
				motion = touch.Motion;
				break;
			case TouchKind::Feature: {
				const Vector3 &x = positions[p[0]];
				Vector3 nearest;
				float w[3] = {1.0f, 0.0f, 0.0f};
				if (touch.Count == 2) {
					nearest = positions[p[1]];
				} else if (touch.Count == 3) {
					const Vector3 a = positions[p[1]], ab = positions[p[2]] - a;
					const float along = ab.MagnitudeSquared();
					const float t = along > 1e-18f ? std::clamp((x - a).Dot(ab) / along, 0.0f, 1.0f) : 0.0f;
					w[0] = 1.0f - t;
					w[1] = t;
					nearest = a + ab * t;
				} else {
					const core::math::Triangle corners{positions[p[1]], positions[p[2]], positions[p[3]]};
					const core::math::Barycentric at = triangles::Closest(x, corners).Weights;
					w[0] = at.A;
					w[1] = at.B;
					w[2] = at.C;
					nearest = triangles::Evaluate(corners, at);
				}
				const Vector3 offset = x - nearest;
				const float distance = ParticleLength(offset);
				now.Normal = distance > 1e-7f ? offset / distance : touch.Normal;
				now.Depth = touch.Offset - distance;
				now.Shares[0] = 1.0f;
				for (int k = 1; k < touch.Count; ++k)
					now.Shares[k] = -w[k - 1];
				break;
			}
			case TouchKind::Edges: {
				const auto [s, t] = segments::ClosestBetween(
					{positions[p[0]], positions[p[1]]}, {positions[p[2]], positions[p[3]]}
				);
				const Vector3 offset = ParticleLerp(positions[p[0]], positions[p[1]], s) -
									   ParticleLerp(positions[p[2]], positions[p[3]], t);
				const float distance = ParticleLength(offset);
				now.Normal = distance > 1e-7f ? offset / distance : touch.Normal;
				now.Depth = touch.Offset - distance;
				now.Shares[0] = 1.0f - s;
				now.Shares[1] = s;
				now.Shares[2] = t - 1.0f;
				now.Shares[3] = -t;
				break;
			}
			}
			// The slide: the particles' motion this substep against each other
			// (or against the surface's own), across the normal.
			Vector3 moved = motion * -1.0f;
			for (int k = 0; k < touch.Count; ++k)
				moved = moved + (positions[p[k]] - start[p[k]]) * now.Shares[k];
			now.Slide = moved - now.Normal * moved.Dot(now.Normal);
			return now;
		}

		// The friction force of a touch pressed by `normalForce`, and the
		// stiffness it has across the normal (less once it slides).
		Vector3 FrictionOf(const Touch &touch, const TouchNow &now, float normalForce, float &stiffness) {
			stiffness = 0.0f;
			if (touch.Friction <= 0.0f || normalForce <= 0.0f) return {};
			const Vector3 grip = touch.Grip - now.Normal * touch.Grip.Dot(now.Normal);
			const Vector3 wanted = now.Slide * touch.Penalty + grip;
			const float most = touch.Friction * normalForce, size = ParticleLength(wanted);
			stiffness = touch.Penalty;
			if (size <= most) return wanted;
			stiffness *= most / size;
			return wanted * (most / size);
		}
	}

	void ParticleSystem::SubstepDescent(
		float h,
		const Settings &settings,
		std::span<const Collider> colliders,
		float from,
		float to,
		const PlaneSource &planes
	) {
		std::optional<PhaseTimer> predicting(std::in_place, Profile, StepPhase::Predict);
		if (!Descent) Descent = std::make_unique<detail::Descent>();
		detail::Descent &state = *Descent;
		const size_t n = Positions.size();
		const float h2 = h * h;
		const float thickness = std::max(0.0f, settings.Thickness);
		const float mu = std::max(0.0f, settings.Friction);
		PrepareGraph(*this, state);
		const bool selfContact = settings.SelfCollision && !Faces.empty() && thickness > 0.0f;
		if (selfContact) detail::PrepareSurface(*this, FaceWhole, state);

		auto targetAt = [](const Anchor &anchor, float t) {
			return anchor.From ? ParticleLerp(*anchor.From, anchor.Target, t) : anchor.Target;
		};
		Weights.assign(InverseMasses.begin(), InverseMasses.end());
		for (const Anchor &anchor : Anchors)
			if (anchor.Particle < n && anchor.Strength >= 1.0f) Weights[anchor.Particle] = 0.0f;
		// A sleeper weighs nothing, so no link, contact or Newton step moves it.
		if (Sleeping)
			for (size_t i = 0; i < n; ++i)
				if (Asleep[i]) Weights[i] = 0.0f;

		// Inertia, and the first guess: where the particle would go keeping
		// only as much of gravity as it actually accelerated by last substep
		// (VBD's adaptive initialisation), so cloth lying on something starts
		// on it rather than pressed into it.
		const float keep = std::pow(std::clamp(settings.Damping, 0.0f, 1.0f), h);
		const float drag = 1.0f - std::exp(-std::max(0.0f, settings.WindDrag) * h);
		const float gravityLength = ParticleLength(settings.Gravity);
		const Vector3 down = gravityLength > 0.0f ? settings.Gravity / gravityLength : Vector3();
		const bool known = state.Moved.size() == n;
		state.Moved.resize(n);
		state.Start.resize(n);
		state.Inertia.resize(n);
		std::vector<Vector3> guess(n);
		for (size_t i = 0; i < n; ++i) {
			if (Weights[i] == 0.0f) {
				state.Start[i] = state.Inertia[i] = guess[i] = Positions[i];
				Previous[i] = Positions[i];
				state.Moved[i] = Vector3();
				continue;
			}
			Vector3 velocity = (Positions[i] - Previous[i]) * keep;
			velocity = velocity + (settings.Wind * h - velocity) * drag;
			if (settings.MaxSpeed > 0.0f) {
				const float most = settings.MaxSpeed * h, length = ParticleLength(velocity);
				if (length > most) velocity = velocity * (most / length);
			}
			const Vector3 extra = i < Accelerations.size() ? Accelerations[i] * h2 : Vector3();
			state.Start[i] = Previous[i] = Positions[i];
			state.Inertia[i] = Positions[i] + velocity + settings.Gravity * h2 + extra;
			const float felt =
				known ? std::clamp((velocity - state.Moved[i]).Dot(down) / h2, 0.0f, gravityLength)
					  : gravityLength;
			guess[i] = Positions[i] + velocity + down * (felt * h2) + extra;
			state.Moved[i] = velocity;
		}
		// Pins go on their targets and are not solved; they start the substep
		// where their target did, so links feel the pin's own motion.
		for (const Anchor &anchor : Anchors) {
			if (anchor.Particle >= n || anchor.Strength < 1.0f) continue;
			state.Start[anchor.Particle] = targetAt(anchor, from);
			Positions[anchor.Particle] = guess[anchor.Particle] = targetAt(anchor, to);
		}
		// Partial anchors are springs of k = s / (1 - s) m / h^2, which alone
		// move a particle s of the way to the target, as XPBD's pull does.
		state.AnchorStart.assign(n + 1, 0);
		for (const Anchor &anchor : Anchors)
			if (anchor.Particle < n && anchor.Strength > 0.0f && anchor.Strength < 1.0f)
				++state.AnchorStart[anchor.Particle + 1];
		for (size_t i = 0; i < n; ++i)
			state.AnchorStart[i + 1] += state.AnchorStart[i];
		state.AnchorItems.resize(state.AnchorStart[n]);
		state.AnchorTargets.resize(Anchors.size());
		state.AnchorStiffness.resize(Anchors.size());
		{
			std::vector<uint32_t> fill(state.AnchorStart.begin(), state.AnchorStart.end() - 1);
			for (uint32_t a = 0; a < Anchors.size(); ++a) {
				const Anchor &anchor = Anchors[a];
				if (anchor.Particle >= n || !(anchor.Strength > 0.0f) || anchor.Strength >= 1.0f) continue;
				state.AnchorItems[fill[anchor.Particle]++] = a;
				state.AnchorTargets[a] = targetAt(anchor, to);
				const float mass =
					InverseMasses[anchor.Particle] > 0.0f ? 1.0f / InverseMasses[anchor.Particle] : 0.0f;
				state.AnchorStiffness[a] = anchor.Strength / (1.0f - anchor.Strength) * mass / h2;
			}
		}

		state.ShapeStart.clear();
		state.ShapeEnd.clear();
		for (size_t c = 0; c < colliders.size(); ++c) {
			state.ShapeStart.push_back(Standing(colliders[c], SubstepTurns, c, from));
			state.ShapeEnd.push_back(Standing(colliders[c], ColliderTurns, c, to));
		}
		// A shape goes on as fast as the last substep's solve left it
		// (`ShoveDrift`, `TurnDrift`, kept by Step). A carried one Step has
		// already moved there, with its share of `Collider::Gained`.
		state.StartShoves = SubstepShoves;
		state.Shoves = ColliderShoves;
		state.StartShoves.resize(colliders.size());
		state.Shoves.resize(colliders.size());
		state.ShoveAims = state.StartShoves;
		state.TurnAims.assign(colliders.size(), Vector3());
		for (size_t c = 0; c < colliders.size() && c < ShoveDrift.size(); ++c) {
			state.ShoveAims[c] =
				colliders[c].Carried ? state.Shoves[c] : state.StartShoves[c] + ShoveDrift[c];
			if (colliders[c].Turns) state.TurnAims[c] = TurnDrift[c];
		}
		state.StartTurns = SubstepTurns;
		state.StartTurns.resize(colliders.size(), glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
		// Whether particle i meets the colliders at all.
		auto collides = [&](uint32_t i) { return i >= Collides.size() || Collides[i] != 0; };
		// One over the mass of the shape a touch pushes, 0 for a fixed one or
		// for contact that is not with a collider.
		auto shoveWeightOf = [&](const Touch &touch) {
			const bool shape = touch.Kind == TouchKind::Shape || touch.Kind == TouchKind::Link ||
							   touch.Kind == TouchKind::Face;
			return shape ? ShoveWeight(colliders[touch.Shape]) : 0.0f;
		};
		// The normal force a touch rubs with. Against a shape with a mass it is
		// at most what the touch carried into the substep: a pushable shape
		// held off cloth that a fixed one holds takes its whole correction,
		// so a millimetre the cloth slid in under a cup presses hundreds of
		// times the cup's weight for a substep, and rubbing with that pins
		// the cloth under the cup, buckles it and throws the cup.
		auto rubbing = [&](const Touch &touch, float pressure) {
			return shoveWeightOf(touch) > 0.0f ? std::min(pressure, touch.Pressed) : pressure;
		};
		// A touch's inverse mass along its normal: its particles' by their
		// shares (none into a fixed shape under them) and its shape's. For a
		// link or face it is no less than lets each particle go its
		// FurthestMove: a free corner far from a contact its held ones carry
		// would otherwise be thrown by the penalty this sets.
		auto inverseOf = [&](const Touch &touch, const TouchNow &now) {
			const bool spread = touch.Kind == TouchKind::Link || touch.Kind == TouchKind::Face;
			const float shove = shoveWeightOf(touch);
			float inverse = shove, least = 0.0f;
			if (shove > 0.0f && colliders[touch.Shape].Turns)
				inverse = detail::ShapeWeightAt(
					colliders[touch.Shape], state.ShapeEnd[touch.Shape], touch.Point, now.Normal
				);
			for (int k = 0; k < touch.Count; ++k) {
				const float share = now.Shares[k];
				const float weight = WeightAgainst(touch.Particles[k], shove, now.Normal);
				inverse += share * share * weight;
				if (spread && share > 0.0f)
					least = std::max(least, weight * share / detail::FurthestMove(share));
			}
			return std::max(inverse, least);
		};

		// Warm start: what links, tethers and contacts learned last substep,
		// decayed a little so a multiplier left from a pull that has stopped
		// fades instead of holding forever.
		auto massOf = [&](uint32_t a, uint32_t b) {
			const float w = InverseMasses[a] + InverseMasses[b];
			return w > 0.0f ? 1.0f / w : 0.0f;
		};
		// A link stiffer than HARD_RATIO times what the substep's inertia
		// resolves is held as a hard constraint (AVBD): its stretch is then
		// taken out by its multiplier rather than left at what its compliance
		// allows under a load it was never sized for (a heavy weight on a
		// light strip). Softer links keep their compliance.
		auto complianceOf = [&](const Link &link) {
			return detail::HeldHard(link.Compliance, InverseMasses[link.A], InverseMasses[link.B], h2)
					   ? 0.0f
					   : link.Compliance;
		};
		auto warm = [&](const Link &link, Dual &dual, bool tether) {
			const float least = PENALTY_START * massOf(link.A, link.B) / h2;
			dual.Unit = massOf(link.A, link.B) / h2;
			dual.Compliance = complianceOf(link);
			if (link.Torn) {
				dual = Dual{least};
				return;
			}
			dual.Lambda = dual.Lambda * MULTIPLIER_KEPT;
			dual.Penalty =
				std::clamp(dual.Penalty * PENALTY_KEPT, least, PENALTY_MOST * massOf(link.A, link.B) / h2);
			dual.Soften();
			// What the link was already off by, less what its compliance
			// allows for the force it starts with.
			const Vector3 d = state.Start[link.B] - state.Start[link.A];
			if (link.Rest < 1e-6f) {
				dual.Error = d - dual.Lambda * dual.Compliance;
			} else if (tether) {
				dual.Error.X = std::max(0.0f, ParticleLength(d) - link.Rest);
			} else {
				dual.Error.X = ParticleLength(d) - link.Rest - dual.Lambda.X * dual.Compliance;
			}
		};
		// A link between two sleepers keeps what it learned until they wake.
		auto sleeps = [&](const Link &link) { return Sleeping && Asleep[link.A] && Asleep[link.B]; };
		for (size_t l = 0; l < Links.size(); ++l)
			if (!sleeps(Links[l])) warm(Links[l], state.LinkDuals[l], Links[l].Kind == LinkKind::Tether);
		for (size_t l = 0; l < Tethers.size(); ++l)
			warm(Tethers[l], state.TetherDuals[l], true);
		state.LinkEnds.resize(state.LinkItems.size());
		for (uint32_t i = 0; i < n; ++i)
			for (uint32_t k = state.LinkStart[i]; k < state.LinkStart[i + 1]; ++k) {
				const Link &link = Links[state.LinkItems[k]];
				state.LinkEnds[k] = {
					link.A == i ? link.B : link.A, state.LinkItems[k], link.Rest, IsPlain(link)
				};
			}
		for (Touch &touch : state.Touches) {
			touch.Lambda *= MULTIPLIER_KEPT;
			touch.Pressed = touch.Lambda;
			touch.Grip = touch.Grip * MULTIPLIER_KEPT;
			touch.Penalty *= PENALTY_KEPT;
		}

		// Finds contact from where the particles are now, heading for `aim`:
		// shapes (swept from where each particle began the substep), links
		// against shapes, planes from the caller, and the surface's own
		// offset contact with each particle's bound. A contact found again
		// keeps its multipliers.
		const float radius = 2.0f * thickness;
		auto search = [&](const std::vector<Vector3> &aim) {
			std::optional<PhaseTimer> searching(std::in_place, Profile, StepPhase::Search);
			state.Kept.swap(state.Touches);
			state.Touches.clear();
			if (Sleeping || !state.Dormant.empty()) [[unlikely]] {
				// A sleeper's contacts wait; a woken one's are kept again.
				auto dormant = [&](const Touch &touch) {
					for (int k = 0; k < touch.Count; ++k)
						if (!Sleeping || touch.Particles[k] >= n || !Asleep[touch.Particles[k]]) return false;
					return true;
				};
				std::vector<Touch> waiting;
				for (const Touch &touch : state.Dormant)
					(dormant(touch) ? waiting : state.Kept).push_back(touch);
				std::erase_if(state.Kept, [&](const Touch &touch) {
					if (!dormant(touch)) return false;
					waiting.push_back(touch);
					return true;
				});
				state.Dormant.swap(waiting);
			}
			std::sort(state.Kept.begin(), state.Kept.end(), [](const Touch &a, const Touch &b) {
				return KeyOf(a) < KeyOf(b);
			});
			state.Found = Positions;
			state.Bounds.assign(n, INFINITY);
			// Nothing below reaches further from a shape than this.
			const float grow = 3.0f * thickness;
			Near->Follow(aim, state.Start);
			auto nearTo = [&](uint32_t c) -> const detail::Near & {
				const detail::FrameMath &begin = state.ShapeStart[c], &end = state.ShapeEnd[c];
				return Near->Of(
					c, colliders[c], {end, state.Shoves[c], begin, state.StartShoves[c]}, grow, {}
				);
			};
			for (uint32_t c = 0; c < colliders.size(); ++c) {
				const Collider &collider = colliders[c];
				const detail::FrameMath &begin = state.ShapeStart[c], &end = state.ShapeEnd[c];
				const float friction = collider.Friction >= 0.0f ? collider.Friction : mu;
				for (const uint32_t i : nearTo(c).Particles) {
					if (Weights[i] == 0.0f || !collides(i)) continue;
					const Vector3 a = begin.PointToObjectSpace(state.Start[i] - state.StartShoves[c]);
					const Vector3 b = end.PointToObjectSpace(aim[i] - state.Shoves[c]);
					// Anything the particle could reach this substep.
					const float reach = 2.0f * thickness + 2.0f * ParticleLength(b - a);
					Vector3 surface, normal;
					float depth = 0.0f;
					ClosestLocal(collider.Shape, collider.Size, a, surface, normal, depth);
					// Skimming: a particle far quicker than the shape that never
					// enters the shape itself goes out the nearest way from where
					// it is heading, so cloth pulled from under a cup slides
					// beneath it instead of catching on the side of its skin.
					auto skims = [&]() {
						const float own = ParticleLength(aim[i] - state.Start[i]);
						const float shape = ParticleLength(
							end.Position - begin.Position + state.Shoves[c] - state.StartShoves[c]
						);
						return own > 2.0f * shape && Enter(collider.Shape, collider.Size, 0.0f, a, b) < 0.0f;
					};
					if (depth > 0.0f) {
						// Began inside: out the nearest way from where it is now.
						ClosestLocal(collider.Shape, collider.Size, b, surface, normal, depth);
					} else if (-depth <= reach) {
						// Near: the side it began on, unless it skims.
						if (skims()) ClosestLocal(collider.Shape, collider.Size, b, surface, normal, depth);
					} else {
						const float t = Enter(collider.Shape, collider.Size, thickness, a, b);
						if (t >= 0.0f && !skims()) {
							ClosestLocal(
								collider.Shape, collider.Size, ParticleLerp(a, b, t), surface, normal, depth
							);
						} else {
							ClosestLocal(collider.Shape, collider.Size, b, surface, normal, depth);
							if (-depth > reach) continue;
						}
					}
					Touch touch;
					touch.Kind = TouchKind::Shape;
					touch.Particles[0] = i;
					touch.KeyA = i;
					touch.KeyB = c;
					touch.Shape = c;
					touch.Point = surface;
					touch.Normal = normal;
					touch.Offset = thickness;
					touch.Friction = friction;
					state.Touches.push_back(touch);
				}
			}
			if (settings.EdgeCollision) {
				// A Stretch link is a thin capsule against sphere and capsule
				// cores, between two ends that stand clear of the shape; out is
				// the side the link was on when the substep began.
				for (uint32_t c = 0; c < colliders.size(); ++c) {
					const Collider &collider = colliders[c];
					if (collider.Shape != ColliderShape::Sphere && collider.Shape != ColliderShape::Capsule)
						continue;
					const detail::FrameMath &begin = state.ShapeStart[c], &end = state.ShapeEnd[c];
					const float reach = collider.Size.X + thickness;
					const Vector3 top(
						0, collider.Shape == ColliderShape::Capsule ? collider.Size.Y : 0.0f, 0
					);
					const Vector3 bottom = top * -1.0f;
					for (const uint32_t l : nearTo(c).Links) {
						const Link &link = Links[l];
						if (link.Torn || link.Kind != LinkKind::Stretch) continue;
						if (Weights[link.A] + Weights[link.B] == 0.0f) continue;
						if (!collides(link.A) || !collides(link.B)) continue;
						const Vector3 a = end.PointToObjectSpace(aim[link.A] - state.Shoves[c]);
						const Vector3 b = end.PointToObjectSpace(aim[link.B] - state.Shoves[c]);
						const auto [s, u] = segments::ClosestBetween({a, b}, {bottom, top});
						if (s <= 0.0f || s >= 1.0f) continue;
						const Vector3 core = ParticleLerp(bottom, top, u);
						const float margin = reach + 2.0f * thickness;
						if ((ParticleLerp(a, b, s) - core).MagnitudeSquared() >= margin * margin) continue;
						auto clear = [&](const Vector3 &point) {
							const float pu = segments::ClosestBetween({point, point}, {bottom, top}).Second;
							return (point - ParticleLerp(bottom, top, pu)).MagnitudeSquared() >
								   reach * reach * 1.0001f;
						};
						if (!clear(a) || !clear(b)) continue;
						const Vector3 pa =
							begin.PointToObjectSpace(state.Start[link.A] - state.StartShoves[c]);
						const Vector3 pb =
							begin.PointToObjectSpace(state.Start[link.B] - state.StartShoves[c]);
						const auto [ps, pu] = segments::ClosestBetween({pa, pb}, {bottom, top});
						Vector3 side = ParticleLerp(pa, pb, ps) - ParticleLerp(bottom, top, pu);
						if (side.MagnitudeSquared() < 1e-12f) side = ParticleLerp(a, b, s) - core;
						if (side.MagnitudeSquared() < 1e-18f) continue;
						// A chord between two ends resting at the reach dips inside it
						// by its sagitta; only deeper than that is pressing, so cloth
						// lying on a bar keeps its particles on it.
						const float half = link.Rest * 0.5f;
						Touch touch;
						touch.Kind = TouchKind::Link;
						touch.Count = 2;
						touch.Particles[0] = link.A;
						touch.Particles[1] = link.B;
						touch.KeyA = l;
						touch.KeyB = c;
						touch.Shape = c;
						touch.Point = core;
						touch.Normal = side / ParticleLength(side);
						touch.Blend[0] = 1.0f - s;
						touch.Blend[1] = s;
						touch.Offset = std::sqrt(std::max(reach * reach - half * half, 0.0f));
						touch.Friction = collider.Friction >= 0.0f ? collider.Friction : mu;
						state.Touches.push_back(touch);
					}
				}
				// A box smaller than the particle spacing (a brick) slips between
				// two particles; the link between them is held off it. Distance to
				// a convex box is convex along a line, so the link's nearest point
				// is searched for, several links at a time; out is the side of the
				// box the link was on when the substep began.
				for (uint32_t c = 0; c < colliders.size(); ++c) {
					const Collider &collider = colliders[c];
					if (collider.Shape != ColliderShape::Box) continue;
					const detail::FrameMath &begin = state.ShapeStart[c], &end = state.ShapeEnd[c];
					const Vector3 &half = collider.Size;
					const float widest = std::max({half.X, half.Y, half.Z}) + 3.0f * thickness;
					auto placed = [&](uint32_t particle) {
						return end.PointToObjectSpace(aim[particle] - state.Shoves[c]);
					};
					detail::LinkSearch search;
					std::array<uint32_t, detail::LinkSearch::LANES> lanes{};
					auto meet = [&]() {
						search.Run(half);
						for (size_t lane = 0; lane < search.Count(); ++lane) {
							const uint32_t l = lanes[lane];
							const Link &link = Links[l];
							const float s = search.At[lane];
							if (search.Distance[lane] >= 3.0f * thickness || s <= 0.0f || s >= 1.0f) continue;
							const Vector3 point = ParticleLerp(placed(link.A), placed(link.B), s);
							const Vector3 pa =
								begin.PointToObjectSpace(state.Start[link.A] - state.StartShoves[c]);
							const Vector3 pb =
								begin.PointToObjectSpace(state.Start[link.B] - state.StartShoves[c]);
							Vector3 surface, normal;
							float depth = 0.0f;
							ClosestLocal(
								collider.Shape,
								half,
								ParticleLerp(pa, pb, detail::NearestAlong(half, pa, pb)),
								surface,
								normal,
								depth
							);
							if (depth > 0.0f)
								ClosestLocal(collider.Shape, half, point, surface, normal, depth);
							Touch touch;
							touch.Kind = TouchKind::Link;
							touch.Count = 2;
							touch.Particles[0] = link.A;
							touch.Particles[1] = link.B;
							touch.KeyA = l;
							touch.KeyB = c;
							touch.Shape = c;
							touch.Point = surface;
							touch.Normal = normal;
							touch.Blend[0] = 1.0f - s;
							touch.Blend[1] = s;
							touch.Offset = thickness;
							touch.Friction = collider.Friction >= 0.0f ? collider.Friction : mu;
							state.Touches.push_back(touch);
						}
						search.Clear();
					};
					for (const uint32_t l : nearTo(c).Links) {
						const Link &link = Links[l];
						if (link.Torn || link.Kind != LinkKind::Stretch) continue;
						if (Weights[link.A] + Weights[link.B] == 0.0f) continue;
						if (!collides(link.A) || !collides(link.B)) continue;
						const Vector3 a = placed(link.A), b = placed(link.B);
						if (detail::BoxDistanceFloor(half, widest, a, b) >= 3.0f * thickness) continue;
						// Where an end touches, the particles' own contact holds it.
						if (detail::BoxDistance(half, a) <= thickness ||
							detail::BoxDistance(half, b) <= thickness)
							continue;
						lanes[search.Count()] = l;
						search.Add(a, b);
						if (search.Count() == detail::LinkSearch::LANES) meet();
					}
					meet();
				}
				// Points of each shape (a sphere's centre, a capsule's core, a
				// box's corners, edge middles, face middles and centre) are kept
				// off each face, on the side of it they were on when the substep
				// began, by the thickness plus their own radius, so a shape
				// smaller than a cell meets the cloth there instead of passing
				// through the hole between links. A point found on the other side,
				// as far as the face's motion could have taken it, crossed the
				// face this substep and goes back.
				if (!Faces.empty()) {
					state.Local.resize(n);
					for (uint32_t c = 0; c < colliders.size(); ++c) {
						const Collider &collider = colliders[c];
						if (collider.Shape == ColliderShape::Plane) continue;
						const detail::Near &nearby = nearTo(c);
						if (nearby.Faces.empty()) continue;
						const detail::FrameMath &begin = state.ShapeStart[c], &end = state.ShapeEnd[c];
						for (const uint32_t i : nearby.Particles)
							state.Local[i] = {
								end.PointToObjectSpace(aim[i] - state.Shoves[c]),
								begin.PointToObjectSpace(state.Start[i] - state.StartShoves[c])
							};
						std::vector<std::pair<Vector3, float>> points;
						const Vector3 &size = collider.Size;
						float bound = 0.0f;
						if (collider.Shape == ColliderShape::Sphere) {
							points.push_back({Vector3(), size.X});
							bound = size.X;
						} else if (collider.Shape == ColliderShape::Capsule) {
							for (int k = -2; k <= 2; ++k)
								points.push_back({Vector3(0, size.Y * float(k) / 2.0f, 0), size.X});
							bound = size.X + size.Y;
						} else {
							for (int x = -1; x <= 1; ++x)
								for (int y = -1; y <= 1; ++y)
									for (int z = -1; z <= 1; ++z)
										points.push_back(
											{Vector3(size.X * float(x), size.Y * float(y), size.Z * float(z)),
											 0.0f}
										);
							bound = ParticleLength(size);
						}
						const float margin = 2.0f * thickness;
						Vector3 extent;
						float widest = 0.0f;
						for (const auto &[point, pointRadius] : points) {
							widest = std::max(widest, pointRadius);
							extent = Vector3(
								std::max(extent.X, std::abs(point.X)),
								std::max(extent.Y, std::abs(point.Y)),
								std::max(extent.Z, std::abs(point.Z))
							);
						}
						const Vector3 *grid = collider.Shape == ColliderShape::Box ? &size : nullptr;
						for (const uint32_t f : nearby.Faces) {
							const auto &face = Faces[f];
							if (!FaceWhole.empty() && !FaceWhole[f]) continue;
							if (face[0] >= n || face[1] >= n || face[2] >= n) continue;
							if (!collides(face[0]) || !collides(face[1]) || !collides(face[2])) continue;
							if (Weights[face[0]] + Weights[face[1]] + Weights[face[2]] == 0.0f) continue;
							const std::array<Vector3, 2> *const corners[3] = {
								&state.Local[face[0]], &state.Local[face[1]], &state.Local[face[2]]
							};
							const Vector3 p[3] = {(*corners[0])[0], (*corners[1])[0], (*corners[2])[0]};
							const Vector3 centre = (p[0] + p[1] + p[2]) / 3.0f;
							const float span = std::max(
								{ParticleLength(p[0] - centre),
								 ParticleLength(p[1] - centre),
								 ParticleLength(p[2] - centre)}
							);
							if (ParticleLength(centre) > bound + span + thickness + margin) continue;
							Vector3 normal = (p[1] - p[0]).Cross(p[2] - p[0]);
							const float area = ParticleLength(normal);
							if (area < 1e-12f) continue;
							normal = normal / area;
							const Vector3 q[3] = {(*corners[0])[1], (*corners[1])[1], (*corners[2])[1]};
							// Most faces near a shape have none of its points over them.
							uint32_t near = detail::FacePoints(
								p, q, area, extent, points, grid, widest + thickness + margin
							);
							if (near == 0) continue;
							const Vector3 v0 = p[1] - p[0], v1 = p[2] - p[0];
							const float d00 = v0.Dot(v0), d01 = v0.Dot(v1), d11 = v1.Dot(v1);
							const float denom = d00 * d11 - d01 * d01;
							if (std::abs(denom) < 1e-18f) continue;
							const detail::PrismTest prism(p[0], v0, v1, d00, d01, d11, denom, extent);
							if (prism.Misses()) continue;
							near &= prism.Inside(points, grid);
							if (near == 0) continue;
							const Vector3 was = (q[1] - q[0]).Cross(q[2] - q[0]);
							const float crossing = detail::FaceCrossing(
								std::max(
									{ParticleLength(p[0] - q[0]),
									 ParticleLength(p[1] - q[1]),
									 ParticleLength(p[2] - q[2])}
								)
							);
							for (uint32_t k = 0; k < points.size(); ++k) {
								if (!(near >> k & 1u)) continue;
								const auto &[point, pointRadius] = points[k];
								// Inside the face's prism only: its edges and corners are
								// the links' and particles' own contacts.
								const Vector3 v2 = point - p[0];
								const float d20 = v2.Dot(v0), d21 = v2.Dot(v1);
								const float v = (d11 * d20 - d01 * d21) / denom,
											u = (d00 * d21 - d01 * d20) / denom;
								const float weights[3] = {1.0f - v - u, v, u};
								if (weights[0] <= 0.0f || weights[1] <= 0.0f || weights[2] <= 0.0f) continue;
								const float height = (point - p[0]).Dot(normal);
								const float wanted = pointRadius + thickness;
								float side = (point - q[0]).Dot(was);
								if (std::abs(side) < 1e-12f) side = height;
								const float sign = side >= 0.0f ? 1.0f : -1.0f;
								if (height * sign >= wanted + margin || height * sign < -crossing) continue;
								Touch touch;
								touch.Kind = TouchKind::Face;
								touch.Count = 3;
								for (int corner = 0; corner < 3; ++corner) {
									touch.Particles[corner] = face[size_t(corner)];
									touch.Blend[corner] = weights[corner];
								}
								touch.KeyA = f;
								touch.KeyB = c * 32u + k;
								touch.Shape = c;
								touch.Point = point;
								// Out of the shape, toward the face.
								touch.Normal = normal * -sign;
								touch.Offset = wanted;
								touch.Friction = collider.Friction >= 0.0f ? collider.Friction : mu;
								state.Touches.push_back(touch);
							}
						}
					}
				}
			}
			if (planes) {
				state.Planes.clear();
				planes(from, to, state.Planes);
				for (const ContactPlane &plane : state.Planes) {
					if (plane.Particle >= n || Weights[plane.Particle] == 0.0f) continue;
					Touch touch;
					touch.Kind = TouchKind::Plane;
					touch.Particles[0] = plane.Particle;
					touch.KeyA = plane.Particle;
					touch.KeyB = plane.Surface;
					touch.Point = plane.Point;
					touch.Normal = plane.Normal;
					touch.Motion = plane.Motion;
					touch.Offset = plane.Offset;
					touch.Friction = plane.Friction;
					state.Touches.push_back(touch);
				}
			}
			if (selfContact) {
				searching.emplace(Profile, StepPhase::Self);
				detail::FindSelfContacts(*this, Weights, state, radius, radius * QUERY_RADII, mu);
				searching.emplace(Profile, StepPhase::Search);
			}

			// Each touch's mass, its warm start, and each particle's touches.
			for (Touch &touch : state.Touches) {
				const TouchNow now = Measure(touch, Positions, state.Start, state);
				const float inverse = inverseOf(touch, now);
				const float unit = inverse > 0.0f ? 1.0f / (inverse * h2) : 0.0f;
				touch.Penalty = PENALTY_START * unit;
				touch.Error = std::max(0.0f, Measure(touch, state.Start, state.Start, state, true).Depth);
				const auto found = std::lower_bound(
					state.Kept.begin(),
					state.Kept.end(),
					KeyOf(touch),
					[](const Touch &kept, const auto &key) { return KeyOf(kept) < key; }
				);
				if (found != state.Kept.end() && KeyOf(*found) == KeyOf(touch)) {
					touch.Penalty = std::clamp(found->Penalty, touch.Penalty, CONTACT_MOST * unit);
					touch.Lambda = found->Lambda;
					touch.Pressed = found->Pressed;
					touch.Grip = found->Grip;
				}
			}
			state.ShapeTouches.resize(colliders.size());
			for (std::vector<uint32_t> &list : state.ShapeTouches)
				list.clear();
			for (uint32_t t = 0; t < state.Touches.size(); ++t)
				if (shoveWeightOf(state.Touches[t]) > 0.0f)
					state.ShapeTouches[state.Touches[t].Shape].push_back(t);
			state.TouchStart.assign(n + 1, 0);
			for (const Touch &touch : state.Touches)
				for (int k = 0; k < touch.Count; ++k)
					++state.TouchStart[touch.Particles[k] + 1];
			for (size_t i = 0; i < n; ++i)
				state.TouchStart[i + 1] += state.TouchStart[i];
			state.TouchItems.resize(state.TouchStart[n]);
			std::vector<uint32_t> fill(state.TouchStart.begin(), state.TouchStart.end() - 1);
			for (uint32_t t = 0; t < state.Touches.size(); ++t)
				for (int k = 0; k < state.Touches[t].Count; ++k)
					state.TouchItems[fill[state.Touches[t].Particles[k]]++] = t;
		};

		// Moves a particle to `to`, held within its bound of where contact
		// was last searched from. Returns whether the bound held it.
		auto bounded = [&](uint32_t i, const Vector3 &wanted) {
			const float bound = state.Bounds[i];
			const Vector3 away = wanted - state.Found[i];
			const float distance = ParticleLength(away);
			if (!(distance > bound)) return std::pair(wanted, false);
			return std::pair(state.Found[i] + away * (bound / distance), true);
		};

		// Walk toward the first guess, a bound at a time, searching again
		// whenever too many particles were held back.
		size_t free = 0;
		for (size_t i = 0; i < n; ++i)
			free += Weights[i] != 0.0f ? 1 : 0;
		const size_t tolerated = size_t(float(free) * RESEARCH_SHARE);
		predicting.reset();
		state.Clamped.assign(n, 0);
		for (int walk = 0; walk < GUESS_SEARCHES; ++walk) {
			search(guess);
			size_t held = 0;
			for (uint32_t i = 0; i < n; ++i) {
				if (Weights[i] == 0.0f) continue;
				const auto [placed, clamped] = bounded(i, guess[i]);
				Positions[i] = placed;
				held += clamped ? 1 : 0;
			}
			if (held <= tolerated) break;
		}

		// A link's (or tether's) force along it, or for a closed seam its
		// force vector, with `hold` of its starting error left for later
		// substeps (AVBD's stabilisation, so an error that was already there
		// is taken out over a few substeps instead of all at once as speed),
		// and the stiffness that force has.
		struct LinkForce {
			Vector3 Force;
			float Stiffness = 0.0f;
		};
		auto linkForce = [&](const Link &link, const Dual &dual, bool tether, float hold, const Vector3 &d) {
			LinkForce out;
			const float soft = dual.Soft;
			out.Stiffness = dual.Stiffness;
			if (link.Rest < 1e-6f) {
				out.Force = ((d - dual.Error * hold) * dual.Penalty + dual.Lambda) * soft;
				return out;
			}
			const float c = ParticleLength(d) - link.Rest - dual.Error.X * hold;
			if (tether) {
				out.Force.X = std::max(0.0f, dual.Penalty * c + dual.Lambda.X);
				out.Stiffness = out.Force.X > 0.0f ? dual.Penalty : 0.0f;
			} else {
				out.Force.X = (dual.Penalty * c + dual.Lambda.X) * soft;
			}
			return out;
		};

		// One Newton step for particle i on everything touching it.
		const bool shapes = !Volumes.empty() || !Clusters.empty() || !VolumeGroups.empty();
		if (shapes) ResetMultipliers();
		auto solve = [&](uint32_t i, float hold) {
			const Vector3 &x = Positions[i];
			const float inertia = 1.0f / (InverseMasses[i] * h2);
			Symmetric hessian;
			hessian.AddDiagonal(inertia);
			Vector3 force = (state.Inertia[i] - x) * inertia;
			const Vector3 movedHere = x - state.Start[i];
			const float damping = RAYLEIGH_SECONDS / h;
			// A link's damping a substep: a set `LinkDampings` adds its own
			// seconds to Rayleigh's.
			const bool damped = !LinkDampings.empty();
			auto dampingOf = [&](uint32_t l) {
				return damped ? (RAYLEIGH_SECONDS + LinkDampings[l]) / h : damping;
			};
			auto pull = [&](const Link &link, const Dual &dual, bool tether, float damping) {
				const uint32_t j = link.A == i ? link.B : link.A;
				// From A to B, the constraint's own direction.
				const Vector3 d = Positions[link.B] - Positions[link.A];
				const float sign = link.A == i ? 1.0f : -1.0f;
				const Vector3 relative = (Positions[j] - state.Start[j]) - movedHere;
				const LinkForce pulled = linkForce(link, dual, tether, hold, d);
				if (link.Rest < 1e-6f) {
					// C = xB - xA: A is pulled by +F, B by -F.
					force = force + pulled.Force * sign + relative * (damping * pulled.Stiffness);
					hessian.AddDiagonal(pulled.Stiffness * (1.0f + damping));
					return;
				}
				const float length = ParticleLength(d);
				if (length < 1e-9f || pulled.Stiffness <= 0.0f) return;
				// Toward the other end.
				const Vector3 along = d * (sign / length);
				const float tension = pulled.Force.X;
				force = force + along * (tension + damping * pulled.Stiffness * along.Dot(relative));
				hessian.AddOuter(along, pulled.Stiffness * (1.0f + damping));
				if (tension > 0.0f) hessian.AddAcross(along, tension / length);
			};
			// `pull` for four plain links at once, added in their order so the
			// sums come out as they would one at a time. Returns whether it
			// could: not when a link has no length to speak of.
			auto pullFour = [&](const LinkEnd *ends) {
				auto each = [&](auto &&value) {
					return Four::From(value(ends[0]), value(ends[1]), value(ends[2]), value(ends[3]));
				};
				auto dual = [&](const LinkEnd &end) -> const Dual & { return state.LinkDuals[end.Link]; };
				const Four px = each([&](const LinkEnd &end) { return Positions[end.Other].X; });
				const Four py = each([&](const LinkEnd &end) { return Positions[end.Other].Y; });
				const Four pz = each([&](const LinkEnd &end) { return Positions[end.Other].Z; });
				const Four dx = px - Four::Of(x.X), dy = py - Four::Of(x.Y), dz = pz - Four::Of(x.Z);
				const Four length = Four::Sqrt(dx * dx + dy * dy + dz * dz);
				const Four stiffness = each([&](const LinkEnd &end) { return dual(end).Stiffness; });
				float lengths[4], stiffnesses[4];
				length.Store(lengths);
				stiffness.Store(stiffnesses);
				for (int k = 0; k < 4; ++k)
					if (!(lengths[k] >= 1e-9f) || !(stiffnesses[k] > 0.0f)) return false;

				const Four rest = each([&](const LinkEnd &end) { return end.Rest; });
				const Four error = each([&](const LinkEnd &end) { return dual(end).Error.X; });
				const Four penalty = each([&](const LinkEnd &end) { return dual(end).Penalty; });
				const Four lambda = each([&](const LinkEnd &end) { return dual(end).Lambda.X; });
				const Four soft = each([&](const LinkEnd &end) { return dual(end).Soft; });
				const Four tension = (penalty * (length - rest - error * Four::Of(hold)) + lambda) * soft;

				// Toward the other end, and how fast it is going that way.
				const Four inverse = Four::Of(1.0f) / length;
				const Four nx = dx * inverse, ny = dy * inverse, nz = dz * inverse;
				const Four rx = px - each([&](const LinkEnd &end) { return state.Start[end.Other].X; }) -
								Four::Of(movedHere.X);
				const Four ry = py - each([&](const LinkEnd &end) { return state.Start[end.Other].Y; }) -
								Four::Of(movedHere.Y);
				const Four rz = pz - each([&](const LinkEnd &end) { return state.Start[end.Other].Z; }) -
								Four::Of(movedHere.Z);
				const Four lanes = damped ? each([&](const LinkEnd &end) { return dampingOf(end.Link); })
										  : Four::Of(damping);
				const Four along = tension + lanes * stiffness * (nx * rx + ny * ry + nz * rz);

				// Each link's force, then what AddOuter and AddAcross add to
				// the diagonal and to the rest of the Hessian.
				const Four none = Four::Of(0.0f);
				const Four outer = stiffness * (damped ? Four::Of(1.0f) + lanes : Four::Of(1.0f + damping));
				const Four across = Four::Max(tension, none) / length;
				const Four inward = none - across;
				Four pulls[4] = {nx * along, ny * along, nz * along, across};
				Four sides[4] = {outer * nx * nx, outer * ny * ny, outer * nz * nz, none};
				Four corners[4] = {outer * nx * ny, outer * nx * nz, outer * ny * nz, none};
				Four lessSides[4] = {inward * nx * nx, inward * ny * ny, inward * nz * nz, none};
				Four lessCorners[4] = {inward * nx * ny, inward * nx * nz, inward * ny * nz, none};
				for (Four *block : {pulls, sides, corners, lessSides, lessCorners})
					Four::Transpose(block[0], block[1], block[2], block[3]);
				float acrosses[4];
				across.Store(acrosses);
				Four sum = Four::From(force.X, force.Y, force.Z, 0.0f);
				Four side = Four::From(hessian.XX, hessian.YY, hessian.ZZ, 0.0f);
				Four corner = Four::From(hessian.XY, hessian.XZ, hessian.YZ, 0.0f);
				for (int k = 0; k < 4; ++k) {
					sum = sum + pulls[k];
					side = side + sides[k] + Four::Of(acrosses[k]) + lessSides[k];
					corner = corner + corners[k] + lessCorners[k];
				}
				float out[4];
				sum.Store(out);
				force = Vector3(out[0], out[1], out[2]);
				side.Store(out);
				hessian.XX = out[0], hessian.YY = out[1], hessian.ZZ = out[2];
				corner.Store(out);
				hessian.XY = out[0], hessian.XZ = out[1], hessian.YZ = out[2];
				return true;
			};
			const LinkEnd *end = state.LinkEnds.data() + state.LinkStart[i];
			const LinkEnd *const last = state.LinkEnds.data() + state.LinkStart[i + 1];
			while (end < last) {
				if (last - end >= 4 && end[0].Plain && end[1].Plain && end[2].Plain && end[3].Plain &&
					pullFour(end)) {
					end += 4;
					continue;
				}
				const Link &link = Links[end->Link];
				if (!link.Torn)
					pull(
						link, state.LinkDuals[end->Link], link.Kind == LinkKind::Tether, dampingOf(end->Link)
					);
				++end;
			}
			// An elastic cap past its knee: a spring of its own that only
			// pulls, an energy beside the link's dual, so it stores what it
			// takes as XPBD's does.
			if (!LinkCaps.empty()) [[unlikely]]
				for (const LinkEnd *at = state.LinkEnds.data() + state.LinkStart[i]; at < last; ++at) {
					const LinkCap &cap = LinkCaps[at->Link];
					if (!(cap.Knee > 0.0f) || Links[at->Link].Torn) continue;
					const Vector3 d = Positions[at->Other] - x;
					const float length = ParticleLength(d);
					if (length <= cap.Knee || length < 1e-9f) continue;
					const float stiffness = 1.0f / cap.Compliance;
					const Vector3 along = d / length;
					const float tension = stiffness * (length - cap.Knee);
					force = force + along * tension;
					hessian.AddOuter(along, stiffness);
					hessian.AddAcross(along, tension / length);
				}
			for (uint32_t k = state.TetherStart[i]; k < state.TetherStart[i + 1]; ++k) {
				const uint32_t l = state.TetherItems[k];
				pull(Tethers[l], state.TetherDuals[l], true, damping);
			}
			for (uint32_t k = state.AnchorStart[i]; k < state.AnchorStart[i + 1]; ++k) {
				const uint32_t a = state.AnchorItems[k];
				force = force + (state.AnchorTargets[a] - x) * state.AnchorStiffness[a];
				hessian.AddDiagonal(state.AnchorStiffness[a]);
			}
			for (uint32_t k = state.TouchStart[i]; k < state.TouchStart[i + 1]; ++k) {
				const Touch &touch = state.Touches[state.TouchItems[k]];
				const TouchNow now = Measure(touch, Positions, state.Start, state);
				const float pressure =
					std::max(0.0f, touch.Penalty * (now.Depth - touch.Error * hold) + touch.Lambda);
				if (pressure <= 0.0f) continue;
				int slot = 0;
				while (slot + 1 < touch.Count && touch.Particles[slot] != i)
					++slot;
				const float share = now.Shares[slot];
				// Against a fixed shape, a pushable one does not press it in
				// further: the pushable shape takes that part whole.
				const Vector3 normal =
					shoveWeightOf(touch) > 0.0f ? now.Normal - Held(i, now.Normal) : now.Normal;
				force = force + normal * (pressure * share);
				hessian.AddOuter(normal, touch.Penalty * share * share);
				float grip = 0.0f;
				const Vector3 friction = FrictionOf(touch, now, rubbing(touch, pressure), grip);
				if (grip > 0.0f) {
					force = force - friction * share;
					hessian.AddAcross(now.Normal, grip * share * share);
				}
			}
			return bounded(i, x + SolveSymmetric(hessian, force));
		};

		// After an iteration: AVBD's dual step for every link, tether and
		// contact, and each one's penalty grown by the error it has left.
		auto update = [&]() {
			const PhaseTimer timer(Profile, StepPhase::Duals);
			auto step = [&](const Link &link, Dual &dual, bool tether) {
				const float unit = dual.Unit;
				const Vector3 d = Positions[link.B] - Positions[link.A];
				const LinkForce pulled = linkForce(link, dual, tether, STABILISATION, d);
				dual.Lambda = pulled.Force;
				float error = 0.0f;
				if (link.Rest < 1e-6f) {
					error = ParticleLength(d - dual.Lambda * dual.Compliance) /
							std::max(ParticleLength(RestPositions[link.B] - RestPositions[link.A]), 1e-3f);
				} else {
					if (tether && pulled.Force.X <= 0.0f) return;
					// Off from where its compliance would have it for this force.
					error =
						std::abs(ParticleLength(d) - link.Rest - dual.Lambda.X * dual.Compliance) / link.Rest;
				}
				dual.Penalty = std::min(dual.Penalty + PENALTY_GROWTH * unit * error, PENALTY_MOST * unit);
				dual.Soften();
			};
			// `step` for the four plain links from `l`.
			auto stepFour = [&](size_t l) {
				const Link *links = &Links[l];
				Dual *duals = &state.LinkDuals[l];
				auto each = [&](auto &&value) { return Four::From(value(0), value(1), value(2), value(3)); };
				auto apart = [&](int k) { return Positions[links[k].B] - Positions[links[k].A]; };
				const Vector3 d[4] = {apart(0), apart(1), apart(2), apart(3)};
				const Four dx = each([&](int k) { return d[k].X; });
				const Four dy = each([&](int k) { return d[k].Y; });
				const Four dz = each([&](int k) { return d[k].Z; });
				const Four rest = each([&](int k) { return links[k].Rest; });
				const Four compliance = each([&](int k) { return duals[k].Compliance; });
				const Four unit = each([&](int k) { return duals[k].Unit; });
				const Four penalty = each([&](int k) { return duals[k].Penalty; });
				const Four past = Four::Sqrt(dx * dx + dy * dy + dz * dz) - rest;
				const Four held = each([&](int k) { return duals[k].Error.X; }) * Four::Of(STABILISATION);
				const Four lambda =
					(penalty * (past - held) + each([&](int k) { return duals[k].Lambda.X; })) *
					each([&](int k) { return duals[k].Soft; });
				const Four error = Four::Abs(past - lambda * compliance) / rest;
				const Four grown = Four::Min(
					penalty + Four::Of(PENALTY_GROWTH) * unit * error, Four::Of(PENALTY_MOST) * unit
				);
				const Four one = Four::Of(1.0f);
				const Four soft = one / (one + grown * compliance);
				float lambdas[4], penalties[4], softs[4], stiffnesses[4];
				lambda.Store(lambdas);
				grown.Store(penalties);
				soft.Store(softs);
				(grown * soft).Store(stiffnesses);
				for (int k = 0; k < 4; ++k) {
					duals[k].Lambda = Vector3(lambdas[k], 0.0f, 0.0f);
					duals[k].Penalty = penalties[k];
					duals[k].Soft = softs[k];
					duals[k].Stiffness = stiffnesses[k];
				}
			};
			for (size_t l = 0; l < Links.size();) {
				if (l + 4 <= Links.size() && IsPlain(Links[l]) && IsPlain(Links[l + 1]) &&
					IsPlain(Links[l + 2]) && IsPlain(Links[l + 3])) {
					if (!(sleeps(Links[l]) && sleeps(Links[l + 1]) && sleeps(Links[l + 2]) &&
						  sleeps(Links[l + 3])))
						stepFour(l);
					l += 4;
					continue;
				}
				if (!Links[l].Torn && !sleeps(Links[l]))
					step(Links[l], state.LinkDuals[l], Links[l].Kind == LinkKind::Tether);
				++l;
			}
			for (size_t l = 0; l < Tethers.size(); ++l)
				step(Tethers[l], state.TetherDuals[l], true);
			for (Touch &touch : state.Touches) {
				const TouchNow now = Measure(touch, Positions, state.Start, state);
				touch.Lambda =
					std::max(0.0f, touch.Penalty * (now.Depth - touch.Error * STABILISATION) + touch.Lambda);
				if (touch.Lambda <= 0.0f) {
					touch.Grip = Vector3();
					continue;
				}
				float grip = 0.0f;
				touch.Grip = FrictionOf(touch, now, rubbing(touch, touch.Lambda), grip);
				// A particle a fixed shape presses rests against it.
				if (touch.Kind == TouchKind::Shape && shoveWeightOf(touch) == 0.0f)
					Grounds[touch.Particles[0]] = now.Normal;
				const float inverse = inverseOf(touch, now);
				if (inverse <= 0.0f) continue;
				const float unit = 1.0f / (inverse * h2);
				const float error = std::abs(now.Depth) / std::max(touch.Offset, 1e-4f);
				touch.Penalty = std::min(touch.Penalty + CONTACT_GROWTH * unit * error, CONTACT_MOST * unit);
			}
		};

		// Every colour once, each particle of a colour writing its own slot and
		// positions committed only once the whole colour is done.
		state.Next.resize(n);
		auto sweep = [&](float hold) {
			const PhaseTimer timer(Profile, StepPhase::Solve);
			for (size_t colour = 0; colour + 1 < state.ColourStart.size(); ++colour) {
				const uint32_t first = state.ColourStart[colour];
				const size_t count = state.ColourStart[colour + 1] - first;
				parallel::Jobs::For(
					count,
					COLOUR_GRAIN,
					[&](size_t begin, size_t end) {
						for (size_t k = begin; k < end; ++k) {
							const uint32_t i = state.ColourItems[first + k];
							if (Weights[i] == 0.0f) {
								state.Next[first + k] = Positions[i];
								continue;
							}
							const auto [placed, clamped] = solve(i, hold);
							state.Next[first + k] = placed;
							state.Clamped[i] = clamped ? 1 : 0;
						}
					},
					COLOUR_MINIMUM
				);
				for (size_t k = 0; k < count; ++k)
					Positions[state.ColourItems[first + k]] = state.Next[first + k];
			}
		};

		// The same for the turn of one that turns, on its inertia (toward
		// `TurnAims`) and what every contact's force does about its centre.
		auto turnShape = [&](size_t c, float hold) {
			detail::FrameMath frame = state.ShapeEnd[c];
			const Vector3 inverse = detail::InverseInertia(colliders[c]);
			const Vector3 own = frame.VectorToObjectSpace(
				state.TurnAims[c] - TurnBetween(state.StartTurns[c], ColliderTurns[c])
			);
			Symmetric hessian;
			Vector3 moment;
			const float inertias[3] = {
				1.0f / (inverse.X * h2), 1.0f / (inverse.Y * h2), 1.0f / (inverse.Z * h2)
			};
			const Vector3 axes[3] = {
				frame.VectorToWorldSpace(Vector3(1, 0, 0)),
				frame.VectorToWorldSpace(Vector3(0, 1, 0)),
				frame.VectorToWorldSpace(Vector3(0, 0, 1))
			};
			const float left[3] = {own.X, own.Y, own.Z};
			for (int k = 0; k < 3; ++k) {
				hessian.AddOuter(axes[k], inertias[k]);
				moment = moment + axes[k] * (inertias[k] * left[k]);
			}
			for (const uint32_t t : state.ShapeTouches[c]) {
				const Touch &touch = state.Touches[t];
				const TouchNow now = Measure(touch, Positions, state.Start, state);
				const float pressure =
					std::max(0.0f, touch.Penalty * (now.Depth - touch.Error * hold) + touch.Lambda);
				if (pressure <= 0.0f) continue;
				const Vector3 arm = frame.VectorToWorldSpace(touch.Point), lever = arm.Cross(now.Normal);
				moment = moment - lever * pressure;
				hessian.AddOuter(lever, touch.Penalty);
				float grip = 0.0f;
				const Vector3 friction = FrictionOf(touch, now, rubbing(touch, pressure), grip);
				if (grip > 0.0f) {
					moment = moment + arm.Cross(friction);
					// [arm] (I - n n^T) [arm]^T.
					hessian.AddDiagonal(grip * arm.MagnitudeSquared());
					hessian.AddOuter(arm, -grip);
					hessian.AddOuter(lever, -grip);
				}
			}
			TurnShape(c, colliders[c], frame, SolveSymmetric(hessian, moment));
			state.ShapeEnd[c] = frame;
		};

		// One Newton step for each shape with a mass on its inertia (toward
		// `ShoveAims`) and every contact pressing it, each the opposite of what
		// it gives its particles.
		auto pushShapes = [&](float hold) {
			const PhaseTimer timer(Profile, StepPhase::Pushed);
			for (size_t c = 0; c < colliders.size(); ++c) {
				if (colliders[c].Mass <= 0.0f) continue;
				const float inertia = colliders[c].Mass / h2;
				Symmetric hessian;
				hessian.AddDiagonal(inertia);
				Vector3 force = (state.ShoveAims[c] - state.Shoves[c]) * inertia;
				for (const uint32_t t : state.ShapeTouches[c]) {
					const Touch &touch = state.Touches[t];
					const TouchNow now = Measure(touch, Positions, state.Start, state);
					const float pressure =
						std::max(0.0f, touch.Penalty * (now.Depth - touch.Error * hold) + touch.Lambda);
					if (pressure <= 0.0f) continue;
					force = force - now.Normal * pressure;
					hessian.AddOuter(now.Normal, touch.Penalty);
					float grip = 0.0f;
					const Vector3 friction = FrictionOf(touch, now, rubbing(touch, pressure), grip);
					if (grip > 0.0f) {
						force = force + friction;
						hessian.AddAcross(now.Normal, grip);
					}
				}
				state.Shoves[c] = state.Shoves[c] + SolveSymmetric(hessian, force);
				if (colliders[c].Turns) turnShape(c, hold);
			}
		};

		const int iterations = std::clamp(settings.Iterations, 1, 64);
		for (int iteration = 0; iteration < iterations; ++iteration) {
			sweep(STABILISATION);
			pushShapes(STABILISATION);
			update();
			if (shapes) ProjectShapes(h2);
			if (iteration + 1 < iterations) {
				size_t held = 0;
				for (size_t i = 0; i < n; ++i)
					held += state.Clamped[i];
				if (held > tolerated) {
					search(Positions);
					std::fill(state.Clamped.begin(), state.Clamped.end(), 0);
				}
			}
		}
		// AVBD's post-stabilisation: one more sweep that takes out the error
		// the stabilisation held back, as position only, so it never becomes
		// speed.
		{
			state.Solved = Positions;
			sweep(0.0f);
			for (size_t i = 0; i < n; ++i)
				Previous[i] = Previous[i] + (Positions[i] - state.Solved[i]);
		}

		// A pin ends the substep on its target, having come from where its
		// target was at the substep's start.
		for (const Anchor &anchor : Anchors) {
			if (anchor.Particle >= n || anchor.Strength < 1.0f) continue;
			Positions[anchor.Particle] = targetAt(anchor, to);
			Previous[anchor.Particle] = targetAt(anchor, from);
		}
		if (Profile != nullptr) [[unlikely]]
			Profile->Counts.Touches += state.Touches.size();
		// What is pressing a shape or a plane is touching it.
		for (const Touch &touch : state.Touches) {
			if (touch.Kind != TouchKind::Shape && touch.Kind != TouchKind::Plane &&
				touch.Kind != TouchKind::Link && touch.Kind != TouchKind::Face)
				continue;
			if (touch.Lambda <= 0.0f) continue;
			for (int k = 0; k < touch.Count; ++k)
				Touching[touch.Particles[k]] = 1;
		}
		// The backstop: a particle the solve left inside a shape itself (not
		// only its thickness) goes out the nearest way.
		for (size_t c = 0; c < colliders.size(); ++c) {
			const detail::FrameMath &end = state.ShapeEnd[c];
			const Vector3 shove = state.Shoves[c];
			// Its reach, with room for rounding.
			const float reach =
				detail::ShapeReach(colliders[c].Shape, colliders[c].Size, thickness) * 1.01f + 1e-3f;
			for (uint32_t i = 0; i < n; ++i) {
				if (Weights[i] == 0.0f || !collides(i)) continue;
				if (((Positions[i] - shove) - end.Position).MagnitudeSquared() > reach * reach) continue;
				Vector3 surface, normal;
				float depth = 0.0f;
				ClosestLocal(
					colliders[c].Shape,
					colliders[c].Size,
					end.PointToObjectSpace(Positions[i] - shove),
					surface,
					normal,
					depth
				);
				if (depth <= 0.0f) continue;
				Positions[i] = end.PointToWorldSpace(surface + normal * thickness) + shove;
				Touching[i] = 1;
			}
		}
		// What the contacts moved each shape with a mass.
		for (size_t c = 0; c < colliders.size() && c < ColliderShoves.size(); ++c)
			ColliderShoves[c] = state.Shoves[c];
	}
}
