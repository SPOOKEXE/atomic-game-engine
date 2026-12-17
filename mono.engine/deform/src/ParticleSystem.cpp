// See `engine/deform/ParticleSystem.hpp`.

#include "Descent.hpp"
#include "LinkBatches.hpp"
#include "LinkSearch.hpp"
#include "NearLists.hpp"
#include "ParticleGeometry.hpp"
#include "StepProfile.hpp"

#include <engine/core/math/Segments.hpp>
#include <engine/deform/ParticleSystem.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <optional>
#include <queue>
#include <utility>

namespace engine::deform {

	namespace {
		namespace segments = core::math::segments;
		using detail::BoxDistance;
		using detail::BoxDistanceFloor;
		using detail::ClosestLocal;
		using detail::ContactShares;
		using detail::Enter;
		using detail::FaceCrossing;
		using detail::FacePoints;
		using detail::FrameMath;
		using detail::LevelBeyond;
		using detail::LinkSearch;
		using detail::NearestAlong;
		using detail::NearPoints;
		using detail::ParticleLength;
		using detail::ParticleLerp;
		using detail::PathClear;
		using detail::PhaseTimer;
		using detail::PrismTest;
		using detail::SegmentBeyond;
		using detail::ShapeReach;
		using detail::ShapeWeightAt;
		using detail::ShareContact;
		using detail::SixVolume;
		using detail::StepPhase;
		using detail::TurnedSegmentBeyond;

		// A box around every particle, for the link and face passes to skip a
		// shape that no link or face comes near: refitted after a shape moves
		// particles.
		struct ParticleBox {
			Vector3 Low, High;
			// The furthest any corner is from the origin on an axis.
			float Reach = 0.0f;

			void Fit(std::span<const Vector3> points) {
				if (points.empty()) return;
				Low = High = points[0];
				for (const Vector3 &p : points) {
					Low = Vector3(std::min(Low.X, p.X), std::min(Low.Y, p.Y), std::min(Low.Z, p.Z));
					High = Vector3(std::max(High.X, p.X), std::max(High.Y, p.Y), std::max(High.Z, p.Z));
				}
				Reach = std::max(
					{std::abs(Low.X),
					 std::abs(Low.Y),
					 std::abs(Low.Z),
					 std::abs(High.X),
					 std::abs(High.Y),
					 std::abs(High.Z)}
				);
			}

			// Whether every particle is further than `clear` from `centre`, by
			// more than a pass could round off a distance it measures in the
			// shape's frame. A NaN particle never counts as far.
			bool Beyond(const Vector3 &centre, float clear) const {
				const float dx = std::max({Low.X - centre.X, 0.0f, centre.X - High.X});
				const float dy = std::max({Low.Y - centre.Y, 0.0f, centre.Y - High.Y});
				const float dz = std::max({Low.Z - centre.Z, 0.0f, centre.Z - High.Z});
				const float margin =
					1e-4f * (Reach + std::max({std::abs(centre.X), std::abs(centre.Y), std::abs(centre.Z)}) +
							 std::abs(clear)) +
					1e-6f;
				const float far = clear + margin;
				return far >= 0.0f && dx * dx + dy * dy + dz * dz > far * far;
			}

			// Whether every particle, taken into `frame` less `shove`, lies past
			// one face of the box of half size `half` grown by `clear` (all on
			// the same side), by more than the box link pass rounds off a
			// distance. The box's corners are taken into the frame; every
			// particle lies within theirs.
			bool Past(const FrameMath &frame, const Vector3 &shove, const Vector3 &half, float clear) const {
				Vector3 low, high;
				for (int k = 0; k < 8; ++k) {
					const Vector3 corner(
						k & 1 ? High.X : Low.X, k & 2 ? High.Y : Low.Y, k & 4 ? High.Z : Low.Z
					);
					const Vector3 p = frame.PointToObjectSpace(corner - shove);
					low = k == 0 ? p
								 : Vector3(std::min(low.X, p.X), std::min(low.Y, p.Y), std::min(low.Z, p.Z));
					high = k == 0
							   ? p
							   : Vector3(std::max(high.X, p.X), std::max(high.Y, p.Y), std::max(high.Z, p.Z));
				}
				const float far = std::max(
					{std::abs(low.X),
					 std::abs(low.Y),
					 std::abs(low.Z),
					 std::abs(high.X),
					 std::abs(high.Y),
					 std::abs(high.Z)}
				);
				const float size =
					std::max({std::abs(half.X), std::abs(half.Y), std::abs(half.Z)}) + std::abs(clear);
				const float margin = 2e-4f * (far + size) + 2e-6f;
				auto past = [&](float l, float h, float face) {
					const float edge = std::abs(face) + clear + margin;
					return l > edge || h < -edge;
				};
				return clear >= 0.0f && (past(low.X, high.X, half.X) || past(low.Y, high.Y, half.Y) ||
										 past(low.Z, high.Z, half.Z));
			}
		};

		// Where in the ascending `list` the first entry past `index` is.
		size_t After(const std::vector<uint32_t> &list, uint32_t index) {
			return size_t(std::upper_bound(list.begin(), list.end(), index) - list.begin());
		}

		// The point of a box or sphere nearest `point`, in its frame.
		Vector3 NearestOn(const Collider &collider, const Vector3 &point) {
			const Vector3 &h = collider.Size;
			if (collider.Shape == ColliderShape::Sphere)
				return point * (h.X / std::max(ParticleLength(point), 1e-9f));
			return Vector3(
				std::clamp(point.X, -h.X, h.X), std::clamp(point.Y, -h.Y, h.Y), std::clamp(point.Z, -h.Z, h.Z)
			);
		}

		// Moves `position` back by its slide `s` under Coulomb friction: all
		// of it while the slide is under `mu` times the push `d` (static), the
		// share `mu d / |s|` otherwise (kinetic).
		Vector3 Rub(const Vector3 &position, const Vector3 &s, float push, float mu) {
			const float slide = ParticleLength(s);
			if (slide < 1e-12f || mu <= 0.0f || push <= 0.0f) return position;
			return position - s * std::min(mu * push / slide, 1.0f);
		}

		bool Holds(const Link &link) {
			return !link.Torn && (link.Kind == LinkKind::Stretch || link.Kind == LinkKind::Shear ||
								  link.Kind == LinkKind::Seam);
		}
	}

	void ExtractRotation(const glm::mat3 &fit, glm::quat &rotation, int iterations) {
		for (int i = 0; i < iterations; ++i) {
			const glm::mat3 r = glm::mat3_cast(rotation);
			const glm::vec3 turn =
				glm::cross(r[0], fit[0]) + glm::cross(r[1], fit[1]) + glm::cross(r[2], fit[2]);
			const float scale =
				std::abs(glm::dot(r[0], fit[0]) + glm::dot(r[1], fit[1]) + glm::dot(r[2], fit[2])) + 1e-9f;
			const glm::vec3 omega = turn / scale;
			const float angle = glm::length(omega);
			if (angle < 1e-9f) break;
			rotation = glm::normalize(glm::angleAxis(angle, omega / angle) * rotation);
		}
	}

	CFrame Between(const CFrame &a, const CFrame &b, float t) {
		if (t <= 0.0f) return a;
		if (t >= 1.0f) return b;
		glm::quat qa = a.Rotation(), qb = b.Rotation();
		if (glm::dot(qa, qb) < 0.0f) qb = -qb;
		return CFrame(ParticleLerp(a.Position, b.Position, t), glm::normalize(glm::slerp(qa, qb, t)));
	}

	ParticleSystem::ParticleSystem() = default;
	ParticleSystem::~ParticleSystem() = default;
	ParticleSystem::ParticleSystem(ParticleSystem &&) noexcept = default;
	ParticleSystem &ParticleSystem::operator=(ParticleSystem &&) noexcept = default;

	uint32_t ParticleSystem::AddParticle(const Vector3 &position, float inverseMass) {
		Positions.push_back(position);
		Previous.push_back(position);
		RestPositions.push_back(position);
		InverseMasses.push_back(std::max(0.0f, inverseMass));
		return uint32_t(Positions.size() - 1);
	}

	void ParticleSystem::Connect(uint32_t a, uint32_t b, float compliance, LinkKind kind) {
		Links.push_back({a, b, ParticleLength(Positions[b] - Positions[a]), compliance, kind});
	}

	void ParticleSystem::Translate(const Vector3 &offset) {
		for (size_t i = 0; i < Positions.size(); ++i) {
			Positions[i] = Positions[i] + offset;
			Previous[i] = Previous[i] + offset;
		}
		for (Anchor &anchor : Anchors) {
			anchor.Target = anchor.Target + offset;
			if (anchor.From) *anchor.From = *anchor.From + offset;
		}
	}

	void ParticleSystem::Tether(std::span<const uint32_t> held, float slack, bool alongLinks) {
		TetherHeld.assign(held.begin(), held.end());
		TetherSlack = std::max(0.0f, slack);
		TetherAlongLinks = alongLinks;
		Retether();
	}

