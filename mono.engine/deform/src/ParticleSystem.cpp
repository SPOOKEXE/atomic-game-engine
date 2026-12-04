// See `engine/deform/ParticleSystem.hpp`.

#include <engine/deform/ParticleSystem.hpp>

#include <algorithm>
#include <cmath>

namespace engine::deform {

	namespace {
		float Length(const Vector3 &v) {
			return std::sqrt(v.MagnitudeSquared());
		}

		// Six times the signed volume of the tetrahedron.
		float SixVolume(const Vector3 &a, const Vector3 &b, const Vector3 &c, const Vector3 &d) {
			return (b - a).Cross(c - a).Dot(d - a);
		}
	}

	uint32_t ParticleSystem::AddParticle(const Vector3 &position, float inverseMass) {
		Positions.push_back(position);
		Previous.push_back(position);
		RestPositions.push_back(position);
		InverseMasses.push_back(std::max(0.0f, inverseMass));
		return uint32_t(Positions.size() - 1);
	}

	void ParticleSystem::Connect(uint32_t a, uint32_t b, float compliance, LinkKind kind) {
		Links.push_back({a, b, Length(Positions[b] - Positions[a]), compliance, kind});
	}

	void ParticleSystem::Translate(const Vector3 &offset) {
		for (size_t i = 0; i < Positions.size(); ++i) {
			Positions[i] = Positions[i] + offset;
			Previous[i] = Previous[i] + offset;
		}
	}

	void ClosestOnCollider(
		const Collider &collider, const Vector3 &point, Vector3 &surface, Vector3 &normal, float &depth
	) {
		const CFrame &frame = collider.Frame;
		switch (collider.Shape) {
		case ColliderShape::Sphere:
		case ColliderShape::Capsule: {
			Vector3 centre = frame.Position;
			if (collider.Shape == ColliderShape::Capsule) {
				const Vector3 axis = frame.UpVector();
				const float t =
					std::clamp((point - frame.Position).Dot(axis), -collider.Size.Y, collider.Size.Y);
				centre = frame.Position + axis * t;
			}
			const Vector3 offset = point - centre;
			const float distance = Length(offset);
			normal = distance > 1e-9f ? offset / distance : frame.UpVector();
			surface = centre + normal * collider.Size.X;
			depth = collider.Size.X - distance;
			return;
		}
		case ColliderShape::Plane: {
			normal = frame.UpVector();
			const float height = (point - frame.Position).Dot(normal);
			surface = point - normal * height;
			depth = -height;
			return;
		}
		case ColliderShape::Box: {
			const Vector3 local = frame.PointToObjectSpace(point);
			const Vector3 &h = collider.Size;
			const Vector3 clamped(
				std::clamp(local.X, -h.X, h.X), std::clamp(local.Y, -h.Y, h.Y), std::clamp(local.Z, -h.Z, h.Z)
			);
			if (clamped == local) {
				// Inside: out through the nearest face.
				const float faces[3] = {
					h.X - std::abs(local.X), h.Y - std::abs(local.Y), h.Z - std::abs(local.Z)
				};
				const int axis =
					faces[0] <= faces[1] && faces[0] <= faces[2] ? 0 : (faces[1] <= faces[2] ? 1 : 2);
				Vector3 n, s = local;
				if (axis == 0) {
					n = Vector3(local.X < 0 ? -1.0f : 1.0f, 0, 0);
					s.X = n.X * h.X;
				} else if (axis == 1) {
					n = Vector3(0, local.Y < 0 ? -1.0f : 1.0f, 0);
					s.Y = n.Y * h.Y;
				} else {
					n = Vector3(0, 0, local.Z < 0 ? -1.0f : 1.0f);
					s.Z = n.Z * h.Z;
				}
				surface = frame.PointToWorldSpace(s);
				normal = frame.VectorToWorldSpace(n);
				depth = faces[axis];
				return;
			}
			const Vector3 offset = local - clamped;
			const float distance = Length(offset);
			surface = frame.PointToWorldSpace(clamped);
			normal = frame.VectorToWorldSpace(offset / distance);
			depth = -distance;
			return;
		}
		}
	}

