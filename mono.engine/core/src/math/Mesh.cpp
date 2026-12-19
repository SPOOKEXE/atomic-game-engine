// See `engine/core/math/Mesh.hpp`.

#include <engine/core/math/Mesh.hpp>
#include <engine/core/math/Triangles.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <map>

namespace engine::core::math::mesh {

	namespace {
		float Length(const Vector3 &v) {
			return std::sqrt(v.MagnitudeSquared());
		}

		Vector3 Unit(const Vector3 &v, const Vector3 &fallback) {
			const float l = Length(v);
			return l > 1e-9f ? v / l : fallback;
		}

		Vector3 Perpendicular(const Vector3 &axis) {
			const Vector3 other = std::abs(axis.Y) < 0.9f ? Vector3(0, 1, 0) : Vector3(1, 0, 0);
			return Unit(axis.Cross(other), Vector3(1, 0, 0));
		}

		// Newell's method: a loop's mean normal.
		Vector3 LoopNormal(std::span<const Vector3> loop) {
			Vector3 n;
			for (size_t i = 0; i < loop.size(); ++i) {
				const Vector3 &a = loop[i], &b = loop[(i + 1) % loop.size()];
				n = n +
					Vector3((a.Y - b.Y) * (a.Z + b.Z), (a.Z - b.Z) * (a.X + b.X), (a.X - b.X) * (a.Y + b.Y));
			}
			return Unit(n, Vector3(0, 0, 1));
		}

		// A ring-to-ring band: `rings` rings of `sides` vertices from `first`.
		// Faces point outward when each ring runs counter-clockwise about the
		// direction the rings advance in.
		void
		Band(std::vector<uint32_t> &out, uint32_t first, uint32_t rings, uint32_t sides, bool closedAlong) {
			const uint32_t spans = closedAlong ? rings : rings - 1;
			for (uint32_t r = 0; r < spans; ++r) {
				const uint32_t a = first + r * sides, b = first + ((r + 1) % rings) * sides;
				for (uint32_t s = 0; s < sides; ++s) {
					const uint32_t s1 = (s + 1) % sides;
					out.insert(out.end(), {a + s, b + s1, b + s, a + s, a + s1, b + s1});
				}
			}
		}

		// SplitMix32-style hash: a deterministic stream from a seed and an index.
		float Draw(uint32_t seed, uint32_t index) {
			uint32_t x = seed * 0x9E3779B9u + index * 0x85EBCA6Bu + 0x6A09E667u;
			x ^= x >> 16;
			x *= 0x7FEB352Du;
			x ^= x >> 15;
			x *= 0x846CA68Bu;
			x ^= x >> 16;
			return float(x >> 8) / float(1u << 24);
		}
	}

	Mesh FromView(const MeshView &view) {
		Mesh mesh;
		mesh.Positions.reserve(view.VertexCount);
		for (uint32_t v = 0; v < view.VertexCount; ++v)
			mesh.Positions.push_back(view.Position(v));
		mesh.Indices.reserve(view.IndexCount);
		for (uint32_t i = 0; i < view.IndexCount; ++i)
			mesh.Indices.push_back(view.Index(i));
		return mesh;
	}

	std::vector<Vector3> NormalSums(
		std::span<const Vector3> positions,
		std::span<const uint32_t> triangles,
		std::span<const uint32_t> weld
	) {
		std::vector<Vector3> sums(positions.size());
		// Plain floats over raw pointers, the same arithmetic in the same
		// order as `(b - a).Cross(c - a)`: a drawn cloth's normals are summed
		// every step, and on `dev` the calls per triangle were most of it.
		const size_t count = positions.size(), welded = weld.size();
		const Vector3 *at = positions.data();
		const uint32_t *corners = triangles.data();
		const uint32_t *slots = weld.data();
		Vector3 *into = sums.data();
		for (size_t t = 0; t + 2 < triangles.size(); t += 3) {
			const uint32_t a = corners[t], b = corners[t + 1], c = corners[t + 2];
			if (a >= count || b >= count || c >= count) continue;
			const float abX = at[b].X - at[a].X, abY = at[b].Y - at[a].Y, abZ = at[b].Z - at[a].Z;
			const float acX = at[c].X - at[a].X, acY = at[c].Y - at[a].Y, acZ = at[c].Z - at[a].Z;
			const float x = abY * acZ - abZ * acY;
			const float y = abZ * acX - abX * acZ;
			const float z = abX * acY - abY * acX;
			const uint32_t three[3] = {
				a < welded ? slots[a] : a,
				b < welded ? slots[b] : b,
				c < welded ? slots[c] : c,
			};
			for (const uint32_t corner : three)
				if (corner < count) {
					into[corner].X = into[corner].X + x;
					into[corner].Y = into[corner].Y + y;
					into[corner].Z = into[corner].Z + z;
				}
		}
		return sums;
	}