	void ParticleSystem::Retether() {
		Tethers.clear();
		TetherLambdas.clear();
		const size_t n = Positions.size();
		if (TetherHeld.empty() || n == 0) return;

		// Whole links as an adjacency list, in link order so ties resolve the
		// same way every build.
		std::vector<uint32_t> start(n + 1, 0);
		for (const Link &link : Links)
			if (Holds(link)) {
				++start[link.A + 1];
				++start[link.B + 1];
			}
		for (size_t i = 0; i < n; ++i)
			start[i + 1] += start[i];
		std::vector<std::pair<uint32_t, float>> edges(start[n]);
		std::vector<uint32_t> fill(start.begin(), start.end() - 1);
		for (const Link &link : Links)
			if (Holds(link)) {
				edges[fill[link.A]++] = {link.B, link.Rest};
				edges[fill[link.B]++] = {link.A, link.Rest};
			}

		// Multi-source Dijkstra from every held particle over rest lengths.
		std::vector<float> distance(n, INFINITY);
		std::vector<uint32_t> source(n, UINT32_MAX);
		using Entry = std::pair<float, uint32_t>;
		std::priority_queue<Entry, std::vector<Entry>, std::greater<Entry>> open;
		for (const uint32_t h : TetherHeld) {
			if (h >= n) continue;
			distance[h] = 0.0f;
			source[h] = h;
			open.push({0.0f, h});
		}
		while (!open.empty()) {
			const auto [d, i] = open.top();
			open.pop();
			if (d > distance[i]) continue;
			for (uint32_t e = start[i]; e < start[i + 1]; ++e) {
				const auto [j, rest] = edges[e];
				const float next = d + rest;
				if (next < distance[j] || (next == distance[j] && source[i] < source[j])) {
					distance[j] = next;
					source[j] = source[i];
					open.push({next, j});
				}
			}
		}

		std::vector<uint8_t> isHeld(n, 0);
		for (const uint32_t h : TetherHeld)
			if (h < n) isHeld[h] = 1;
		for (uint32_t i = 0; i < n; ++i) {
			if (isHeld[i] || source[i] == UINT32_MAX || InverseMasses[i] == 0.0f) continue;
			const float rest =
				TetherAlongLinks ? distance[i] : ParticleLength(RestPositions[i] - RestPositions[source[i]]);
			if (!(rest > 1e-6f)) continue;
			Tethers.push_back({source[i], i, rest * (1.0f + TetherSlack), 0.0f, LinkKind::Tether});
		}
	}

	void ClosestOnCollider(
		const Collider &collider, const Vector3 &point, Vector3 &surface, Vector3 &normal, float &depth
	) {
		const CFrame &frame = collider.Frame;
		ClosestLocal(collider.Shape, collider.Size, frame.PointToObjectSpace(point), surface, normal, depth);
		surface = frame.PointToWorldSpace(surface);
		normal = frame.VectorToWorldSpace(normal);
	}

