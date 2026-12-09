// See `engine/deform/ParticleSystem.hpp`.

#include <engine/deform/ParticleSystem.hpp>

#include <algorithm>
#include <cmath>
#include <queue>

namespace engine::deform {

	namespace {
		float ParticleLength(const Vector3 &v) {
			return std::sqrt(v.MagnitudeSquared());
		}

		// Six times the signed volume of the tetrahedron.
		float SixVolume(const Vector3 &a, const Vector3 &b, const Vector3 &c, const Vector3 &d) {
			return (b - a).Cross(c - a).Dot(d - a);
		}

		Vector3 ParticleLerp(const Vector3 &a, const Vector3 &b, float t) {
			return a + (b - a) * t;
		}

		// The nearest surface point of a shape at the origin of its own frame,
		// as for ClosestOnCollider.
		void ClosestLocal(
			ColliderShape shape,
			const Vector3 &size,
			const Vector3 &point,
			Vector3 &surface,
			Vector3 &normal,
			float &depth
		) {
			switch (shape) {
			case ColliderShape::Sphere:
			case ColliderShape::Capsule: {
				Vector3 centre;
				if (shape == ColliderShape::Capsule) centre.Y = std::clamp(point.Y, -size.Y, size.Y);
				const Vector3 offset = point - centre;
				const float distance = ParticleLength(offset);
				normal = distance > 1e-9f ? offset / distance : Vector3(0, 1, 0);
				surface = centre + normal * size.X;
				depth = size.X - distance;
				return;
			}
			case ColliderShape::Plane:
				normal = Vector3(0, 1, 0);
				surface = Vector3(point.X, 0, point.Z);
				depth = -point.Y;
				return;
			case ColliderShape::Box: {
				const Vector3 &h = size;
				const Vector3 clamped(
					std::clamp(point.X, -h.X, h.X),
					std::clamp(point.Y, -h.Y, h.Y),
					std::clamp(point.Z, -h.Z, h.Z)
				);
				if (clamped == point) {
					// Inside: out through the nearest face.
					const float faces[3] = {
						h.X - std::abs(point.X), h.Y - std::abs(point.Y), h.Z - std::abs(point.Z)
					};
					const int axis =
						faces[0] <= faces[1] && faces[0] <= faces[2] ? 0 : (faces[1] <= faces[2] ? 1 : 2);
					surface = point;
					if (axis == 0) {
						normal = Vector3(point.X < 0 ? -1.0f : 1.0f, 0, 0);
						surface.X = normal.X * h.X;
					} else if (axis == 1) {
						normal = Vector3(0, point.Y < 0 ? -1.0f : 1.0f, 0);
						surface.Y = normal.Y * h.Y;
					} else {
						normal = Vector3(0, 0, point.Z < 0 ? -1.0f : 1.0f);
						surface.Z = normal.Z * h.Z;
					}
					depth = faces[axis];
					return;
				}
				const Vector3 offset = point - clamped;
				const float distance = ParticleLength(offset);
				surface = clamped;
				normal = offset / distance;
				depth = -distance;
				return;
			}
			}
		}

		// The first time in [0, 1] at which the segment from `a` to `b` enters
		// a sphere of `radius` at `centre`, or a negative number.
		float EnterSphere(const Vector3 &a, const Vector3 &b, const Vector3 &centre, float radius) {
			const Vector3 d = b - a, m = a - centre;
			const float qa = d.Dot(d), qb = m.Dot(d), qc = m.Dot(m) - radius * radius;
			if (qc <= 0.0f || qa < 1e-18f) return -1.0f;
			const float disc = qb * qb - qa * qc;
			if (disc < 0.0f) return -1.0f;
			const float t = (-qb - std::sqrt(disc)) / qa;
			return t >= 0.0f && t <= 1.0f ? t : -1.0f;
		}