	std::vector<Vector3> Resample(std::span<const Vector3> loop, uint32_t count) {
		std::vector<Vector3> out;
		if (loop.empty() || count == 0) return out;
		std::vector<float> lengths(loop.size());
		float total = 0.0f;
		for (size_t i = 0; i < loop.size(); ++i) {
			lengths[i] = Length(loop[(i + 1) % loop.size()] - loop[i]);
			total += lengths[i];
		}
		size_t segment = 0;
		float along = 0.0f;
		for (uint32_t k = 0; k < count; ++k) {
			const float target = total * float(k) / float(count);
			while (segment + 1 < loop.size() && along + lengths[segment] < target) {
				along += lengths[segment];
				++segment;
			}
			const Vector3 &a = loop[segment], &b = loop[(segment + 1) % loop.size()];
			const float t = lengths[segment] > 0.0f ? (target - along) / lengths[segment] : 0.0f;
			out.push_back(a + (b - a) * t);
		}
		return out;
	}

	Mesh Tube(std::span<const Vector3> path, float radius, uint32_t sides, bool closed) {
		Mesh mesh;
		sides = std::clamp<uint32_t>(sides, 3, 256);
		if (path.size() < 2) return mesh;
		// Frames carried along the path by the least turn, so the tube never twists.
		Vector3 previousTangent = Unit(path[1] - path[0], Vector3(0, 1, 0));
		Vector3 normal = Perpendicular(previousTangent);
		for (size_t i = 0; i < path.size(); ++i) {
			const Vector3 forward = i + 1 < path.size()
										? path[i + 1] - path[i]
										: (closed ? path[0] - path[i] : path[i] - path[i - 1]);
			const Vector3 back =
				i > 0 ? path[i] - path[i - 1] : (closed ? path[i] - path[path.size() - 1] : forward);
			const Vector3 tangent =
				Unit(Unit(forward, previousTangent) + Unit(back, previousTangent), previousTangent);
			normal = Unit(normal - tangent * normal.Dot(tangent), Perpendicular(tangent));
			const Vector3 binormal = tangent.Cross(normal);
			for (uint32_t s = 0; s < sides; ++s) {
				const float angle = 2.0f * 3.14159265f * float(s) / float(sides);
				mesh.Positions.push_back(
					path[i] + (normal * std::cos(angle) + binormal * std::sin(angle)) * radius
				);
			}
			previousTangent = tangent;
		}
		Band(mesh.Indices, 0, uint32_t(path.size()), sides, closed);
		return mesh;
	}

	Mesh Lathe(std::span<const Vector3> profile, uint32_t sides) {
		Mesh mesh;
		sides = std::clamp<uint32_t>(sides, 3, 256);
		if (profile.size() < 2) return mesh;
		for (const Vector3 &p : profile) {
			for (uint32_t s = 0; s < sides; ++s) {
				const float angle = 2.0f * 3.14159265f * float(s) / float(sides);
				mesh.Positions.emplace_back(p.X * std::cos(angle), p.Y, -p.X * std::sin(angle));
			}
		}
		Band(mesh.Indices, 0, uint32_t(profile.size()), sides, false);
		return mesh;
	}

	Mesh Cap(std::span<const Vector3> loop, float dome) {
		Mesh mesh;
		if (loop.size() < 3) return mesh;
		mesh.Positions.assign(loop.begin(), loop.end());
		Vector3 centre;
		for (const Vector3 &p : loop)
			centre = centre + p;
		centre = centre / float(loop.size());
		const Vector3 normal = LoopNormal(loop);
		const uint32_t apex = uint32_t(mesh.Positions.size());
		mesh.Positions.push_back(centre + normal * dome);
		for (uint32_t i = 0; i < loop.size(); ++i)
			mesh.Indices.insert(mesh.Indices.end(), {i, uint32_t((i + 1) % loop.size()), apex});
		return mesh;
	}

	Mesh Stitch(std::span<const Vector3> a, std::span<const Vector3> b) {
		Mesh mesh;
		if (a.size() < 3 || b.size() < 3) return mesh;
		const uint32_t count = uint32_t(std::max(a.size(), b.size()));
		const std::vector<Vector3> ra = Resample(a, count), rb = Resample(b, count);
		mesh.Positions = ra;
		mesh.Positions.insert(mesh.Positions.end(), rb.begin(), rb.end());
		Band(mesh.Indices, 0, 2, count, false);
		return mesh;
	}