	size_t ParticleSystem::Step(float dt, const Settings &settings, std::span<const Collider> colliders) {
		if (!(dt > 0.0f) || Positions.empty()) return 0;
		const int substeps = std::clamp(settings.Substeps, 1, 64);
		const float h = dt / float(substeps);
		for (int s = 0; s < substeps; ++s)
			Substep(h, settings, colliders);
		if (settings.SelfCollision) CollideSelf(settings.Thickness);

		size_t torn = 0;
		if (settings.TearStretch > 1.0f) {
			for (Link &link : Links) {
				if (link.Torn || (link.Kind != LinkKind::Stretch && link.Kind != LinkKind::Seam)) continue;
				if (Length(Positions[link.B] - Positions[link.A]) > link.Rest * settings.TearStretch) {
					link.Torn = true;
					++torn;
				}
			}
		}
		return torn;
	}

	void ParticleSystem::Substep(float h, const Settings &settings, std::span<const Collider> colliders) {
		const size_t n = Positions.size();
		const float keep = std::pow(std::clamp(settings.Damping, 0.0f, 1.0f), h);
		const float drag = 1.0f - std::exp(-std::max(0.0f, settings.WindDrag) * h);
		const Vector3 gravity = settings.Gravity * (h * h);

		// Predict.
		for (size_t i = 0; i < n; ++i) {
			if (InverseMasses[i] == 0.0f) {
				Previous[i] = Positions[i];
				continue;
			}
			Vector3 velocity = (Positions[i] - Previous[i]) * keep;
			velocity = velocity + (settings.Wind * h - velocity) * drag;
			Previous[i] = Positions[i];
			Positions[i] = Positions[i] + velocity + gravity;
		}

		// Pinned particles go on their targets first and weigh nothing to the
		// constraints, so links pull the cloth toward a pin instead of the pin
		// toward the cloth.
		Weights.assign(InverseMasses.begin(), InverseMasses.end());
		for (const Anchor &anchor : Anchors) {
			if (anchor.Particle >= n || anchor.Strength < 1.0f) continue;
			Positions[anchor.Particle] = anchor.Target;
			Weights[anchor.Particle] = 0.0f;
		}

		const float h2 = h * h;
		for (int iteration = 0; iteration < std::clamp(settings.Iterations, 1, 64); ++iteration) {
			for (const Link &link : Links) {
				if (link.Torn) continue;
				const float wa = Weights[link.A], wb = Weights[link.B];
				const float w = wa + wb;
				if (w == 0.0f) continue;
				const Vector3 d = Positions[link.B] - Positions[link.A];
				const float length = Length(d);
				if (length < 1e-9f) continue;
				if (link.Kind == LinkKind::Tether && length <= link.Rest) continue;
				const float lambda = (length - link.Rest) / (w + link.Compliance / h2);
				const Vector3 correction = d * (lambda / length);
				Positions[link.A] = Positions[link.A] + correction * wa;
				Positions[link.B] = Positions[link.B] - correction * wb;
			}
			for (const Volume &volume : Volumes) {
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
				const float lambda = -c / (wsum + volume.Compliance / h2);
				for (int k = 0; k < 4; ++k)
					*p[k] = *p[k] + g[k] * (lambda * w[k]);
			}
			for (const Cluster &cluster : Clusters) {
				if (cluster.Members.empty() || cluster.Shape.size() != cluster.Members.size()) continue;
				Vector3 centre;
				for (const uint32_t m : cluster.Members)
					centre = centre + Positions[m];
				centre = centre / float(cluster.Members.size());
				const float share = std::clamp(cluster.Share, 0.0f, 1.0f);
				for (size_t k = 0; k < cluster.Members.size(); ++k) {
					const uint32_t m = cluster.Members[k];
					if (Weights[m] == 0.0f) continue;
					Positions[m] = Positions[m] + (centre + cluster.Shape[k] - Positions[m]) * share;
				}
			}
		}

		// Anchors after links too: a partial pull acts on the solved position,
		// and a pin ends the substep exactly on its target.
		for (const Anchor &anchor : Anchors) {
			if (anchor.Particle >= n) continue;
			const float strength = std::clamp(anchor.Strength, 0.0f, 1.0f);
			Vector3 &p = Positions[anchor.Particle];
			p = p + (anchor.Target - p) * strength;
			if (strength >= 1.0f) Previous[anchor.Particle] = p;
		}

		// Colliders, with friction on the sliding part of the motion. A pinned
		// particle stays where its pin put it.
		for (const Collider &collider : colliders) {
			for (size_t i = 0; i < n; ++i) {
				if (InverseMasses[i] == 0.0f || Weights[i] == 0.0f) continue;
				Vector3 surface, normal;
				float depth = 0.0f;
				ClosestOnCollider(collider, Positions[i], surface, normal, depth);
				const float push = depth + settings.Thickness;
				if (push <= 0.0f) continue;
				Positions[i] = Positions[i] + normal * push;
				const Vector3 motion = Positions[i] - Previous[i];
				const Vector3 tangential = motion - normal * motion.Dot(normal);
				Previous[i] = Previous[i] + tangential * std::clamp(settings.Friction, 0.0f, 1.0f);
			}
		}
	}