	size_t ParticleSystem::Step(
		float dt,
		const Settings &settings,
		std::span<const Collider> colliders,
		const SubstepHook &after,
		const PlaneSource &planes
	) {
		if (!(dt > 0.0f) || Positions.empty()) return 0;
		const int substeps = std::clamp(settings.Substeps, 1, 64);
		const float h = dt / float(substeps);
		std::optional<PhaseTimer> readying(std::in_place, Profile, StepPhase::Predict);

		Touching.assign(Positions.size(), 0);
		ColliderImpulses.assign(colliders.size(), Vector3());
		ColliderShoves.assign(colliders.size(), Vector3());
		ColliderTurns.assign(colliders.size(), glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
		ColliderSpins.assign(colliders.size(), Vector3());
		Grounds.assign(Positions.size(), Vector3());
		MarkWholeFaces();
		if (!Near) Near = std::make_unique<detail::NearLists>();
		const uint64_t listsBefore = Near->Builds;
		Near->Reset(*this, colliders.size(), settings.EdgeCollision, settings.Solver == SolverKind::VBD);

		if (!Order) Order = std::make_unique<detail::LinkOrder>();
		if (settings.Solver != SolverKind::VBD) {
			Order->Links.Follow(Links, false);
			Order->Tethers.Follow(Tethers, false);
		}
		if (settings.StretchLimit > 0.0f) Order->Limited.Follow(Links, true);

		// A shape that jumped further than the sweep limit is where it landed
		// for the whole step.
		std::vector<Collider> moving(colliders.begin(), colliders.end());
		for (Collider &c : moving) {
			if (c.From && ParticleLength(c.Frame.Position - c.From->Position) > settings.SweepLimit)
				c.From.reset();
			c.Turns = c.Turns && detail::InverseInertia(c).X > 0.0f;
		}

		readying.reset();
		for (int s = 0; s < substeps; ++s) {
			SubstepShoves = ColliderShoves;
			SubstepTurns = ColliderTurns;
			const float from = float(s) / float(substeps), to = float(s + 1) / float(substeps);
			if (settings.Solver == SolverKind::VBD)
				SubstepDescent(h, settings, moving, from, to, planes);
			else
				Substep(h, settings, moving, from, to);
			if (settings.StretchLimit > 0.0f) HoldLimits(settings, moving, from, to);
			if (after) {
				const PhaseTimer timer(Profile, StepPhase::After);
				after(h, from, to);
			}
		}
		if (Profile != nullptr) [[unlikely]] {
			Profile->Counts.Substeps += uint64_t(substeps);
			Profile->Counts.ListsMade += Near->Builds - listsBefore;
		}

		// What the contacts moved each pushable shape, as momentum over the step.
		for (size_t c = 0; c < colliders.size(); ++c)
			if (colliders[c].Mass > 0.0f) {
				ColliderImpulses[c] = ColliderShoves[c] * (colliders[c].Mass / dt);
				ColliderSpins[c] = ColliderSpins[c] / dt;
			}

		size_t torn = 0;
		if (settings.TearStretch > 1.0f) {
			for (Link &link : Links) {
				if (link.Torn || (link.Kind != LinkKind::Stretch && link.Kind != LinkKind::Seam)) continue;
				if (ParticleLength(Positions[link.B] - Positions[link.A]) >
					link.Rest * settings.TearStretch) {
					link.Torn = true;
					++torn;
				}
			}
		}
		if (torn > 0 && !TetherHeld.empty()) Retether();
		return torn;
	}

	void ParticleSystem::Substep(
		float h, const Settings &settings, std::span<const Collider> colliders, float from, float to
	) {
		std::optional<PhaseTimer> predicting(std::in_place, Profile, StepPhase::Predict);
		const size_t n = Positions.size();
		const float keep = std::pow(std::clamp(settings.Damping, 0.0f, 1.0f), h);
		const float drag = 1.0f - std::exp(-std::max(0.0f, settings.WindDrag) * h);
		const Vector3 gravity = settings.Gravity * (h * h);
		auto targetAt = [](const Anchor &anchor, float t) {
			return anchor.From ? ParticleLerp(*anchor.From, anchor.Target, t) : anchor.Target;
		};

		// Predict.
		for (size_t i = 0; i < n; ++i) {
			if (InverseMasses[i] == 0.0f) {
				Previous[i] = Positions[i];
				continue;
			}
			Vector3 velocity = (Positions[i] - Previous[i]) * keep;
			velocity = velocity + (settings.Wind * h - velocity) * drag;
			if (settings.MaxSpeed > 0.0f) {
				const float most = settings.MaxSpeed * h, length = ParticleLength(velocity);
				if (length > most) velocity = velocity * (most / length);
			}
			Previous[i] = Positions[i];
			Positions[i] = Positions[i] + velocity + gravity;
			if (i < Accelerations.size()) Positions[i] = Positions[i] + Accelerations[i] * (h * h);
		}

		// Pinned particles go on their targets first and weigh nothing to the
		// constraints, so links pull the cloth toward a pin instead of the pin
		// toward the cloth.
		Weights.assign(InverseMasses.begin(), InverseMasses.end());
		for (const Anchor &anchor : Anchors) {
			if (anchor.Particle >= n || anchor.Strength < 1.0f) continue;
			Positions[anchor.Particle] = targetAt(anchor, to);
			Weights[anchor.Particle] = 0.0f;
		}
		if (settings.PullFirst)
			for (const Anchor &anchor : Anchors) {
				if (anchor.Particle >= n || anchor.Strength >= 1.0f) continue;
				Vector3 &p = Positions[anchor.Particle];
				p = p + (targetAt(anchor, to) - p) * std::clamp(anchor.Strength, 0.0f, 1.0f);
			}

		const float h2 = h * h;
		Pushes.assign(n * colliders.size(), 0.0f);
		ResetMultipliers();
		Order->LinksReady = Order->Links.Ready(Weights);
		Order->TethersReady = Order->Tethers.Ready(Weights);
		if (Order->LinksReady) Order->Links.Begin(h2);
		if (Order->TethersReady) Order->Tethers.Begin(h2);
		predicting.reset();
		for (int iteration = 0; iteration < std::clamp(settings.Iterations, 1, 64); ++iteration) {
			PullLinks(h2);
			ProjectShapes(h2);
			// Contact with shapes inside each iteration, so links and the
			// friction that holds cloth on a bar settle together instead of the
			// last pass undoing the other. Links against shapes first, so the
			// particles' own test has the last word.
			if (settings.EdgeCollision) {
				CollideFaces(settings, colliders, from, to);
				CollideEdges(settings, colliders, from, to);
			}
			Collide(settings, colliders, from, to, iteration + 1 == std::clamp(settings.Iterations, 1, 64));
		}

		// Contact has had the last word in the loop; a held region volume gets
		// it back with what contact now holds fixed, so a press bulges round
		// itself every substep rather than losing what contact pushed away.
		if (!VolumeGroups.empty()) SolveVolumeGroups(h2);

		// Anchors after links too: a partial pull acts on the solved position,
		// and a pin ends the substep exactly on its target, having come from
		// where its target was at the substep's start (so a released pin keeps
		// its target's speed and no other).
		for (const Anchor &anchor : Anchors) {
			if (anchor.Particle >= n || (settings.PullFirst && anchor.Strength < 1.0f)) continue;
			const float strength = std::clamp(anchor.Strength, 0.0f, 1.0f);
			Vector3 &p = Positions[anchor.Particle];
			p = p + (targetAt(anchor, to) - p) * strength;
			if (strength >= 1.0f) Previous[anchor.Particle] = targetAt(anchor, from);
		}

		// A partial pull may have drawn a particle into a shape.
		if (!settings.PullFirst &&
			std::any_of(Anchors.begin(), Anchors.end(), [](const Anchor &a) { return a.Strength < 1.0f; }))
			Collide(settings, colliders, from, to, true);
		if (settings.SelfCollision) CollideSelf(settings.Thickness, settings.Friction);
	}

	void ParticleSystem::PullLinks(float h2) {
		// Four at a time where the order allows it, else one after another: the
		// same answer either way.
		std::optional<PhaseTimer> pulling(std::in_place, Profile, StepPhase::Links);
		std::vector<detail::Place4> &places = Order->Places;
		const bool together = Order->LinksReady, tethered = Order->TethersReady && !Tethers.empty();
		if (together) {
			detail::ToPlaces(Positions, places);
			Order->Links.Pull(places);
		} else {
			for (size_t l = 0; l < Links.size(); ++l) {
				const Link &link = Links[l];
				if (link.Torn) continue;
				const float wa = Weights[link.A], wb = Weights[link.B];
				const float w = wa + wb;
				if (w == 0.0f) continue;
				const Vector3 d = Positions[link.B] - Positions[link.A];
				const float length = ParticleLength(d);
				if (length < 1e-9f) continue;
				const float c = length - link.Rest;
				const float alpha = link.Compliance / h2;
				float &lambda = LinkLambdas[l];
				float dl = (-c - alpha * lambda) / (w + alpha);
				if (link.Kind == LinkKind::Tether) {
					// Only pulls: the multiplier never pushes the ends apart.
					const float total = std::min(lambda + dl, 0.0f);
					dl = total - lambda;
				}
				lambda += dl;
				const Vector3 correction = d * (dl / length);
				Positions[link.A] = Positions[link.A] - correction * wa;
				Positions[link.B] = Positions[link.B] + correction * wb;
			}
		}
		pulling.emplace(Profile, StepPhase::Tethers);
		if (tethered) {
			if (!together) detail::ToPlaces(Positions, places);
			Order->Tethers.Tether(places);
		}
		if (together || tethered) detail::FromPlaces(places, Positions);
		if (tethered) return;
		for (size_t l = 0; l < Tethers.size(); ++l) {
			const Link &tether = Tethers[l];
			const float wa = Weights[tether.A], wb = Weights[tether.B];
			const float w = wa + wb;
			if (w == 0.0f) continue;
			const Vector3 d = Positions[tether.B] - Positions[tether.A];
			const float length = ParticleLength(d);
			if (length <= tether.Rest && TetherLambdas[l] == 0.0f) continue;
			if (length < 1e-9f) continue;
			float &lambda = TetherLambdas[l];
			const float total = std::min(lambda + (-(length - tether.Rest)) / w, 0.0f);
			const float dl = total - lambda;
			lambda = total;
			const Vector3 correction = d * (dl / length);
			Positions[tether.A] = Positions[tether.A] - correction * wa;
			Positions[tether.B] = Positions[tether.B] + correction * wb;
		}
	}

	uint32_t ParticleSystem::NextLocalPass() {
		FaceLocal.resize(Positions.size());
		LocalPasses.resize(Positions.size(), 0);
		if (++LocalPass == 0) {
			std::fill(LocalPasses.begin(), LocalPasses.end(), 0);
			LocalPass = 1;
		}
		return LocalPass;
	}

	void ParticleSystem::MarkWholeFaces() {
		FaceWhole.clear();
		std::vector<uint64_t> torn;
		auto key = [](uint32_t a, uint32_t b) { return uint64_t(std::min(a, b)) << 32 | std::max(a, b); };
		for (const Link &link : Links)
			if (link.Torn) torn.push_back(key(link.A, link.B));
		if (torn.empty()) return;
		std::sort(torn.begin(), torn.end());
		FaceWhole.resize(Faces.size());
		for (size_t f = 0; f < Faces.size(); ++f) {
			const auto &face = Faces[f];
			auto held = [&](uint32_t a, uint32_t b) {
				return !std::binary_search(torn.begin(), torn.end(), key(a, b));
			};
			FaceWhole[f] = held(face[0], face[1]) && held(face[1], face[2]) && held(face[2], face[0]) ? 1 : 0;
		}
	}

	void ParticleSystem::LimitStretch(float limit) {
		const PhaseTimer timer(Profile, StepPhase::Limit);
		// Over-relaxed passes in link order, which carry a pull from a dent to
		// the held edges of a sheet in about as many passes as it has rows.
		// Each link's whole pull is kept and is never a push, so a pass gives
		// back what an earlier one overdid and the sheet ends moved no more
		// than the limit needs: an overshoot would stay in it as speed, and a
		// sheet hanging at its limit would never lie still. Settled is every
		// pulled link at its longest and no other past it, to TOLERANCE.
		constexpr int PASSES = 80;
		constexpr float RELAX = 1.85f, TOLERANCE = 0.002f;
		if (Order->Limited.Ready(Weights)) {
			detail::ToPlaces(Positions, Order->Places);
			Order->Limited.BeginLimit(limit);
			for (int pass = 0; pass < PASSES; ++pass) {
				if (Profile != nullptr) [[unlikely]]
					++Profile->Counts.LimitPasses;
				if (Order->Limited.Limit(Order->Places, RELAX, TOLERANCE)) break;
			}
			detail::FromPlaces(Order->Places, Positions);
			return;
		}
		Limited.clear();
		for (const Link &link : Links)
			if (!link.Torn && link.Kind == LinkKind::Stretch && Weights[link.A] + Weights[link.B] > 0.0f)
				Limited.push_back({link.A, link.B, link.Rest * (1.0f + limit), 0.0f});
		for (int pass = 0; pass < PASSES; ++pass) {
			bool settled = true;
			if (Profile != nullptr) [[unlikely]]
				++Profile->Counts.LimitPasses;
			for (LimitedLink &link : Limited) {
				const Vector3 d = Positions[link.B] - Positions[link.A];
				const float squared = d.MagnitudeSquared();
				if (link.Pull == 0.0f && squared <= link.Most * link.Most) continue;
				const float length = std::sqrt(squared), wa = Weights[link.A], wb = Weights[link.B];
				if (length < 1e-9f) continue;
				const float before = link.Pull;
				link.Pull = std::max(0.0f, before + RELAX * (length - link.Most));
				const float change = link.Pull - before;
				settled = settled && std::abs(change) <= TOLERANCE * link.Most;
				const Vector3 pull = d * (change / (length * (wa + wb)));
				Positions[link.A] = Positions[link.A] + pull * wa;
				Positions[link.B] = Positions[link.B] - pull * wb;
			}
			if (settled) break;
		}
	}

	detail::FrameMath ParticleSystem::Standing(
		const Collider &collider, const std::vector<glm::quat> &turns, size_t c, float t
	) {
		FrameMath frame(collider.From ? Between(*collider.From, collider.Frame, t) : collider.Frame);
		if (collider.Turns) frame.TurnBy(turns[c]);
		return frame;
	}

	void ParticleSystem::TurnShape(size_t c, const Collider &collider, FrameMath &frame, const Vector3 &by) {
		const Vector3 inverse = detail::InverseInertia(collider), own = frame.VectorToObjectSpace(by);
		ColliderSpins[c] =
			ColliderSpins[c] +
			frame.VectorToWorldSpace(Vector3(own.X / inverse.X, own.Y / inverse.Y, own.Z / inverse.Z));
		const glm::quat turn = glm::normalize(glm::quat(1.0f, by.X * 0.5f, by.Y * 0.5f, by.Z * 0.5f));
		ColliderTurns[c] = glm::normalize(turn * ColliderTurns[c]);
		frame.TurnBy(turn);
	}

	void ParticleSystem::PushShape(
		size_t c, const Collider &collider, FrameMath &frame, const Vector3 &arm, const Vector3 &by
	) {
		const float length = ParticleLength(by);
		if (!(length > 0.0f)) return;
		const Vector3 out = by / length;
		const float impulse = length / detail::ShapeWeightAt(collider, frame, arm, out);
		ColliderShoves[c] = ColliderShoves[c] + out * (impulse / collider.Mass);
		const Vector3 moment = arm.Cross(frame.VectorToObjectSpace(out)) * impulse,
					  inverse = detail::InverseInertia(collider);
		TurnShape(
			c,
			collider,
			frame,
			frame.VectorToWorldSpace(
				Vector3(moment.X * inverse.X, moment.Y * inverse.Y, moment.Z * inverse.Z)
			)
		);
	}

	void ParticleSystem::HoldLimits(
		const Settings &settings, std::span<const Collider> colliders, float from, float to
	) {
		LimitStretch(settings.StretchLimit);
		ClothHeld = true;
		// What this pushes is rubbed with here, on top of what the solver did.
		Pushes.assign(Positions.size() * colliders.size(), 0.0f);
		for (int pass = 0; pass < 4; ++pass) {
			const std::vector<Vector3> before = ColliderShoves;
			const std::vector<glm::quat> faced = ColliderTurns;
			if (settings.EdgeCollision) {
				CollideFaces(settings, colliders, from, to);
				CollideEdges(settings, colliders, from, to);
			}
			Collide(settings, colliders, from, to, false);
			if (before == ColliderShoves && faced == ColliderTurns) break;
		}
		Collide(settings, colliders, from, to, true);
		ClothHeld = false;
	}

	void ParticleSystem::ResetMultipliers() {
		LinkLambdas.assign(Links.size(), 0.0f);
		TetherLambdas.assign(Tethers.size(), 0.0f);
		VolumeLambdas.assign(Volumes.size(), 0.0f);
		GroupLambdas.assign(VolumeGroups.size(), 0.0f);
		GroupGradients.assign(Positions.size(), Vector3());
	}

	void ParticleSystem::ProjectShapes(float h2) {
		const PhaseTimer timer(Profile, StepPhase::Shapes);
		for (size_t v = 0; v < Volumes.size(); ++v) {
			const Volume &volume = Volumes[v];
			Vector3 *p[4];
			float w[4], wsum = 0.0f;
			for (int k = 0; k < 4; ++k) {
				p[k] = &Positions[volume.Particles[k]];
				w[k] = Weights[volume.Particles[k]];
			}
			// Gradients of six times the volume with respect to each corner.
			const Vector3 g[4] = {
				(*p[3] - *p[1]).Cross(*p[2] - *p[1]),
				(*p[2] - *p[0]).Cross(*p[3] - *p[0]),
				(*p[3] - *p[0]).Cross(*p[1] - *p[0]),
				(*p[1] - *p[0]).Cross(*p[2] - *p[0]),
			};
			for (int k = 0; k < 4; ++k)
				wsum += w[k] * g[k].MagnitudeSquared();
			if (wsum < 1e-12f) continue;
			const float c = SixVolume(*p[0], *p[1], *p[2], *p[3]) - volume.Rest * 6.0f;
			const float alpha = volume.Compliance / h2;
			float &lambda = VolumeLambdas[v];
			const float dl = (-c - alpha * lambda) / (wsum + alpha);
			lambda += dl;
			for (int k = 0; k < 4; ++k)
				*p[k] = *p[k] + g[k] * (dl * w[k]);
		}
		for (Cluster &cluster : Clusters) {
			if (cluster.Members.empty() || cluster.Shape.size() != cluster.Members.size()) continue;
			Vector3 centre;
			for (const uint32_t m : cluster.Members)
				centre = centre + Positions[m];
			centre = centre / float(cluster.Members.size());
			const float share = std::clamp(cluster.Share, 0.0f, 1.0f);
			// The shape as it should stand now: turned (and squashed) to fit.
			glm::mat3 shape(1.0f);
			if (cluster.Rotate) {
				glm::mat3 fit(0.0f);
				for (size_t k = 0; k < cluster.Members.size(); ++k) {
					const Vector3 p = Positions[cluster.Members[k]] - centre;
					const Vector3 &q = cluster.Shape[k];
					fit += glm::outerProduct(glm::vec3(p.X, p.Y, p.Z), glm::vec3(q.X, q.Y, q.Z));
				}
				ExtractRotation(fit, cluster.Rotation, cluster.Fitted ? 3 : 40);
				cluster.Fitted = true;
				shape = glm::mat3_cast(cluster.Rotation);
				const float squash = std::clamp(cluster.Squash, 0.0f, 1.0f);
				if (squash > 0.0f) {
					// The linear fit A Aqq^-1 with its volume kept.
					glm::mat3 rest(0.0f);
					for (const Vector3 &q : cluster.Shape)
						rest += glm::outerProduct(glm::vec3(q.X, q.Y, q.Z), glm::vec3(q.X, q.Y, q.Z));
					if (std::abs(glm::determinant(rest)) > 1e-12f) {
						glm::mat3 linear = fit * glm::inverse(rest);
						const float det = glm::determinant(linear);
						if (det > 1e-9f) {
							linear /= std::cbrt(det);
							shape = linear * squash + shape * (1.0f - squash);
						}
					}
				}
			}
			for (size_t k = 0; k < cluster.Members.size(); ++k) {
				const uint32_t m = cluster.Members[k];
				if (Weights[m] == 0.0f) continue;
				const Vector3 &q = cluster.Shape[k];
				const glm::vec3 turned = shape * glm::vec3(q.X, q.Y, q.Z);
				const Vector3 goal = centre + Vector3(turned.x, turned.y, turned.z);
				Positions[m] = Positions[m] + (goal - Positions[m]) * share;
			}
		}
		// A region's held volume after its lumps, so a lump's fit does not
		// undo what the volume put back.
		SolveVolumeGroups(h2);
	}

	void ParticleSystem::SolveVolumeGroups(float h2) {
		for (size_t gi = 0; gi < VolumeGroups.size(); ++gi) {
			const VolumeGroup &group = VolumeGroups[gi];
			float six = 0.0f;
			GroupTouched.clear();
			for (const auto &tet : group.Tets) {
				const Vector3 &p0 = Positions[tet[0]], &p1 = Positions[tet[1]], &p2 = Positions[tet[2]],
							  &p3 = Positions[tet[3]];
				six += SixVolume(p0, p1, p2, p3);
				const Vector3 g[4] = {
					(p3 - p1).Cross(p2 - p1),
					(p2 - p0).Cross(p3 - p0),
					(p3 - p0).Cross(p1 - p0),
					(p1 - p0).Cross(p2 - p0),
				};
				for (int k = 0; k < 4; ++k) {
					if (GroupGradients[tet[k]].MagnitudeSquared() == 0.0f) GroupTouched.push_back(tet[k]);
					GroupGradients[tet[k]] = GroupGradients[tet[k]] + g[k];
				}
			}
			std::sort(GroupTouched.begin(), GroupTouched.end());
			GroupTouched.erase(std::unique(GroupTouched.begin(), GroupTouched.end()), GroupTouched.end());
			// A particle a shape is holding this step counts as fixed, so the
			// volume it gives up comes out elsewhere (a press bulges round
			// itself) instead of pushing it back into the shape.
			auto weight = [&](uint32_t p) { return p < Touching.size() && Touching[p] ? 0.0f : Weights[p]; };
			float wsum = 0.0f;
			for (const uint32_t p : GroupTouched)
				wsum += weight(p) * GroupGradients[p].MagnitudeSquared();
			const float alpha = group.Compliance / h2;
			float &lambda = GroupLambdas[gi];
			if (wsum + alpha > 1e-12f) {
				const float dl = (-(six - group.Rest * 6.0f) - alpha * lambda) / (wsum + alpha);
				lambda += dl;
				for (const uint32_t p : GroupTouched)
					Positions[p] = Positions[p] + GroupGradients[p] * (dl * weight(p));
			}
			for (const uint32_t p : GroupTouched)
				GroupGradients[p] = Vector3();
		}
	}

	void ParticleSystem::Collide(
		const Settings &settings, std::span<const Collider> colliders, float from, float to, bool last
	) {
		// Each particle is taken into the shape's own frame: where it began
		// the substep through where the shape was then, where it is now
		// through where the shape is now. There the shape is still, so a
		// moving shape is a still one met by the particle's relative motion,
		// and the slide friction acts on is relative to the shape. A pinned
		// particle stays where its pin put it. A shape with a mass takes its
		// share of each correction, and is met where that has moved it. Fixed
		// shapes go first, so a pushable one knows what they hold.
		const PhaseTimer timer(Profile, StepPhase::Particles);
		const size_t n = Positions.size();
		const float grow = settings.Thickness;
		const float mu = std::max(0.0f, settings.Friction);
		Near->Follow(Positions, Previous);
		for (size_t round = 0; round < 2 * colliders.size(); ++round) {
			const size_t ci = round % colliders.size();
			if ((colliders[ci].Mass > 0.0f) != (round >= colliders.size())) continue;
			if (ClothHeld && colliders[ci].Mass <= 0.0f) continue;
			const Collider &collider = colliders[ci];
			FrameMath end = Standing(collider, ColliderTurns, ci, to);
			const FrameMath start = Standing(collider, SubstepTurns, ci, from);
			const float friction = collider.Friction >= 0.0f ? collider.Friction : mu;
			const float shoveWeight = ShoveWeight(collider);
			const float reach = ShapeReach(collider.Shape, collider.Size, grow);
			// A still shape that is never pushed is met where it stands, so a
			// path far from it is known clear before turning into its frame.
			const bool still = !collider.From && shoveWeight == 0.0f;
			const std::span<const float> rubbed(&Pushes[ci * n], n);
			const detail::NearLists::Place place{end, ColliderShoves[ci], start, SubstepShoves[ci]};
			const std::vector<uint32_t> *near = &Near->Of(ci, collider, place, grow, rubbed).Particles;
			if (Profile != nullptr) [[unlikely]]
				Profile->Counts.ParticlesTried += near->size();
			for (size_t at = 0; at < near->size(); ++at) {
				const size_t i = (*near)[at];
				if (InverseMasses[i] == 0.0f || Weights[i] == 0.0f) continue;
				if (i < Collides.size() && !Collides[i]) continue;
				if (still && (!last || Pushes[ci * n + i] == 0.0f) &&
					TurnedSegmentBeyond(Previous[i] - end.Position, Positions[i] - end.Position, reach))
					continue;
				const Vector3 shove = ColliderShoves[ci];
				const Vector3 a = start.PointToObjectSpace(Previous[i] - SubstepShoves[ci]);
				const Vector3 b = end.PointToObjectSpace(Positions[i] - shove);
				// A path that never comes near the shape is left where it is,
				// unless this pass rubs what the substep pushed.
				if ((!last || Pushes[ci * n + i] == 0.0f) &&
					PathClear(collider.Shape, collider.Size, grow, a, b))
					continue;
				Vector3 surface, normal;
				float depth = 0.0f;
				ClosestLocal(collider.Shape, collider.Size, a, surface, normal, depth);
				Vector3 placed = b;
				// Where the particle must stay outside of: the tangent plane of the
				// shape grown by the thickness, where it touched or entered.
				// Every shape is convex, so that plane's outside is outside the
				// grown shape too, and a particle on the far side of the plane is
				// put back on the side it came from, never pushed through.
				auto keepOutside = [&](const Vector3 &point, const Vector3 &n) {
					const float under = (b - point).Dot(n);
					if (under < 0.0f) placed = b - n * under;
				};
				// Out the nearest way from where it is now, if not clear.
				auto nearestOut = [&]() {
					ClosestLocal(collider.Shape, collider.Size, b, surface, normal, depth);
					if (depth + grow > 0.0f) placed = b + normal * (depth + grow);
				};
				// A path through the thickness alone never reached the shape, so
				// there is nothing to go through. Cloth drawn past a shape moving
				// at under half its speed slides over its skin the nearest way: a
				// tablecloth pulled from under a cup passes beneath its edge
				// (lifting it) instead of catching on the side of its skin. A
				// shape sweeping into slower cloth carries what its skin meets on
				// the side it came from, so a sheet holds a brick narrower than
				// its cells.
				auto skims = [&]() {
					const float own = ParticleLength(Positions[i] - Previous[i]);
					const float shape =
						ParticleLength(end.Position - start.Position + shove - SubstepShoves[ci]);
					return own > 2.0f * shape && Enter(collider.Shape, collider.Size, 0.0f, a, b) < 0.0f;
				};
				if (depth > 0.0f) {
					// Began inside the shape itself (it was placed or jumped
					// there).
					nearestOut();
				} else if (depth + grow >= 0.0f) {
					// Began touching: stays on that side. Resting on a fixed
					// shape counts as held by it.
					if (shoveWeight == 0.0f) Grounds[i] = end.VectorToWorldSpace(normal);
					if (skims()) {
						nearestOut();
					} else
						keepOutside(surface + normal * grow, normal);
				} else {
					const float t = Enter(collider.Shape, collider.Size, grow, a, b);
					if (t < 0.0f || skims()) {
						// Missed by rounding at a grazing touch, or skimmed.
						nearestOut();
					} else {
						// Came in from outside: back onto the plane where it entered,
						// keeping its sliding.
						const Vector3 hit = ParticleLerp(a, b, t);
						ClosestLocal(collider.Shape, collider.Size, hit, surface, normal, depth);
						keepOutside(hit, normal);
					}
				}
				// Untouched this pass: nothing to do, unless this substep pushed
				// it (here or through a link or face) and this pass rubs.
				float &pushes = Pushes[ci * n + i];
				if (placed == b && (!last || pushes == 0.0f)) continue;
				if (Profile != nullptr) [[unlikely]]
					++Profile->Counts.ParticlesMet;
				const Vector3 pushed = placed - b;
				const float push = ParticleLength(pushed);
				const Vector3 n0 = push > 1e-12f ? pushed / push : normal;
				// The push as an impulse: its length over the weight that takes
				// it, the particle's along the push (none into a fixed shape
				// under it) and the shape's. A cup on a tablecloth on a table
				// presses with its own weight though the cloth cannot move.
				// A shape that turns weighs less where the push also turns it.
				Vector3 arm;
				float weight = shoveWeight;
				if (collider.Turns) {
					arm = NearestOn(collider, b + pushed);
					weight = ShapeWeightAt(collider, end, arm, end.VectorToWorldSpace(n0));
				}
				pushes +=
					push / (WeightAgainst(uint32_t(i), shoveWeight, end.VectorToWorldSpace(n0)) + weight);
				// A shape with a mass takes its share of the push the other way,
				// and all of what would press the particle into a fixed shape.
				Vector3 correction = pushed;
				const FrameMath met = end;
				if (shoveWeight > 0.0f) {
					const Vector3 world = end.VectorToWorldSpace(correction);
					const Vector3 held = Held(uint32_t(i), world);
					const float share = ClothHeld ? 0.0f : Weights[i] / (Weights[i] + weight);
					if (collider.Turns)
						PushShape(ci, collider, end, arm, held * -1.0f - (world - held) * (1.0f - share));
					else
						ColliderShoves[ci] = ColliderShoves[ci] - held - (world - held) * (1.0f - share);
					correction = met.VectorToObjectSpace((world - held) * share);
				}
				// Friction once a substep, on the last pass, against everything
				// the shape pushed this substep: rubbing on every pass would
				// hold the cloth several times harder than Coulomb says. Each
				// side moves at most as far as that impulse (`mu d`) moves it,
				// and together they take out at most the slide. A shape with a
				// mass goes first: a particle is held in its sheet far harder
				// than its own mass says, so a cup rides a tablecloth pulled
				// slowly and slides on one yanked.
				if (last && friction > 0.0f) {
					const Vector3 motion = b + correction - a;
					const Vector3 slide = motion - n0 * motion.Dot(n0);
					Vector3 carried;
					if (shoveWeight > 0.0f) {
						const float along = ParticleLength(slide);
						if (collider.Turns && along > 1e-12f)
							weight = ShapeWeightAt(collider, met, arm, met.VectorToWorldSpace(slide / along));
						carried = slide - Rub(slide, slide, pushes * weight, friction);
						if (collider.Turns)
							PushShape(ci, collider, end, arm, met.VectorToWorldSpace(carried));
						else
							ColliderShoves[ci] = ColliderShoves[ci] + end.VectorToWorldSpace(carried);
					}
					if (!ClothHeld)
						correction = Rub(correction, slide - carried, pushes * Weights[i], friction);
				}
				Positions[i] = met.PointToWorldSpace(b + correction) + shove;
				if (shoveWeight == 0.0f && push > 0.0f) Grounds[i] = met.VectorToWorldSpace(pushed / push);
				Touching[i] = 1;
				Near->Moved(uint32_t(i), Positions[i]);
				// A list made afresh goes on from the particle after this one.
				const uint64_t builds = Near->Builds;
				near = &Near->Of(ci, collider, place, grow, rubbed).Particles;
				if (Near->Builds != builds) at = After(*near, uint32_t(i)) - 1;
			}
		}
	}

	void ParticleSystem::CollideEdges(
		const Settings &settings, std::span<const Collider> colliders, float from, float to
	) {
		// A Stretch link is a thin capsule: where it passes closer to a sphere's
		// centre or a capsule's core than the radius plus the thickness, both
		// ends move out by their weights, the nearer end more. Out means back to
		// the side of the core the link was on when the substep began, so a link
		// pulled across the core is put back, not pushed on through.
		// A shape as large as the cloth is met with every link, unless it is
		// clear of the box round the particles.
		const PhaseTimer timer(Profile, StepPhase::Edges);
		ParticleBox box;
		bool fitted = false;
		Near->Follow(Positions, Previous);
		for (size_t ci = 0; ci < colliders.size(); ++ci) {
			const Collider &collider = colliders[ci];
			if (collider.Shape == ColliderShape::Plane || (ClothHeld && collider.Mass <= 0.0f)) continue;
			FrameMath end = Standing(collider, ColliderTurns, ci, to);
			const FrameMath start = Standing(collider, SubstepTurns, ci, from);
			const detail::NearLists::Place place{end, ColliderShoves[ci], start, SubstepShoves[ci]};
			const std::vector<uint32_t> *near = &Near->Of(ci, collider, place, settings.Thickness, {}).Links;
			if (near->empty()) continue;
			if (Profile != nullptr) [[unlikely]]
				Profile->Counts.LinksTried += near->size();
			const bool every = near->size() == Links.size();
			if (every && !fitted) {
				box.Fit(Positions);
				fitted = true;
			}
			const Vector3 centre = end.Position + ColliderShoves[ci];
			if (collider.Shape == ColliderShape::Box) {
				if (every &&
					(box.Beyond(centre, ParticleLength(collider.Size) + std::abs(settings.Thickness)) ||
					 box.Past(end, ColliderShoves[ci], collider.Size, settings.Thickness)))
					continue;
				if (CollideEdgesWithBox(settings, collider, ci, from, to)) fitted = false;
				continue;
			}
			const float shoveWeight = ShoveWeight(collider);
			const float reach = collider.Size.X + settings.Thickness;
			const Vector3 top(0, collider.Shape == ColliderShape::Capsule ? collider.Size.Y : 0.0f, 0);
			const Vector3 bottom = top * -1.0f;
			if (every && box.Beyond(centre, std::abs(reach) + std::abs(top.Y))) continue;
			// Each end in the shape's frame, turned once a pass and again when
			// this pass moves it or the shape (a pushed shape moves itself as
			// links act). The frame only turns an end once it is measured from
			// the shape's centre, so a far link is known far before either is
			// turned.
			uint32_t pass = NextLocalPass();
			auto local = [&](uint32_t p, const Vector3 &shove) {
				if (LocalPasses[p] != pass) {
					FaceLocal[p] = end.PointToObjectSpace(Positions[p] - shove);
					LocalPasses[p] = pass;
				}
				return FaceLocal[p];
			};
			for (size_t at = 0; at < near->size(); ++at) {
				const uint32_t l = (*near)[at];
				const Link &link = Links[l];
				if (link.Torn || link.Kind != LinkKind::Stretch) continue;
				if ((link.A < Collides.size() && !Collides[link.A]) ||
					(link.B < Collides.size() && !Collides[link.B]))
					continue;
				if (Weights[link.A] + Weights[link.B] == 0.0f) continue;
				// A link further from the core than the reach is clear of it.
				const Vector3 shove = ColliderShoves[ci];
				if (TurnedSegmentBeyond(
						(Positions[link.A] - shove) - end.Position,
						(Positions[link.B] - shove) - end.Position,
						reach + std::abs(top.Y)
					))
					continue;
				const Vector3 a = local(link.A, shove);
				const Vector3 b = local(link.B, shove);
				if (SegmentBeyond(a, b, reach + std::abs(top.Y))) continue;
				const auto [s, u] = segments::ClosestBetween({a, b}, {bottom, top});
				// The ends are tested as particles already.
				if (s <= 0.0f || s >= 1.0f) continue;
				const Vector3 offset = ParticleLerp(a, b, s) - ParticleLerp(bottom, top, u);
				if (offset.MagnitudeSquared() >= reach * reach) continue;
				// Only a shape between two particles that both stand clear of it:
				// where an end touches, the particles' own test (with its
				// friction) holds the cloth, and lifting the end here would
				// leave it nothing to rub against.
				auto clear = [&](const Vector3 &end) {
					const float pu = segments::ClosestBetween({end, end}, {bottom, top}).Second;
					return (end - ParticleLerp(bottom, top, pu)).MagnitudeSquared() > reach * reach * 1.0001f;
				};
				if (!clear(a) || !clear(b)) continue;
				// The side the link was on at the substep's start.
				const Vector3 pa = start.PointToObjectSpace(Previous[link.A] - SubstepShoves[ci]);
				const Vector3 pb = start.PointToObjectSpace(Previous[link.B] - SubstepShoves[ci]);
				const auto [ps, pu] = segments::ClosestBetween({pa, pb}, {bottom, top});
				Vector3 side = ParticleLerp(pa, pb, ps) - ParticleLerp(bottom, top, pu);
				float sideLength = ParticleLength(side);
				if (sideLength < 1e-6f) {
					side = offset;
					sideLength = ParticleLength(side);
					if (sideLength < 1e-9f) continue;
				}
				const Vector3 normal = side / sideLength;
				// A chord between two ends resting at the reach dips inside it by
				// its sagitta; only a link deeper than that is pushed, so cloth
				// lying on a bar keeps its particles in contact (and friction).
				const float half = ParticleLength(b - a) * 0.5f;
				const float chord = std::sqrt(std::max(reach * reach - half * half, 0.0f));
				const float gap = chord - offset.Dot(normal);
				if (gap <= 0.0f) continue;
				if (Profile != nullptr) [[unlikely]]
					++Profile->Counts.LinksMet;
				const Vector3 push = normal * gap;
				const Vector3 out = end.VectorToWorldSpace(normal);
				const float w[2] = {
					WeightAgainst(link.A, shoveWeight, out), WeightAgainst(link.B, shoveWeight, out)
				};
				const float along[2] = {1.0f - s, s};
				const ContactShares split = ShareContact(w, along, shoveWeight);
				Positions[link.A] = end.PointToWorldSpace(a + push * split.Moves[0]) + shove;
				Positions[link.B] = end.PointToWorldSpace(b + push * split.Moves[1]) + shove;
				LocalPasses[link.A] = LocalPasses[link.B] = 0;
				if (shoveWeight > 0.0f) pass = NextLocalPass();
				Pushes[ci * Positions.size() + link.A] += gap * split.Pushes[0];
				Pushes[ci * Positions.size() + link.B] += gap * split.Pushes[1];
				ColliderShoves[ci] = ColliderShoves[ci] - end.VectorToWorldSpace(push) * split.Shape;
				Touching[link.A] = Touching[link.B] = 1;
				fitted = false;
				Near->Moved(link.A, Positions[link.A]);
				Near->Moved(link.B, Positions[link.B]);
				const uint64_t builds = Near->Builds;
				near = &Near->Of(ci, collider, place, settings.Thickness, {}).Links;
				if (Near->Builds != builds) at = After(*near, l) - 1;
			}
		}
	}

	bool ParticleSystem::CollideEdgesWithBox(
		const Settings &settings, const Collider &collider, size_t index, float from, float to
	) {
		// A box smaller than the particle spacing (a brick) slips between two
		// particles; the link between them is held off it instead. Distance
		// to a convex box is convex along a line, so the link's nearest point
		// is searched for, several links at a time; out is back to the side of
		// the box the link was on when the substep began.
		FrameMath end = Standing(collider, ColliderTurns, index, to);
		const FrameMath start = Standing(collider, SubstepTurns, index, from);
		const Vector3 &h = collider.Size;
		const float reach = settings.Thickness;
		const float size = std::max({std::abs(h.X), std::abs(h.Y), std::abs(h.Z)}) + std::abs(reach);
		// Each end in the box's frame, turned once a pass and again when this
		// pass moves it or the box (a pushed box moves itself as links act).
		const float shoveWeight = ShoveWeight(collider);
		uint32_t pass = NextLocalPass();
		auto local = [&](uint32_t p, const Vector3 &shove) {
			if (LocalPasses[p] != pass) {
				FaceLocal[p] = end.PointToObjectSpace(Positions[p] - shove);
				LocalPasses[p] = pass;
			}
			return FaceLocal[p];
		};
		// How far the box reaches round its centre. A pushed box turns every end
		// again after each move, so a link far from it is passed over untouched.
		const float round = ShapeReach(collider.Shape, h, reach);
		bool moved = false;
		// Links that need the search are taken a batch at a time and then acted
		// on in order. Where one moves anything, the links after it start
		// afresh from where it left things, in a batch of one that grows again
		// as nothing moves, so every link is met as if taken one by one.
		LinkSearch search;
		std::array<size_t, LinkSearch::LANES> lanes{};
		size_t most = LinkSearch::LANES;
		const detail::NearLists::Place place{end, ColliderShoves[index], start, SubstepShoves[index]};
		const std::vector<uint32_t> *near = &Near->Of(index, collider, place, reach, {}).Links;
		for (size_t next = 0; next < near->size();) {
			const Vector3 shove = ColliderShoves[index];
			search.Clear();
			for (; next < near->size() && search.Count() < most; ++next) {
				const Link &link = Links[(*near)[next]];
				if (link.Torn || link.Kind != LinkKind::Stretch) continue;
				if (Weights[link.A] + Weights[link.B] == 0.0f) continue;
				if (shoveWeight > 0.0f && TurnedSegmentBeyond(
											  (Positions[link.A] - shove) - end.Position,
											  (Positions[link.B] - shove) - end.Position,
											  round
										  ))
					continue;
				const Vector3 a = local(link.A, shove);
				const Vector3 b = local(link.B, shove);
				// The two tests that follow the search are tried on the floor
				// first: it is cheaper than the search and settles most links.
				const float floor = BoxDistanceFloor(h, size, a, b);
				if (floor >= reach || LevelBeyond(h, reach, a, b)) continue;
				// Where an end touches about as deep as the link does anywhere
				// (a link lying along a face), the particles' own test holds it.
				// A link bent round an edge dips deeper than its ends and is
				// held off here, or a fast brick slips between particles caught
				// on its sides.
				const float nearer = std::min(BoxDistance(h, a), BoxDistance(h, b));
				if (nearer <= reach && nearer <= floor + reach * 0.25f) continue;
				lanes[search.Count()] = next;
				search.Add(a, b);
			}
			search.Run(h);
			most = std::min(most * 2, LinkSearch::LANES);
			for (size_t lane = 0; lane < search.Count(); ++lane) {
				const float s = search.At[lane], inner = search.Distance[lane];
				if (inner >= reach || s <= 0.0f || s >= 1.0f) continue;
				const uint32_t l = (*near)[lanes[lane]];
				const Link &link = Links[l];
				const Vector3 a = local(link.A, shove);
				const Vector3 b = local(link.B, shove);
				const float nearer = std::min(BoxDistance(h, a), BoxDistance(h, b));
				if (nearer <= reach && nearer <= inner + reach * 0.25f) continue;
				const Vector3 point = ParticleLerp(a, b, s);
				// The side the link was on at the substep's start.
				const Vector3 pa = start.PointToObjectSpace(Previous[link.A] - SubstepShoves[index]);
				const Vector3 pb = start.PointToObjectSpace(Previous[link.B] - SubstepShoves[index]);
				Vector3 surface, normal;
				float depth = 0.0f;
				ClosestLocal(
					collider.Shape, h, ParticleLerp(pa, pb, NearestAlong(h, pa, pb)), surface, normal, depth
				);
				if (depth > 0.0f) ClosestLocal(collider.Shape, h, point, surface, normal, depth);
				const float gap = reach - (point - surface).Dot(normal);
				if (gap <= 0.0f) continue;
				if (Profile != nullptr) [[unlikely]]
					++Profile->Counts.LinksMet;
				const Vector3 push = normal * gap;
				const Vector3 out = end.VectorToWorldSpace(normal);
				const float w[2] = {
					WeightAgainst(link.A, shoveWeight, out), WeightAgainst(link.B, shoveWeight, out)
				};
				const float along[2] = {1.0f - s, s};
				const Vector3 arm = collider.Turns ? NearestOn(collider, point) : Vector3();
				const ContactShares split = ShareContact(
					w, along, collider.Turns ? ShapeWeightAt(collider, end, arm, out) : shoveWeight
				);
				Positions[link.A] = end.PointToWorldSpace(a + push * split.Moves[0]) + shove;
				Positions[link.B] = end.PointToWorldSpace(b + push * split.Moves[1]) + shove;
				LocalPasses[link.A] = LocalPasses[link.B] = 0;
				if (shoveWeight > 0.0f) pass = NextLocalPass();
				Pushes[index * Positions.size() + link.A] += gap * split.Pushes[0];
				Pushes[index * Positions.size() + link.B] += gap * split.Pushes[1];
				if (collider.Turns)
					PushShape(index, collider, end, arm, out * (-gap * split.Shape));
				else
					ColliderShoves[index] =
						ColliderShoves[index] - end.VectorToWorldSpace(push) * split.Shape;
				Touching[link.A] = Touching[link.B] = 1;
				moved = true;
				Near->Moved(link.A, Positions[link.A]);
				Near->Moved(link.B, Positions[link.B]);
				// The rest of the batch, and what it passed over, again.
				next = lanes[lane] + 1;
				const uint64_t builds = Near->Builds;
				near = &Near->Of(index, collider, place, reach, {}).Links;
				if (Near->Builds != builds) next = After(*near, l);
				most = 1;
				break;
			}
		}
		return moved;
	}

	void ParticleSystem::CollideFaces(
		const Settings &settings, std::span<const Collider> colliders, float from, float to
	) {
		// Points of each shape (a sphere's centre, a capsule's core, a box's
		// corners, edge middles, face middles and centre) are kept off each
		// face, on the side of it they were on when the substep began, by the
		// thickness plus their own radius. The face's corners move by their
		// weights at the nearest point, so a shape smaller than a cell meets
		// the cloth there instead of passing through the hole between links.
		if (Faces.empty()) return;
		const PhaseTimer timer(Profile, StepPhase::Faces);
		const float reach = settings.Thickness;
		// A shape's frame only turns and moves the cloth, so each face is
		// measured once a pass in the world (its middle and its size, and how
		// it moved and turned this substep) and tested against every shape
		// with room for that frame's rounding: its distance against each, and
		// its points against a shape that stays put through the substep, is
		// never pushed and has not been. A face is measured when a shape first
		// comes near it, and again once this pass moves a corner of it.
		auto measureFace = [&](size_t f) {
			const Vector3 &a = Positions[Faces[f][0]], &b = Positions[Faces[f][1]],
						  &c = Positions[Faces[f][2]];
			FaceSeen &seen = FacesSeen[f];
			seen.Centre = (a + b + c) / 3.0f;
			seen.Span = std::sqrt(
				std::max(
					{(a - seen.Centre).MagnitudeSquared(),
					 (b - seen.Centre).MagnitudeSquared(),
					 (c - seen.Centre).MagnitudeSquared()}
				)
			);
			seen.Far = 0.0f;
			for (const Vector3 *v : {&a, &b, &c})
				seen.Far = std::max({seen.Far, std::abs(v->X), std::abs(v->Y), std::abs(v->Z)});
			seen.Judged = false;
			seen.Move = FaceMove;
			seen.Pass = FacePass;
		};
		if (FaceMove > UINT32_MAX / 2 || FacePass == UINT32_MAX) {
			FaceMove = FacePass = 0;
			FaceMoved.clear();
			FacesSeen.clear();
		}
		FaceMoved.resize(Positions.size(), 0);
		FacesSeen.resize(Faces.size());
		++FacePass;
		Near->Follow(Positions, Previous);
		// How far past a face a point may have crossed it this substep,
		// measured in the world; NaN for a thin face, which only its own frame
		// can judge.
		auto growth = [&](size_t f) {
			const uint32_t i = Faces[f][0], j = Faces[f][1], k = Faces[f][2];
			const Vector3 v0 = Positions[j] - Positions[i], v1 = Positions[k] - Positions[i];
			const float area = v0.Cross(v1).MagnitudeSquared();
			if (!(area >= 4e-4f * v0.MagnitudeSquared() * v1.MagnitudeSquared())) return NAN;
			float most = 0.0f, far = 0.0f;
			for (const uint32_t c : {i, j, k}) {
				most = std::max(most, (Positions[c] - Previous[c]).MagnitudeSquared());
				far = std::max(
					{far, std::abs(Previous[c].X), std::abs(Previous[c].Y), std::abs(Previous[c].Z)}
				);
			}
			FacesSeen[f].Far = std::max(FacesSeen[f].Far, far);
			return FaceCrossing(std::sqrt(most));
		};
		for (size_t ci = 0; ci < colliders.size(); ++ci) {
			const Collider &collider = colliders[ci];
			if (collider.Shape == ColliderShape::Plane || (ClothHeld && collider.Mass <= 0.0f)) continue;
			const float shoveWeight = ShoveWeight(collider);
			FrameMath end = Standing(collider, ColliderTurns, ci, to);
			const FrameMath start = Standing(collider, SubstepTurns, ci, from);
			const detail::NearLists::Place place{end, ColliderShoves[ci], start, SubstepShoves[ci]};
			const std::vector<uint32_t> *nearby = &Near->Of(ci, collider, place, reach, {}).Faces;
			if (nearby->empty()) continue;
			if (Profile != nullptr) [[unlikely]]
				Profile->Counts.FacesTried += nearby->size();
			std::vector<std::pair<Vector3, float>> points;
			const Vector3 &h = collider.Size;
			float bound = 0.0f;
			if (collider.Shape == ColliderShape::Sphere) {
				points.push_back({Vector3(), h.X});
				bound = h.X;
			} else if (collider.Shape == ColliderShape::Capsule) {
				for (int k = -2; k <= 2; ++k)
					points.push_back({Vector3(0, h.Y * float(k) / 2.0f, 0), h.X});
				bound = h.X + h.Y;
			} else {
				for (int x = -1; x <= 1; ++x)
					for (int y = -1; y <= 1; ++y)
						for (int z = -1; z <= 1; ++z)
							points.push_back({Vector3(h.X * float(x), h.Y * float(y), h.Z * float(z)), 0.0f});
				bound = ParticleLength(h);
			}
			// How far the points reach from the shape's centre on each axis,
			// and the widest of them.
			Vector3 extent;
			float widest = 0.0f;
			for (const auto &[point, radius] : points) {
				widest = std::max(widest, radius);
				extent = Vector3(
					std::max(extent.X, std::abs(point.X)),
					std::max(extent.Y, std::abs(point.Y)),
					std::max(extent.Z, std::abs(point.Z))
				);
			}
			// Each particle in the shape's frame, turned when a face first
			// needs it and kept as faces move it. A shape that is pushed moves
			// itself as faces act, so it is met afresh after each face that
			// moves it.
			const bool cache = shoveWeight == 0.0f;
			const uint32_t every = (1u << points.size()) - 1u;
			const Vector3 *grid = collider.Shape == ColliderShape::Box ? &h : nullptr;
			const Vector3 zero;
			const bool placed = reach >= 0.0f;
			const bool still =
				placed && cache && !collider.From && ColliderShoves[ci] == zero && SubstepShoves[ci] == zero;
			auto farthest = [](const Vector3 &v) {
				return std::max({std::abs(v.X), std::abs(v.Y), std::abs(v.Z)});
			};
			uint32_t localPass = NextLocalPass();
			auto local = [&](uint32_t p, const Vector3 &shove) {
				if (LocalPasses[p] != localPass) {
					FaceLocal[p] = end.PointToObjectSpace(Positions[p] - shove);
					LocalPasses[p] = localPass;
				}
				return FaceLocal[p];
			};
			for (size_t at = 0; at < nearby->size(); ++at) {
				const uint32_t f = (*nearby)[at];
				const auto &face = Faces[f];
				if (!FaceWhole.empty() && !FaceWhole[f]) continue;
				const uint32_t i = face[0], j = face[1], k = face[2];
				if (Weights[i] + Weights[j] + Weights[k] == 0.0f) continue;
				if (i < Collides.size() && (!Collides[i] || !Collides[j] || !Collides[k])) continue;
				uint32_t near = every;
				bool judged = false;
				if (placed) {
					// The tests below, from the world: the face further from the
					// shape than both reach, or (for a shape that stays put
					// through the substep) its points as FacePoints finds them
					// with the facing measured in the world.
					FaceSeen &seen = FacesSeen[f];
					if (seen.Pass != FacePass || FaceMoved[i] > seen.Move || FaceMoved[j] > seen.Move ||
						FaceMoved[k] > seen.Move)
						measureFace(f);
					const Vector3 &shove = ColliderShoves[ci];
					const float placeFar = farthest(end.Position) + farthest(shove);
					const float far = bound + seen.Span + reach +
									  1e-4f * (seen.Far + placeFar + bound + seen.Span + reach) + 1e-6f;
					if ((seen.Centre - (end.Position + shove)).MagnitudeSquared() > far * far) continue;
					if (still) {
						if (!seen.Judged) {
							seen.Growth = growth(f);
							seen.Judged = true;
						}
						if (seen.Growth >= 0.0f) {
							const float scale = std::max(
								{extent.X, extent.Y, extent.Z, widest + reach, 2.0f * (seen.Far + placeFar)}
							);
							const float grown =
								std::max(widest + reach, seen.Growth) * 1.03f + 2e-3f * scale + 2e-6f;
							near = NearPoints(
								{local(i, shove), local(j, shove), local(k, shove)},
								grown,
								extent,
								points,
								grid
							);
							if (near == 0) continue;
							judged = true;
						}
					}
				}
				const Vector3 shove = ColliderShoves[ci];
				const Vector3 p[3] = {local(i, shove), local(j, shove), local(k, shove)};
				// Far from the shape: nothing to do.
				const Vector3 centre = (p[0] + p[1] + p[2]) / 3.0f;
				const float span = std::max(
					{ParticleLength(p[0] - centre),
					 ParticleLength(p[1] - centre),
					 ParticleLength(p[2] - centre)}
				);
				if (ParticleLength(centre) > bound + span + reach) continue;
				Vector3 normal = (p[1] - p[0]).Cross(p[2] - p[0]);
				const float area = ParticleLength(normal);
				if (area < 1e-12f) continue;
				normal = normal / area;
				auto began = [&](uint32_t v) {
					return start.PointToObjectSpace(Previous[v] - SubstepShoves[ci]);
				};
				const Vector3 q[3] = {began(i), began(j), began(k)};
				const Vector3 was = (q[1] - q[0]).Cross(q[2] - q[0]);
				// Most faces near the shape are clear of all of it, or have
				// none of its points over them (unless the world has said
				// which are near).
				if (!judged) near &= FacePoints(p, q, area, extent, points, grid, widest + reach);
				if (near == 0) continue;
				// The face's own share of each point's place in it.
				const Vector3 v0 = p[1] - p[0], v1 = p[2] - p[0];
				const float d00 = v0.Dot(v0), d01 = v0.Dot(v1), d11 = v1.Dot(v1);
				const float spread = d00 * d11 - d01 * d01;
				if (std::abs(spread) < 1e-18f) continue;
				const PrismTest prism(p[0], v0, v1, d00, d01, d11, spread, extent);
				if (prism.Misses()) continue;
				float moved = 0.0f;
				for (int c = 0; c < 3; ++c)
					moved = std::max(moved, (p[c] - q[c]).MagnitudeSquared());
				const float crossing = FaceCrossing(std::sqrt(moved));
				near &= prism.Inside(points, grid);
				if (near == 0) continue;
				for (size_t pi = 0; pi < points.size(); ++pi) {
					// Points too far to act are passed over.
					if (!(near >> pi & 1u)) continue;
					const auto &[point, radius] = points[pi];
					const float height = (point - p[0]).Dot(normal);
					const float wanted = radius + reach;
					// The side the point was on, by the face as it was. A point
					// now on the other side, as far as the face's motion could
					// have taken it, crossed the face in this substep and goes
					// back.
					float side = (point - q[0]).Dot(was);
					if (std::abs(side) < 1e-12f) side = height;
					const float sign = side >= 0.0f ? 1.0f : -1.0f;
					if (height * sign >= wanted || height * sign < -crossing) continue;
					// Inside the face's prism only: its edges and corners are the
					// links' and particles' own tests.
					const Vector3 v2 = point - p[0];
					const float d20 = v2.Dot(v0), d21 = v2.Dot(v1);
					const float v = (d11 * d20 - d01 * d21) / spread, u = (d00 * d21 - d01 * d20) / spread;
					const Vector3 weights(1.0f - v - u, v, u);
					if (weights.X <= 0.0f || weights.Y <= 0.0f || weights.Z <= 0.0f) continue;
					// The face must sit `wanted` below the point on that side.
					const float gap = wanted - height * sign;
					if (gap <= 0.0f) continue;
					const float b[3] = {weights.X, weights.Y, weights.Z};
					const Vector3 out = end.VectorToWorldSpace(normal * -sign);
					const float w[3] = {
						WeightAgainst(i, shoveWeight, out),
						WeightAgainst(j, shoveWeight, out),
						WeightAgainst(k, shoveWeight, out)
					};
					const ContactShares split = ShareContact(
						w, b, collider.Turns ? ShapeWeightAt(collider, end, point, out) : shoveWeight
					);
					if (split.Moves[0] + split.Moves[1] + split.Moves[2] + split.Shape <= 0.0f) continue;
					if (Profile != nullptr) [[unlikely]]
						++Profile->Counts.FacesMet;
					const uint32_t ids[3] = {i, j, k};
					++FaceMove;
					for (int c = 0; c < 3; ++c) {
						const Vector3 placed = p[c] - normal * (sign * gap * split.Moves[c]);
						Positions[ids[c]] = end.PointToWorldSpace(placed) + shove;
						FaceMoved[ids[c]] = FaceMove;
						Near->Moved(ids[c], Positions[ids[c]]);
						if (cache) {
							FaceLocal[ids[c]] = end.PointToObjectSpace(Positions[ids[c]] - shove);
							LocalPasses[ids[c]] = localPass;
						}
						Pushes[ci * Positions.size() + ids[c]] += gap * split.Pushes[c];
						Touching[ids[c]] = 1;
					}
					if (collider.Turns)
						PushShape(ci, collider, end, point, out * (-gap * split.Shape));
					else
						ColliderShoves[ci] =
							ColliderShoves[ci] + end.VectorToWorldSpace(normal) * (sign * gap * split.Shape);
					if (!cache) localPass = NextLocalPass();
					const uint64_t builds = Near->Builds;
					nearby = &Near->Of(ci, collider, place, reach, {}).Faces;
					if (Near->Builds != builds) at = After(*nearby, f) - 1;
					break;
				}
			}
		}
	}

	void ParticleSystem::CollideSelf(float thickness, float friction) {
		const size_t n = Positions.size();
		if (n < 2 || !(thickness > 0.0f)) return;
		const PhaseTimer timer(Profile, StepPhase::Self);

		// Linked neighbours never push each other; rebuilt when links change.
		if (NeighbourLinks != Links.size()) {
			std::vector<std::vector<uint32_t>> lists(n);
			for (const Link &link : Links) {
				lists[link.A].push_back(link.B);
				lists[link.B].push_back(link.A);
			}
			NeighbourStart.assign(n + 1, 0);
			Neighbours.clear();
			for (size_t i = 0; i < n; ++i) {
				std::sort(lists[i].begin(), lists[i].end());
				NeighbourStart[i] = uint32_t(Neighbours.size());
				Neighbours.insert(Neighbours.end(), lists[i].begin(), lists[i].end());
			}
			NeighbourStart[n] = uint32_t(Neighbours.size());
			NeighbourLinks = Links.size();
		}
		auto linked = [&](uint32_t a, uint32_t b) {
			return std::binary_search(
				Neighbours.begin() + NeighbourStart[a], Neighbours.begin() + NeighbourStart[a + 1], b
			);
		};

		// A spatial hash filled by counting sort in particle order, so the
		// visiting order never depends on memory layout. `bucketOf` and the
		// search below hash a cell the same way.
		const float minimum = thickness * 2.0f;
		const float cell = minimum;
		const uint32_t buckets = uint32_t(std::max<size_t>(64, n * 2));
		auto bucketOf = [&](int64_t x, int64_t y, int64_t z) {
			const uint64_t h =
				uint64_t(x) * 73856093ull ^ uint64_t(y) * 19349663ull ^ uint64_t(z) * 83492791ull;
			return uint32_t(h % buckets);
		};
		auto cellOf = [&](const Vector3 &p, int64_t &x, int64_t &y, int64_t &z) {
			x = int64_t(std::floor(p.X / cell));
			y = int64_t(std::floor(p.Y / cell));
			z = int64_t(std::floor(p.Z / cell));
		};
		BucketStart.assign(buckets + 1, 0);
		// Padded so a short bucket is copied whole in one move of fixed size.
		BucketItems.resize(n + 8);
		std::vector<uint32_t> bucket(n);
		for (uint32_t i = 0; i < n; ++i) {
			int64_t x, y, z;
			cellOf(Positions[i], x, y, z);
			bucket[i] = bucketOf(x, y, z);
			++BucketStart[bucket[i] + 1];
		}
		for (uint32_t b = 0; b < buckets; ++b)
			BucketStart[b + 1] += BucketStart[b];
		{
			std::vector<uint32_t> fill(BucketStart.begin(), BucketStart.end() - 1);
			for (uint32_t i = 0; i < n; ++i)
				BucketItems[fill[bucket[i]]++] = i;
		}

		const float mu = std::max(0.0f, friction);
		// Past this squared distance a pair is surely at least `minimum` apart.
		const float reject = minimum * minimum * 1.001f;
		BucketSeen.assign(buckets, 0);
		for (uint32_t i = 0; i < n; ++i) {
			int64_t cx, cy, cz;
			cellOf(Positions[i], cx, cy, cz);
			// Every item of the buckets of its cell and the 26 round it, x
			// then y then z, in one list: two neighbouring cells can share a
			// bucket, which is listed once, where it is first met.
			uint64_t hx[3], hy[3], hz[3];
			for (int64_t k = 0; k < 3; ++k) {
				hx[k] = uint64_t(cx + k - 1) * 73856093ull;
				hy[k] = uint64_t(cy + k - 1) * 19349663ull;
				hz[k] = uint64_t(cz + k - 1) * 83492791ull;
			}
			uint32_t count = 0;
			for (int k = 0; k < 27; ++k) {
				const uint32_t b = uint32_t((hx[k / 9] ^ hy[k / 3 % 3] ^ hz[k % 3]) % buckets);
				const bool fresh = BucketSeen[b] != i + 1;
				BucketSeen[b] = i + 1;
				const uint32_t first = BucketStart[b], size = fresh ? BucketStart[b + 1] - first : 0;
				if (count + std::max(size, 8u) > Gathered.size()) Gathered.resize(count + std::max(size, 8u));
				std::memcpy(&Gathered[count], &BucketItems[first], std::max(size, 8u) * sizeof(uint32_t));
				count += size;
			}
			if (Profile != nullptr) [[unlikely]]
				Profile->Counts.PairsTried += count;
			for (uint32_t c = 0; c < count; ++c) {
				const uint32_t j = Gathered[c];
				if (j <= i) continue;
				// Most candidates are out of reach: rejected on the squared
				// distance (with room for rounding) before the costlier tests.
				const Vector3 d = Positions[j] - Positions[i];
				if (d.MagnitudeSquared() > reject) continue;
				if (linked(i, j)) continue;
				// Pairs built close together are a surface's own neighbours.
				if (ParticleLength(RestPositions[j] - RestPositions[i]) < minimum) continue;
				const float wi = Weights[i], wj = Weights[j];
				if (wi + wj == 0.0f) continue;
				const float distance = ParticleLength(d);
				if (distance >= minimum || distance < 1e-9f) continue;
				if (Profile != nullptr) [[unlikely]]
					++Profile->Counts.PairsMet;
				const Vector3 normal = d / distance;
				const float overlap = minimum - distance;
				const Vector3 correction = normal * (overlap / (wi + wj));
				Positions[i] = Positions[i] - correction * wi;
				Positions[j] = Positions[j] + correction * wj;
				// Overlap they already had when the substep began is
				// put right without becoming speed.
				const float before = minimum - ParticleLength(Previous[j] - Previous[i]);
				if (before > 0.0f) {
					const Vector3 carried = normal * (std::min(before, overlap) / (wi + wj));
					Previous[i] = Previous[i] - carried * wi;
					Previous[j] = Previous[j] + carried * wj;
				}
				// Friction on their relative slide.
				const Vector3 relative = (Positions[j] - Previous[j]) - (Positions[i] - Previous[i]);
				const Vector3 slide = relative - normal * relative.Dot(normal);
				const float length = ParticleLength(slide);
				if (length > 1e-12f && mu > 0.0f) {
					const Vector3 hold = slide * (std::min(mu * overlap / length, 1.0f) / (wi + wj));
					Positions[i] = Positions[i] + hold * wi;
					Positions[j] = Positions[j] - hold * wj;
				}
			}
		}
	}

}