		// The first time in [0, 1] at which the segment from `a` to `b` (in a
		// shape's own frame) enters the shape grown by `grow`, or a negative
		// number when it does not or starts inside.
		float
		Enter(ColliderShape shape, const Vector3 &size, float grow, const Vector3 &a, const Vector3 &b) {
			switch (shape) {
			case ColliderShape::Sphere:
				return EnterSphere(a, b, Vector3(), size.X + grow);
			case ColliderShape::Capsule: {
				const float r = size.X + grow, half = size.Y;
				float best = -1.0f;
				auto keep = [&](float t) {
					if (t >= 0.0f && t <= 1.0f && (best < 0.0f || t < best)) best = t;
				};
				// The side: a cylinder about Y, between the caps.
				const float dx = b.X - a.X, dz = b.Z - a.Z;
				const float qa = dx * dx + dz * dz, qb = a.X * dx + a.Z * dz,
							qc = a.X * a.X + a.Z * a.Z - r * r;
				if (qc > 0.0f && qa > 1e-18f) {
					const float disc = qb * qb - qa * qc;
					if (disc >= 0.0f) {
						const float t = (-qb - std::sqrt(disc)) / qa;
						const float y = a.Y + (b.Y - a.Y) * t;
						if (y >= -half && y <= half) keep(t);
					}
				}
				keep(EnterSphere(a, b, Vector3(0, half, 0), r));
				keep(EnterSphere(a, b, Vector3(0, -half, 0), r));
				return best;
			}
			case ColliderShape::Box: {
				// The box grown by `grow` on every side; its rounded corners are
				// left to the nearest-point push that follows.
				const float lo[3] = {-size.X - grow, -size.Y - grow, -size.Z - grow};
				const float hi[3] = {size.X + grow, size.Y + grow, size.Z + grow};
				const float pa[3] = {a.X, a.Y, a.Z}, pd[3] = {b.X - a.X, b.Y - a.Y, b.Z - a.Z};
				bool inside = true;
				for (int k = 0; k < 3; ++k)
					inside = inside && pa[k] > lo[k] && pa[k] < hi[k];
				if (inside) return -1.0f;
				float enter = 0.0f, leave = 1.0f;
				for (int k = 0; k < 3; ++k) {
					if (std::abs(pd[k]) < 1e-12f) {
						if (pa[k] < lo[k] || pa[k] > hi[k]) return -1.0f;
						continue;
					}
					float t0 = (lo[k] - pa[k]) / pd[k], t1 = (hi[k] - pa[k]) / pd[k];
					if (t0 > t1) std::swap(t0, t1);
					enter = std::max(enter, t0);
					leave = std::min(leave, t1);
					if (enter > leave) return -1.0f;
				}
				return enter;
			}
			case ColliderShape::Plane:
				if (a.Y < grow || b.Y >= grow) return -1.0f;
				return (a.Y - grow) / (a.Y - b.Y);
			}
			return -1.0f;
		}