	Mesh Merge(const Mesh &a, const Mesh &b) {
		Mesh mesh = a;
		const uint32_t offset = uint32_t(a.Positions.size());
		mesh.Positions.insert(mesh.Positions.end(), b.Positions.begin(), b.Positions.end());
		for (const uint32_t i : b.Indices)
			mesh.Indices.push_back(i + offset);
		return mesh;
	}

	Mesh Subdivide(const Mesh &mesh) {
		Mesh out;
		out.Positions = mesh.Positions;
		std::map<std::pair<uint32_t, uint32_t>, uint32_t> midpoints;
		auto mid = [&](uint32_t a, uint32_t b) {
			const auto key = std::minmax(a, b);
			const auto found = midpoints.find(key);
			if (found != midpoints.end()) return found->second;
			const uint32_t index = uint32_t(out.Positions.size());
			out.Positions.push_back((mesh.Positions[a] + mesh.Positions[b]) * 0.5f);
			midpoints[key] = index;
			return index;
		};
		for (size_t t = 0; t + 2 < mesh.Indices.size(); t += 3) {
			const uint32_t a = mesh.Indices[t], b = mesh.Indices[t + 1], c = mesh.Indices[t + 2];
			const uint32_t ab = mid(a, b), bc = mid(b, c), ca = mid(c, a);
			out.Indices.insert(out.Indices.end(), {a, ab, ca, ab, b, bc, ca, bc, c, ab, bc, ca});
		}
		return out;
	}

	Mesh Mirror(const Mesh &mesh, int axis) {
		Mesh reflected = mesh;
		for (Vector3 &p : reflected.Positions) {
			if (axis == 0)
				p.X = -p.X;
			else if (axis == 1)
				p.Y = -p.Y;
			else
				p.Z = -p.Z;
		}
		// A reflection turns faces inside out; swap two corners to undo it.
		for (size_t t = 0; t + 2 < reflected.Indices.size(); t += 3)
			std::swap(reflected.Indices[t + 1], reflected.Indices[t + 2]);
		return Weld(Merge(mesh, reflected), 1e-6f);
	}

	Mesh Weld(const Mesh &mesh, float tolerance) {
		Mesh out;
		const float cell = std::max(tolerance, 1e-9f);
		std::map<std::array<int64_t, 3>, uint32_t> seen;
		std::vector<uint32_t> remap(mesh.Positions.size());
		for (size_t i = 0; i < mesh.Positions.size(); ++i) {
			const Vector3 &p = mesh.Positions[i];
			const std::array<int64_t, 3> key{
				int64_t(std::llround(p.X / cell)),
				int64_t(std::llround(p.Y / cell)),
				int64_t(std::llround(p.Z / cell))
			};
			const auto found = seen.find(key);
			if (found != seen.end()) {
				remap[i] = found->second;
				continue;
			}
			remap[i] = uint32_t(out.Positions.size());
			seen[key] = remap[i];
			out.Positions.push_back(p);
		}
		for (size_t t = 0; t + 2 < mesh.Indices.size(); t += 3) {
			const uint32_t a = remap[mesh.Indices[t]], b = remap[mesh.Indices[t + 1]],
						   c = remap[mesh.Indices[t + 2]];
			if (a == b || b == c || a == c) continue;
			out.Indices.insert(out.Indices.end(), {a, b, c});
		}
		return out;
	}

	std::vector<SurfacePoint> Scatter(const Mesh &mesh, uint32_t count, uint32_t seed) {
		std::vector<SurfacePoint> out;
		const size_t triangleCount = mesh.Indices.size() / 3;
		if (triangleCount == 0 || Validate(mesh.View()) != MeshFault::None) return out;
		std::vector<float> cumulative(triangleCount);
		float total = 0.0f;
		for (size_t t = 0; t < triangleCount; ++t) {
			total += triangles::Area({
				mesh.Positions[mesh.Indices[t * 3]],
				mesh.Positions[mesh.Indices[t * 3 + 1]],
				mesh.Positions[mesh.Indices[t * 3 + 2]],
			});
			cumulative[t] = total;
		}
		if (!(total > 0.0f)) return out;
		for (uint32_t k = 0; k < count; ++k) {
			const float pick = Draw(seed, k * 3) * total;
			const size_t t = std::min<size_t>(
				size_t(std::upper_bound(cumulative.begin(), cumulative.end(), pick) - cumulative.begin()),
				triangleCount - 1
			);
			// Uniform over the triangle: fold the unit square's upper half back.
			float u = Draw(seed, k * 3 + 1), v = Draw(seed, k * 3 + 2);
			if (u + v > 1.0f) {
				u = 1.0f - u;
				v = 1.0f - v;
			}
			out.push_back({uint32_t(t), {1.0f - u - v, u, v}});
		}
		return out;
	}
}