	void ParticleSystem::CollideSelf(float thickness) {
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

		// A sorted cell list, so the visiting order does not depend on hashing.
		const float cell = thickness * 2.0f;
		auto key = [&](const Vector3 &p) {
			const int64_t x = int64_t(std::floor(p.X / cell)), y = int64_t(std::floor(p.Y / cell)),
						  z = int64_t(std::floor(p.Z / cell));
			return (uint64_t(x & 0x1FFFFF) << 42) | (uint64_t(y & 0x1FFFFF) << 21) | uint64_t(z & 0x1FFFFF);
		};
		std::vector<std::pair<uint64_t, uint32_t>> cells(n);
		for (uint32_t i = 0; i < n; ++i)
			cells[i] = {key(Positions[i]), i};
		std::sort(cells.begin(), cells.end());
		const float minimum = thickness * 2.0f;
		for (uint32_t i = 0; i < n; ++i) {
			const Vector3 p = Positions[i];
			const int64_t cx = int64_t(std::floor(p.X / cell)), cy = int64_t(std::floor(p.Y / cell)),
						  cz = int64_t(std::floor(p.Z / cell));
			for (int64_t dx = -1; dx <= 1; ++dx) {
				for (int64_t dy = -1; dy <= 1; ++dy) {
					for (int64_t dz = -1; dz <= 1; ++dz) {
						const uint64_t k = (uint64_t((cx + dx) & 0x1FFFFF) << 42) |
										   (uint64_t((cy + dy) & 0x1FFFFF) << 21) |
										   uint64_t((cz + dz) & 0x1FFFFF);
						auto it =
							std::lower_bound(cells.begin(), cells.end(), std::pair<uint64_t, uint32_t>{k, 0});
						for (; it != cells.end() && it->first == k; ++it) {
							const uint32_t j = it->second;
							if (j <= i || linked(i, j)) continue;
							// Pairs built close together are a surface's own neighbours.
							if (Length(RestPositions[j] - RestPositions[i]) < minimum) continue;
							const float wi = InverseMasses[i], wj = InverseMasses[j];
							if (wi + wj == 0.0f) continue;
							const Vector3 d = Positions[j] - Positions[i];
							const float distance = Length(d);
							if (distance >= minimum || distance < 1e-9f) continue;
							const Vector3 correction = d * ((minimum - distance) / (distance * (wi + wj)));
							Positions[i] = Positions[i] - correction * wi;
							Positions[j] = Positions[j] + correction * wj;
						}
					}
				}
			}
		}
	}
}