		// The closest points between segments p1-q1 and p2-q2, as parameters
		// along each (Ericson, Real-Time Collision Detection, 5.1.9).
		void ClosestSegments(
			const Vector3 &p1, const Vector3 &q1, const Vector3 &p2, const Vector3 &q2, float &s, float &t
		) {
			const Vector3 d1 = q1 - p1, d2 = q2 - p2, r = p1 - p2;
			const float a = d1.Dot(d1), e = d2.Dot(d2), f = d2.Dot(r);
			if (a <= 1e-12f && e <= 1e-12f) {
				s = t = 0.0f;
				return;
			}
			if (a <= 1e-12f) {
				s = 0.0f;
				t = std::clamp(f / e, 0.0f, 1.0f);
				return;
			}
			const float c = d1.Dot(r);
			if (e <= 1e-12f) {
				t = 0.0f;
				s = std::clamp(-c / a, 0.0f, 1.0f);
				return;
			}
			const float b = d1.Dot(d2), denom = a * e - b * b;
			s = denom > 1e-12f ? std::clamp((b * f - c * e) / denom, 0.0f, 1.0f) : 0.0f;
			t = (b * s + f) / e;
			if (t < 0.0f) {
				t = 0.0f;
				s = std::clamp(-c / a, 0.0f, 1.0f);
			} else if (t > 1.0f) {
				t = 1.0f;
				s = std::clamp((b - c) / a, 0.0f, 1.0f);
			}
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
		float dt, const Settings &settings, std::span<const Collider> colliders, const SubstepHook &after
	) {
		if (!(dt > 0.0f) || Positions.empty()) return 0;
		const int substeps = std::clamp(settings.Substeps, 1, 64);
		const float h = dt / float(substeps);

		Touching.assign(Positions.size(), 0);
		ColliderImpulses.assign(colliders.size(), Vector3());
		ColliderShoves.assign(colliders.size(), Vector3());
		Grounds.assign(Positions.size(), Vector3());

		// A shape that jumped further than the sweep limit is where it landed
		// for the whole step.
		std::vector<Collider> moving(colliders.begin(), colliders.end());
		for (Collider &c : moving)
			if (c.From && ParticleLength(c.Frame.Position - c.From->Position) > settings.SweepLimit)
				c.From.reset();

		for (int s = 0; s < substeps; ++s) {
			SubstepShoves = ColliderShoves;
			const float from = float(s) / float(substeps), to = float(s + 1) / float(substeps);
			Substep(h, settings, moving, from, to);
			if (after) after(h, from, to);
		}

		// What the contacts moved each pushable shape, as momentum over the step.
		for (size_t c = 0; c < colliders.size(); ++c)
			if (colliders[c].Mass > 0.0f) ColliderImpulses[c] = ColliderShoves[c] * (colliders[c].Mass / dt);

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
		LinkLambdas.assign(Links.size(), 0.0f);
		TetherLambdas.assign(Tethers.size(), 0.0f);
		VolumeLambdas.assign(Volumes.size(), 0.0f);
		GroupLambdas.assign(VolumeGroups.size(), 0.0f);
		GroupGradients.assign(n, Vector3());
		for (int iteration = 0; iteration < std::clamp(settings.Iterations, 1, 64); ++iteration) {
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
		const size_t n = Positions.size();
		const float grow = settings.Thickness;
		const float mu = std::max(0.0f, settings.Friction);
		for (size_t round = 0; round < 2 * colliders.size(); ++round) {
			const size_t ci = round % colliders.size();
			if ((colliders[ci].Mass > 0.0f) != (round >= colliders.size())) continue;
			const Collider &collider = colliders[ci];
			const CFrame end = collider.From ? Between(*collider.From, collider.Frame, to) : collider.Frame;
			const CFrame start =
				collider.From ? Between(*collider.From, collider.Frame, from) : collider.Frame;
			const float friction = collider.Friction >= 0.0f ? collider.Friction : mu;
			const float shoveWeight = ShoveWeight(collider);
			for (size_t i = 0; i < n; ++i) {
				if (InverseMasses[i] == 0.0f || Weights[i] == 0.0f) continue;
				if (i < Collides.size() && !Collides[i]) continue;
				const Vector3 shove = ColliderShoves[ci];
				const Vector3 a = start.PointToObjectSpace(Previous[i] - SubstepShoves[ci]);
				const Vector3 b = end.PointToObjectSpace(Positions[i] - shove);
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
				// Out the nearest way from where it is now; false when clear.
				auto nearestOut = [&]() {
					ClosestLocal(collider.Shape, collider.Size, b, surface, normal, depth);
					if (depth + grow <= 0.0f) return false;
					placed = b + normal * (depth + grow);
					return true;
				};
				// A path through the thickness alone never reached the shape, so
				// there is nothing to go through. Cloth drawn past a shape moving
				// at under half its speed slides over its skin the nearest way: a tablecloth pulled from
				// under a cup passes beneath its edge (lifting it) instead of
				// catching on the side of its skin. A shape sweeping into slower
				// cloth carries what its skin meets on the side it came from, so
				// a sheet holds a brick narrower than its cells.
				auto skims = [&]() {
					const float own = ParticleLength(Positions[i] - Previous[i]);
					const float shape =
						ParticleLength(end.Position - start.Position + shove - SubstepShoves[ci]);
					return own > 2.0f * shape && Enter(collider.Shape, collider.Size, 0.0f, a, b) < 0.0f;
				};
				if (depth > 0.0f) {
					// Began inside the shape itself (it was placed or jumped
					// there).
					if (!nearestOut()) continue;
				} else if (depth + grow >= 0.0f) {
					// Began touching: stays on that side. Resting on a fixed
					// shape counts as held by it.
					if (shoveWeight == 0.0f) Grounds[i] = end.VectorToWorldSpace(normal);
					if (skims()) {
						if (!nearestOut()) continue;
					} else
						keepOutside(surface + normal * grow, normal);
				} else {
					const float t = Enter(collider.Shape, collider.Size, grow, a, b);
					if (t < 0.0f || skims()) {
						// Missed by rounding at a grazing touch, or skimmed.
						if (!nearestOut()) continue;
					} else {
						// Came in from outside: back onto the plane where it entered,
						// keeping its sliding.
						const Vector3 hit = ParticleLerp(a, b, t);
						ClosestLocal(collider.Shape, collider.Size, hit, surface, normal, depth);
						keepOutside(hit, normal);
					}
				}
				// Untouched this pass: nothing to do, unless an earlier pass of
				// this substep pushed it and this one rubs.
				float &pushes = Pushes[ci * n + i];
				if (placed == b && (!last || pushes == 0.0f)) continue;
				const Vector3 pushed = placed - b;
				const float push = ParticleLength(pushed);
				pushes += push;
				// Friction once a substep, on the last pass, against everything
				// the shape pushed this substep: rubbing on every pass would
				// hold the cloth several times harder than Coulomb says.
				if (last && friction > 0.0f) {
					const Vector3 n0 = push > 1e-12f ? pushed / push : normal;
					const Vector3 motion = placed - a;
					const Vector3 slide = motion - n0 * motion.Dot(n0);
					placed = Rub(placed, slide, pushes, friction);
				}
				// A shape with a mass takes its share of the correction (push and
				// rub alike) the other way, and all of what would press the
				// particle into a fixed shape.
				Vector3 correction = placed - b;
				if (shoveWeight > 0.0f) {
					const Vector3 world = end.VectorToWorldSpace(correction);
					const Vector3 held = Held(uint32_t(i), world);
					const float share = Weights[i] / (Weights[i] + shoveWeight);
					ColliderShoves[ci] = ColliderShoves[ci] - held - (world - held) * (1.0f - share);
					correction = end.VectorToObjectSpace((world - held) * share);
				}
				Positions[i] = end.PointToWorldSpace(b + correction) + shove;
				if (shoveWeight == 0.0f && push > 0.0f) Grounds[i] = end.VectorToWorldSpace(pushed / push);
				Touching[i] = 1;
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
		for (size_t ci = 0; ci < colliders.size(); ++ci) {
			const Collider &collider = colliders[ci];
			if (collider.Shape == ColliderShape::Box) {
				CollideEdgesWithBox(settings, collider, ci, from, to);
				continue;
			}
			const float shoveWeight = ShoveWeight(collider);
			if (collider.Shape != ColliderShape::Sphere && collider.Shape != ColliderShape::Capsule) continue;
			const CFrame end = collider.From ? Between(*collider.From, collider.Frame, to) : collider.Frame;
			const CFrame start =
				collider.From ? Between(*collider.From, collider.Frame, from) : collider.Frame;
			const float reach = collider.Size.X + settings.Thickness;
			const Vector3 top(0, collider.Shape == ColliderShape::Capsule ? collider.Size.Y : 0.0f, 0);
			const Vector3 bottom = top * -1.0f;
			for (const Link &link : Links) {
				if (link.Torn || link.Kind != LinkKind::Stretch) continue;
				if ((link.A < Collides.size() && !Collides[link.A]) ||
					(link.B < Collides.size() && !Collides[link.B]))
					continue;
				if (Weights[link.A] + Weights[link.B] == 0.0f) continue;
				const Vector3 shove = ColliderShoves[ci];
				const Vector3 a = end.PointToObjectSpace(Positions[link.A] - shove);
				const Vector3 b = end.PointToObjectSpace(Positions[link.B] - shove);
				float s = 0.0f, u = 0.0f;
				ClosestSegments(a, b, bottom, top, s, u);
				// The ends are tested as particles already.
				if (s <= 0.0f || s >= 1.0f) continue;
				const Vector3 offset = ParticleLerp(a, b, s) - ParticleLerp(bottom, top, u);
				if (offset.MagnitudeSquared() >= reach * reach) continue;
				// Only a shape between two particles that both stand clear of it:
				// where an end touches, the particles' own test (with its
				// friction) holds the cloth, and lifting the end here would
				// leave it nothing to rub against.
				auto clear = [&](const Vector3 &end) {
					float ps = 0.0f, pu = 0.0f;
					ClosestSegments(end, end, bottom, top, ps, pu);
					return (end - ParticleLerp(bottom, top, pu)).MagnitudeSquared() > reach * reach * 1.0001f;
				};
				if (!clear(a) || !clear(b)) continue;
				// The side the link was on at the substep's start.
				const Vector3 pa = start.PointToObjectSpace(Previous[link.A] - SubstepShoves[ci]);
				const Vector3 pb = start.PointToObjectSpace(Previous[link.B] - SubstepShoves[ci]);
				float ps = 0.0f, pu = 0.0f;
				ClosestSegments(pa, pb, bottom, top, ps, pu);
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
				const Vector3 push = normal * gap;
				const Vector3 out = end.VectorToWorldSpace(normal);
				const float wa = WeightAgainst(link.A, shoveWeight, out),
							wb = WeightAgainst(link.B, shoveWeight, out);
				const float scale = 1.0f / (wa * (1.0f - s) * (1.0f - s) + wb * s * s + shoveWeight);
				const Vector3 da = push * (wa * (1.0f - s) * scale), db = push * (wb * s * scale);
				Positions[link.A] = end.PointToWorldSpace(a + da) + shove;
				Positions[link.B] = end.PointToWorldSpace(b + db) + shove;
				ColliderShoves[ci] =
					ColliderShoves[ci] - end.VectorToWorldSpace(push) * (shoveWeight * scale);
				Touching[link.A] = Touching[link.B] = 1;
			}
		}
	}

	void ParticleSystem::CollideEdgesWithBox(
		const Settings &settings, const Collider &collider, size_t index, float from, float to
	) {
		// A box smaller than the particle spacing (a brick) slips between two
		// particles; the link between them is held off it instead. Distance
		// to a convex box is convex along a line, so the link's nearest point
		// is found by a ternary search; out is back to the side of the box the
		// link was on when the substep began.
		const CFrame end = collider.From ? Between(*collider.From, collider.Frame, to) : collider.Frame;
		const CFrame start = collider.From ? Between(*collider.From, collider.Frame, from) : collider.Frame;
		const Vector3 &h = collider.Size;
		const float reach = settings.Thickness;
		auto distance = [&](const Vector3 &p) {
			const Vector3 q(std::abs(p.X) - h.X, std::abs(p.Y) - h.Y, std::abs(p.Z) - h.Z);
			const Vector3 outside(std::max(q.X, 0.0f), std::max(q.Y, 0.0f), std::max(q.Z, 0.0f));
			return ParticleLength(outside) + std::min(std::max({q.X, q.Y, q.Z}), 0.0f);
		};
		auto nearest = [&](const Vector3 &a, const Vector3 &b) {
			float lo = 0.0f, hi = 1.0f;
			for (int k = 0; k < 24; ++k) {
				const float m1 = lo + (hi - lo) / 3.0f, m2 = hi - (hi - lo) / 3.0f;
				if (distance(ParticleLerp(a, b, m1)) <= distance(ParticleLerp(a, b, m2)))
					hi = m2;
				else
					lo = m1;
			}
			return (lo + hi) * 0.5f;
		};
		for (const Link &link : Links) {
			if (link.Torn || link.Kind != LinkKind::Stretch) continue;
			if (Weights[link.A] + Weights[link.B] == 0.0f) continue;
			const float shoveWeight = ShoveWeight(collider);
			const Vector3 shove = ColliderShoves[index];
			const Vector3 a = end.PointToObjectSpace(Positions[link.A] - shove);
			const Vector3 b = end.PointToObjectSpace(Positions[link.B] - shove);
			const float s = nearest(a, b);
			const Vector3 point = ParticleLerp(a, b, s);
			const float inner = distance(point);
			if (inner >= reach || s <= 0.0f || s >= 1.0f) continue;
			// Where an end touches about as deep as the link does anywhere (a
			// link lying along a face), the particles' own test holds it. A link
			// bent round an edge dips deeper than its ends and is held off here,
			// or a fast brick slips between particles caught on its sides.
			const float da = distance(a), db = distance(b);
			if ((da <= reach || db <= reach) && std::min(da, db) <= inner + reach * 0.25f) continue;
			// The side the link was on at the substep's start.
			const Vector3 pa = start.PointToObjectSpace(Previous[link.A] - SubstepShoves[index]);
			const Vector3 pb = start.PointToObjectSpace(Previous[link.B] - SubstepShoves[index]);
			Vector3 surface, normal;
			float depth = 0.0f;
			ClosestLocal(collider.Shape, h, ParticleLerp(pa, pb, nearest(pa, pb)), surface, normal, depth);
			if (depth > 0.0f) ClosestLocal(collider.Shape, h, point, surface, normal, depth);
			const float gap = reach - (point - surface).Dot(normal);
			if (gap <= 0.0f) continue;
			const Vector3 push = normal * gap;
			const Vector3 out = end.VectorToWorldSpace(normal);
			const float wa = WeightAgainst(link.A, shoveWeight, out),
						wb = WeightAgainst(link.B, shoveWeight, out);
			const float scale = 1.0f / (wa * (1.0f - s) * (1.0f - s) + wb * s * s + shoveWeight);
			Positions[link.A] = end.PointToWorldSpace(a + push * (wa * (1.0f - s) * scale)) + shove;
			Positions[link.B] = end.PointToWorldSpace(b + push * (wb * s * scale)) + shove;
			ColliderShoves[index] =
				ColliderShoves[index] - end.VectorToWorldSpace(push) * (shoveWeight * scale);
			Touching[link.A] = Touching[link.B] = 1;
		}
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
		const float reach = settings.Thickness;
		for (size_t ci = 0; ci < colliders.size(); ++ci) {
			const Collider &collider = colliders[ci];
			if (collider.Shape == ColliderShape::Plane) continue;
			const float shoveWeight = ShoveWeight(collider);
			const CFrame end = collider.From ? Between(*collider.From, collider.Frame, to) : collider.Frame;
			const CFrame start =
				collider.From ? Between(*collider.From, collider.Frame, from) : collider.Frame;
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
			for (const auto &face : Faces) {
				const uint32_t i = face[0], j = face[1], k = face[2];
				if (Weights[i] + Weights[j] + Weights[k] == 0.0f) continue;
				const Vector3 shove = ColliderShoves[ci];
				const Vector3 p[3] = {
					end.PointToObjectSpace(Positions[i] - shove),
					end.PointToObjectSpace(Positions[j] - shove),
					end.PointToObjectSpace(Positions[k] - shove)
				};
				// Far from the shape: nothing to do.
				const Vector3 centre = (p[0] + p[1] + p[2]) / 3.0f;
				const float span = std::max(
					{ParticleLength(p[0] - centre),
					 ParticleLength(p[1] - centre),
					 ParticleLength(p[2] - centre)}
				);
				if (ParticleLength(centre) > bound + span + reach) continue;
				const Vector3 q[3] = {
					start.PointToObjectSpace(Previous[i] - SubstepShoves[ci]),
					start.PointToObjectSpace(Previous[j] - SubstepShoves[ci]),
					start.PointToObjectSpace(Previous[k] - SubstepShoves[ci])
				};
				Vector3 normal = (p[1] - p[0]).Cross(p[2] - p[0]);
				const float area = ParticleLength(normal);
				if (area < 1e-12f) continue;
				normal = normal / area;
				const Vector3 was = (q[1] - q[0]).Cross(q[2] - q[0]);
				for (const auto &[point, radius] : points) {
					// Inside the face's prism only: its edges and corners are the
					// links' and particles' own tests.
					Vector3 weights;
					{
						const Vector3 v0 = p[1] - p[0], v1 = p[2] - p[0], v2 = point - p[0];
						const float d00 = v0.Dot(v0), d01 = v0.Dot(v1), d11 = v1.Dot(v1), d20 = v2.Dot(v0),
									d21 = v2.Dot(v1);
						const float denom = d00 * d11 - d01 * d01;
						if (std::abs(denom) < 1e-18f) continue;
						const float v = (d11 * d20 - d01 * d21) / denom, u = (d00 * d21 - d01 * d20) / denom;
						weights = Vector3(1.0f - v - u, v, u);
					}
					if (weights.X <= 0.0f || weights.Y <= 0.0f || weights.Z <= 0.0f) continue;
					const float height = (point - p[0]).Dot(normal);
					const float wanted = radius + reach;
					// The side the point was on, by the face as it was. A point
					// now on the other side, however far, crossed the face in
					// this substep and goes back.
					float side = (point - q[0]).Dot(was);
					if (std::abs(side) < 1e-12f) side = height;
					const float sign = side >= 0.0f ? 1.0f : -1.0f;
					if (height * sign >= wanted) continue;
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
					float denom = shoveWeight;
					for (int c = 0; c < 3; ++c)
						denom += w[c] * b[c] * b[c];
					if (denom < 1e-12f) continue;
					const uint32_t ids[3] = {i, j, k};
					for (int c = 0; c < 3; ++c) {
						const Vector3 moved = p[c] - normal * (sign * gap * w[c] * b[c] / denom);
						Positions[ids[c]] = end.PointToWorldSpace(moved) + shove;
						Touching[ids[c]] = 1;
					}
					ColliderShoves[ci] = ColliderShoves[ci] +
										 end.VectorToWorldSpace(normal) * (sign * gap * shoveWeight / denom);
					break;
				}
			}
		}
	}

	void ParticleSystem::CollideSelf(float thickness, float friction) {
		const size_t n = Positions.size();
		if (n < 2 || !(thickness > 0.0f)) return;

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
		// visiting order never depends on memory layout.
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
		BucketItems.resize(n);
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
		for (uint32_t i = 0; i < n; ++i) {
			int64_t cx, cy, cz;
			cellOf(Positions[i], cx, cy, cz);
			uint32_t seen[27];
			int seenCount = 0;
			for (int64_t dx = -1; dx <= 1; ++dx)
				for (int64_t dy = -1; dy <= 1; ++dy)
					for (int64_t dz = -1; dz <= 1; ++dz) {
						const uint32_t b = bucketOf(cx + dx, cy + dy, cz + dz);
						// Two neighbouring cells can share a bucket; visit it once.
						if (std::find(seen, seen + seenCount, b) != seen + seenCount) continue;
						seen[seenCount++] = b;
						for (uint32_t k = BucketStart[b]; k < BucketStart[b + 1]; ++k) {
							const uint32_t j = BucketItems[k];
							if (j <= i || linked(i, j)) continue;
							// Pairs built close together are a surface's own neighbours.
							if (ParticleLength(RestPositions[j] - RestPositions[i]) < minimum) continue;
							const float wi = Weights[i], wj = Weights[j];
							if (wi + wj == 0.0f) continue;
							const Vector3 d = Positions[j] - Positions[i];
							const float distance = ParticleLength(d);
							if (distance >= minimum || distance < 1e-9f) continue;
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
							const Vector3 relative =
								(Positions[j] - Previous[j]) - (Positions[i] - Previous[i]);
							const Vector3 slide = relative - normal * relative.Dot(normal);
							const float length = ParticleLength(slide);
							if (length > 1e-12f && mu > 0.0f) {
								const Vector3 hold =
									slide * (std::min(mu * overlap / length, 1.0f) / (wi + wj));
								Positions[i] = Positions[i] + hold * wi;
								Positions[j] = Positions[j] - hold * wj;
							}
						}
					}
		}
	}

}
