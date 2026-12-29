// See `engine/scene/deform/MeshDeformKernels.hpp`. Every function here has a
// compute shader twin in `resources/shaders/deform-*.comp`; a change to one is
// a change to both.

#include <engine/core/math/TriangleTree.hpp>
#include <engine/core/math/Triangles.hpp>
#include <engine/scene/deform/MeshDeformKernels.hpp>

#include <glm/geometric.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <deque>
#include <limits>
#include <numbers>
#include <unordered_map>

namespace engine::scene::meshdeform {

	namespace {
		constexpr float PI = std::numbers::pi_v<float>;

		// A normal smooths over the triangles within this of its rest normal
		// (60 degrees), so the edges of a box stay hard and a sphere's seam
		// does not show.
		constexpr float SMOOTHING_COSINE = 0.5f;

		// Spread over-relaxation of the dent (the plan's beta).
		constexpr float SPREAD_SHARE = 0.8f;

		// Over-relaxation of the averaged WrinkleMesh corrections.
		constexpr float WRINKLE_RELAXATION = 1.5f;

		// How far a fine vertex may slide along its base, as a share of `Radius`.
		// Folds are normal offsets; a small tangential share lets material bunch
		// without letting a straight sleeve drift.
		constexpr float WRINKLE_TANGENTIAL_SHARE = 0.2f;

		// `(1 + x) e^-x = 0.01` at x = 6.6384, so a critically damped spring of
		// this angular rate settles to 1% of a released dent in `Recovery`.
		constexpr float RECOVERY_RATE = 6.6384f;

		float Length(const glm::vec3 &v) {
			return std::sqrt(glm::dot(v, v));
		}

		glm::vec3 SafeNormalize(const glm::vec3 &v, const glm::vec3 &fallback) {
			const float length = Length(v);
			return length > 1e-20f ? v / length : fallback;
		}

		// Cotangent of the angle between `a` and `b`.
		float Cotangent(const glm::vec3 &a, const glm::vec3 &b) {
			const float sine = Length(glm::cross(a, b));
			return sine > 1e-20f ? glm::dot(a, b) / sine : 0.0f;
		}

		// Integer hash (Wellons' lowbias32), the same words in `engine-wrinkle.glsl`.
		uint32_t Hash(uint32_t x) {
			x ^= x >> 16;
			x *= 0x7feb352du;
			x ^= x >> 15;
			x *= 0x846ca68bu;
			x ^= x >> 16;
			return x;
		}

		float Lattice(int32_t index, float seed) {
			const uint32_t h = Hash(static_cast<uint32_t>(index) ^ Hash(std::bit_cast<uint32_t>(seed)));
			return static_cast<float>(h & 0xFFFFFFu) / 16777215.0f * 2.0f - 1.0f;
		}

		// Smooth value noise in -1..1 along one axis.
		float Noise(float x, float seed) {
			const float cell = std::floor(x);
			const float fraction = x - cell;
			const float eased = fraction * fraction * (3.0f - 2.0f * fraction);
			const auto index = static_cast<int32_t>(cell);
			const float low = Lattice(index, seed), high = Lattice(index + 1, seed);
			return low + (high - low) * eased;
		}

		float Smoothstep(float edge0, float edge1, float x) {
			const float t = std::clamp((x - edge0) / (edge1 - edge0), 0.0f, 1.0f);
			return t * t * (3.0f - 2.0f * t);
		}

		struct WrinkleProfile {
			float Phase = 0.0f;
			float Amplitude = 0.0f;
		};

		WrinkleProfile
		ProfileAt(glm::vec2 at, glm::vec2 axis, float compression, float wavelength, float seed) {
			WrinkleProfile profile;
			if (!(wavelength > 0.0f) || !(compression > 0.0f)) return profile;
			const glm::vec2 across{-axis.y, axis.x};
			const float along = glm::dot(at, axis);
			const float side = glm::dot(at, across);
			const float wandered = along + 0.35f * wavelength * Noise(side / (2.0f * wavelength), seed);
			profile.Phase = 2.0f * PI * wandered / wavelength;
			const float buckle = std::min(wavelength / PI * std::sqrt(2.0f * compression), 0.6f * wavelength);
			const float envelope =
				Smoothstep(0.2f, 0.6f, Noise(side / (3.0f * wavelength), seed + 17.0f) * 0.5f + 0.5f);
			profile.Amplitude = buckle * envelope;
			return profile;
		}

		// The signed distance of a box of half extent `half` about the origin.
		float BoxDistance(const glm::vec3 &p, const glm::vec3 &half, glm::vec3 &gradient) {
			const glm::vec3 q = glm::abs(p) - half;
			const glm::vec3 outside = glm::max(q, glm::vec3(0.0f));
			const float outsideLength = Length(outside);
			const glm::vec3 sign{p.x < 0 ? -1.0f : 1.0f, p.y < 0 ? -1.0f : 1.0f, p.z < 0 ? -1.0f : 1.0f};
			if (outsideLength > 0.0f) {
				gradient = outside / outsideLength * sign;
				return outsideLength;
			}
			// Inside: the nearest face, the largest q.
			int axis = 0;
			if (q.y > q[axis]) axis = 1;
			if (q.z > q[axis]) axis = 2;
			gradient = glm::vec3(0.0f);
			gradient[axis] = sign[axis];
			return q[axis];
		}

		// Where one contactor stands for a vertex, as the stage measures it.
		struct Probe {
			float Distance = std::numeric_limits<float>::max();
			glm::vec3 Gradient{0.0f};
			int32_t Contactor = -1;
		};

		// Where a vertex inside a contactor goes, scaled by its softness: onto
		// the contactor's surface, marched along the contactor's gradient
		// tilted toward the skin's inward normal. Along the gradient alone,
		// rays from a ball whose centre is near the skin graze it at the
		// dent's horizon and cross, folding the dent; the tilt keeps the field
		// of directions from crossing while a ball that meets the skin head on
		// still pushes straight along its own axis.
		glm::vec3 ContactPush(
			const Contactor &contactor,
			std::span<const Brick> bricks,
			const glm::vec3 &x,
			const glm::vec3 &normal,
			const Probe &probe,
			float softness
		) {
			const float d = -probe.Distance;
			if (glm::dot(normal, normal) < 0.5f) return probe.Gradient * (d * softness);
			const glm::vec3 direction = SafeNormalize(probe.Gradient - normal, probe.Gradient);
			float t = d;
			for (int step = 0; step < 6; ++step) {
				glm::vec3 gradient;
				const float distance = ContactorDistance(contactor, bricks, x + direction * t, gradient);
				t = std::clamp(t - distance / std::max(glm::dot(gradient, direction), 0.25f), 0.0f, 4.0f * d);
			}
			return direction * (t * softness);
		}

		Probe
		Nearest(std::span<const Contactor> contactors, std::span<const Brick> bricks, const glm::vec3 &x) {
			Probe best;
			for (size_t index = 0; index < contactors.size(); ++index) {
				glm::vec3 gradient;
				const float distance = ContactorDistance(contactors[index], bricks, x, gradient);
				if (distance < best.Distance) best = {distance, gradient, static_cast<int32_t>(index)};
			}
			return best;
		}

		glm::vec3 ToGlm(const core::Vector3 &v) {
			return {v.X, v.Y, v.Z};
		}
	}

	Topology BuildTopology(
		std::span<const glm::vec3> rest,
		std::span<const glm::vec3> restNormals,
		std::span<const uint32_t> triangles
	) {
		Topology topology;
		const auto vertexCount = static_cast<uint32_t>(rest.size());
		topology.VertexCount = vertexCount;
		for (size_t corner = 0; corner + 2 < triangles.size(); corner += 3) {
			if (triangles[corner] >= vertexCount || triangles[corner + 1] >= vertexCount ||
				triangles[corner + 2] >= vertexCount)
				continue;
			topology.Triangles.insert(
				topology.Triangles.end(), triangles.begin() + corner, triangles.begin() + corner + 3
			);
		}
		const auto triangleCount = static_cast<uint32_t>(topology.Triangles.size() / 3);

		// Weld by quantised rest position.
		glm::vec3 low(std::numeric_limits<float>::max()), high(-std::numeric_limits<float>::max());
		for (const glm::vec3 &p : rest) {
			low = glm::min(low, p);
			high = glm::max(high, p);
		}
		const float diagonal = vertexCount == 0 ? 1.0f : Length(high - low);
		const double step = std::max(double(diagonal) * 1e-6, 1e-7);
		constexpr uint32_t EMPTY = std::numeric_limits<uint32_t>::max();
		struct Key {
			int64_t X, Y, Z;
			bool operator==(const Key &) const = default;
		};
		// A table of vertices, open to the next place, at most half full. A vertex
		// is put in only where its place holds none, so the lowest one stays.
		std::vector<Key> keys(vertexCount);
		std::vector<uint32_t> table(std::bit_ceil(size_t(vertexCount) * 2 + 1), EMPTY);
		topology.Group.resize(vertexCount);
		for (uint32_t vertex = 0; vertex < vertexCount; ++vertex) {
			const Key key{
				std::llround(rest[vertex].x / step),
				std::llround(rest[vertex].y / step),
				std::llround(rest[vertex].z / step)
			};
			keys[vertex] = key;
			// Spread by multiplying, and the top bits brought down to the mask.
			uint64_t hash =
				uint64_t(key.X) * 73856093u ^ uint64_t(key.Y) * 19349663u ^ uint64_t(key.Z) * 83492791u;
			hash *= 0x9E3779B97F4A7C15ull;
			size_t place = size_t(hash >> 32u) & (table.size() - 1);
			while (table[place] != EMPTY && !(keys[table[place]] == key))
				place = (place + 1) & (table.size() - 1);
			if (table[place] == EMPTY) table[place] = vertex;
			topology.Group[vertex] = table[place];
		}

		// Triangles of each group, ascending, one run after another. A triangle with
		// two corners in one group is in its run once.
		std::vector<uint32_t> ringStart(size_t(vertexCount) + 1, 0);
		std::vector<float> groupArea(vertexCount, 0.0f);
		std::vector<glm::vec3> faceNormal(triangleCount);
		struct Edge {
			uint32_t Low, High;
			float Weight;
			uint32_t Count;
		};
		std::vector<Edge> found;
		found.reserve(size_t(triangleCount) * 3);
		const auto groupsOf = [&](uint32_t triangle) {
			const uint32_t *corners = &topology.Triangles[size_t(triangle) * 3];
			return std::array<uint32_t, 3>{
				topology.Group[corners[0]], topology.Group[corners[1]], topology.Group[corners[2]]
			};
		};
		const auto repeats = [](const std::array<uint32_t, 3> &groups, int k) {
			return (k > 0 && groups[k] == groups[0]) || (k > 1 && groups[k] == groups[1]);
		};
		for (uint32_t triangle = 0; triangle < triangleCount; ++triangle) {
			const uint32_t *corners = &topology.Triangles[size_t(triangle) * 3];
			const glm::vec3 p[3]{rest[corners[0]], rest[corners[1]], rest[corners[2]]};
			const glm::vec3 cross = glm::cross(p[1] - p[0], p[2] - p[0]);
			faceNormal[triangle] = SafeNormalize(cross, glm::vec3(0.0f));
			const float area = 0.5f * Length(cross);
			const std::array<uint32_t, 3> groups = groupsOf(triangle);
			for (int k = 0; k < 3; ++k) {
				if (repeats(groups, k)) continue;
				ringStart[groups[k] + 1]++;
				groupArea[groups[k]] += area / 3.0f;
			}
			for (int k = 0; k < 3; ++k) {
				const int a = (k + 1) % 3, b = (k + 2) % 3;
				if (groups[a] == groups[b]) continue;
				const float weight = 0.5f * Cotangent(p[a] - p[k], p[b] - p[k]);
				found.push_back({std::min(groups[a], groups[b]), std::max(groups[a], groups[b]), weight, 1});
			}
		}
		for (uint32_t group = 0; group < vertexCount; ++group)
			ringStart[group + 1] += ringStart[group];
		std::vector<uint32_t> ring(ringStart[vertexCount]);
		{
			std::vector<uint32_t> next(ringStart.begin(), ringStart.end() - 1);
			for (uint32_t triangle = 0; triangle < triangleCount; ++triangle) {
				const std::array<uint32_t, 3> groups = groupsOf(triangle);
				for (int k = 0; k < 3; ++k)
					if (!repeats(groups, k)) ring[next[groups[k]]++] = triangle;
			}
		}

		// Edges by their low group and then their high one, by dealing them out twice.
		// Equal ones keep the order of their triangles, so what they sum to does not
		// hang on a sort.
		std::vector<Edge> edges(found.size());
		const auto deal = [&](const std::vector<Edge> &from, std::vector<Edge> &to, uint32_t Edge::*by) {
			std::vector<uint32_t> next(size_t(vertexCount) + 1, 0);
			for (const Edge &edge : from)
				next[edge.*by + 1]++;
			for (uint32_t group = 0; group < vertexCount; ++group)
				next[group + 1] += next[group];
			for (const Edge &edge : from)
				to[next[edge.*by]++] = edge;
		};
		deal(found, edges, &Edge::High);
		deal(edges, found, &Edge::Low);
		edges.swap(found);
		std::vector<uint32_t> neighbourStart(size_t(vertexCount) + 1, 0);
		std::vector<uint8_t> groupBoundary(vertexCount, 0);
		size_t merged = 0;
		for (const Edge &edge : edges) {
			if (merged > 0 && edges[merged - 1].Low == edge.Low && edges[merged - 1].High == edge.High) {
				edges[merged - 1].Weight += edge.Weight;
				edges[merged - 1].Count += edge.Count;
				continue;
			}
			edges[merged++] = edge;
			neighbourStart[edge.Low + 1]++;
			neighbourStart[edge.High + 1]++;
		}
		edges.resize(merged);
		for (uint32_t group = 0; group < vertexCount; ++group)
			neighbourStart[group + 1] += neighbourStart[group];
		std::vector<uint32_t> neighbours(neighbourStart[vertexCount]);
		std::vector<float> weights(neighbours.size());
		{
			// Going by low group, a group meets its lower neighbours first and then its
			// higher ones, each ascending, so every run comes out in order.
			std::vector<uint32_t> next(neighbourStart.begin(), neighbourStart.end() - 1);
			for (const Edge &edge : edges) {
				const float weight = std::max(edge.Weight, 0.0f);
				uint32_t at = next[edge.Low]++;
				neighbours[at] = edge.High;
				weights[at] = weight;
				at = next[edge.High]++;
				neighbours[at] = edge.Low;
				weights[at] = weight;
				if (edge.Count == 1) groupBoundary[edge.Low] = groupBoundary[edge.High] = 1;
			}
		}
		for (uint32_t group = 0; group < vertexCount; ++group) {
			const auto first = weights.begin() + neighbourStart[group],
					   last = weights.begin() + neighbourStart[group + 1];
			float total = 0.0f;
			for (auto weight = first; weight != last; ++weight)
				total += *weight;
			// A ring of obtuse triangles has no positive cotangent; uniform is the fallback.
			if (!(total > 0.0f)) std::fill(first, last, 1.0f);
		}

		topology.TriangleStart.assign(1, 0);
		topology.NormalStart.assign(1, 0);
		topology.NeighbourStart.assign(1, 0);
		topology.VertexArea.resize(vertexCount);
		topology.Boundary.resize(vertexCount);
		for (uint32_t vertex = 0; vertex < vertexCount; ++vertex) {
			const uint32_t group = topology.Group[vertex];
			const std::span<const uint32_t> around =
				std::span(ring).subspan(ringStart[group], ringStart[group + 1] - ringStart[group]);
			topology.TriangleRing.insert(topology.TriangleRing.end(), around.begin(), around.end());
			topology.TriangleStart.push_back(static_cast<uint32_t>(topology.TriangleRing.size()));
			const glm::vec3 normal = vertex < restNormals.size()
										 ? SafeNormalize(restNormals[vertex], glm::vec3(0.0f))
										 : glm::vec3(0.0f);
			const size_t before = topology.NormalRing.size();
			for (const uint32_t triangle : around)
				if (glm::dot(normal, normal) == 0.0f ||
					glm::dot(faceNormal[triangle], normal) > SMOOTHING_COSINE)
					topology.NormalRing.push_back(triangle);
			if (topology.NormalRing.size() == before)
				topology.NormalRing.insert(topology.NormalRing.end(), around.begin(), around.end());
			topology.NormalStart.push_back(static_cast<uint32_t>(topology.NormalRing.size()));
			for (uint32_t at = neighbourStart[group]; at < neighbourStart[group + 1]; ++at) {
				topology.NeighbourRing.push_back(neighbours[at]);
				topology.NeighbourWeight.push_back(weights[at]);
			}
			topology.NeighbourStart.push_back(static_cast<uint32_t>(topology.NeighbourRing.size()));
			topology.VertexArea[vertex] = groupArea[group];
			topology.Boundary[vertex] = groupBoundary[group];
		}
		return topology;
	}

	TriangleFrame FrameOfTriangle(
		const glm::vec3 &p0,
		const glm::vec3 &p1,
		const glm::vec3 &p2,
		const glm::vec2 &t0,
		const glm::vec2 &t1,
		const glm::vec2 &t2
	) {
		TriangleFrame frame;
		const glm::vec3 e1 = p1 - p0, e2 = p2 - p0;
		frame.Cross = glm::cross(e1, e2);
		const glm::vec2 d1 = t1 - t0, d2 = t2 - t0;
		const float determinant = d1.x * d2.y - d2.x * d1.y;
		if (std::abs(determinant) < 1e-12f) return frame;
		const float inverse = 1.0f / determinant;
		const float area = Length(frame.Cross);
		frame.AlongU = SafeNormalize((e1 * d2.y - e2 * d1.y) * inverse, glm::vec3(0.0f)) * area;
		frame.AlongV = SafeNormalize((e2 * d1.x - e1 * d2.x) * inverse, glm::vec3(0.0f)) * area;
		return frame;
	}

	void RebuildNormals(
		const Topology &topology,
		std::span<const glm::vec3> positions,
		std::span<const glm::vec2> uvs,
		std::vector<glm::vec3> &normals,
		std::vector<glm::vec4> &tangents
	) {
		const size_t triangleCount = topology.Triangles.size() / 3;
		std::vector<TriangleFrame> frames(triangleCount);
		for (size_t triangle = 0; triangle < triangleCount; ++triangle) {
			const uint32_t *c = &topology.Triangles[triangle * 3];
			const glm::vec2 zero(0.0f);
			frames[triangle] = FrameOfTriangle(
				positions[c[0]],
				positions[c[1]],
				positions[c[2]],
				uvs.empty() ? zero : uvs[c[0]],
				uvs.empty() ? zero : uvs[c[1]],
				uvs.empty() ? zero : uvs[c[2]]
			);
		}
		normals.resize(topology.VertexCount);
		tangents.resize(topology.VertexCount);
		for (uint32_t vertex = 0; vertex < topology.VertexCount; ++vertex) {
			glm::vec3 normal(0.0f), alongU(0.0f), alongV(0.0f);
			for (uint32_t at = topology.NormalStart[vertex]; at < topology.NormalStart[vertex + 1]; ++at) {
				const TriangleFrame &frame = frames[topology.NormalRing[at]];
				normal += frame.Cross;
				alongU += frame.AlongU;
				alongV += frame.AlongV;
			}
			normal = SafeNormalize(normal, glm::vec3(0.0f, 1.0f, 0.0f));
			glm::vec3 tangent = alongU - normal * glm::dot(normal, alongU);
			if (glm::dot(tangent, tangent) < 1e-24f) {
				const glm::vec3 axis = std::abs(normal.x) < 0.9f ? glm::vec3(1, 0, 0) : glm::vec3(0, 1, 0);
				tangent = axis - normal * glm::dot(normal, axis);
			}
			tangent = SafeNormalize(tangent, glm::vec3(1, 0, 0));
			const float handedness = glm::dot(glm::cross(normal, tangent), alongV) < 0.0f ? -1.0f : 1.0f;
			normals[vertex] = normal;
			tangents[vertex] = glm::vec4(tangent, handedness);
		}
	}

	TensionRest BuildTensionRest(
		const Topology &topology,
		std::span<const glm::vec3> rest,
		std::span<const glm::vec2> uvs,
		std::span<const glm::vec2> coordinates,
		float scale
	) {
		TensionRest result;
		const size_t triangleCount = topology.Triangles.size() / 3;
		result.Inverse.resize(triangleCount, glm::vec4(0.0f));
		result.Area.resize(triangleCount, 0.0f);
		for (size_t triangle = 0; triangle < triangleCount; ++triangle) {
			const uint32_t *c = &topology.Triangles[triangle * 3];
			const glm::vec3 e1 = rest[c[1]] - rest[c[0]], e2 = rest[c[2]] - rest[c[0]];
			const glm::vec3 cross = glm::cross(e1, e2);
			float u00, u01, u10, u11;
			if (!coordinates.empty()) {
				const glm::vec2 q0 = coordinates[c[0]] * scale, q1 = coordinates[c[1]] * scale,
								q2 = coordinates[c[2]] * scale;
				u00 = q1.x - q0.x;
				u01 = q2.x - q0.x;
				u10 = q1.y - q0.y;
				u11 = q2.y - q0.y;
			} else {
				const glm::vec3 normal = SafeNormalize(cross, glm::vec3(0, 0, 1));
				const glm::vec2 zero(0.0f);
				const TriangleFrame frame = FrameOfTriangle(
					rest[c[0]],
					rest[c[1]],
					rest[c[2]],
					uvs.empty() ? zero : uvs[c[0]],
					uvs.empty() ? zero : uvs[c[1]],
					uvs.empty() ? zero : uvs[c[2]]
				);
				glm::vec3 axis = frame.AlongU - normal * glm::dot(normal, frame.AlongU);
				if (glm::dot(axis, axis) < 1e-24f) axis = e1;
				axis = SafeNormalize(axis, glm::vec3(1, 0, 0));
				const glm::vec3 across = glm::cross(normal, axis);
				u00 = glm::dot(axis, e1);
				u01 = glm::dot(axis, e2);
				u10 = glm::dot(across, e1);
				u11 = glm::dot(across, e2);
			}
			const float determinant = u00 * u11 - u01 * u10;
			if (std::abs(determinant) < 1e-12f) continue;
			result.Inverse[triangle] = glm::vec4(u11, -u01, -u10, u00) / determinant;
			result.Area[triangle] = 0.5f * Length(cross);
		}
		return result;
	}

	glm::vec4 TriangleStrain(
		const glm::vec4 &inverse, float area, const glm::vec3 &p0, const glm::vec3 &p1, const glm::vec3 &p2
	) {
		const glm::vec3 e1 = p1 - p0, e2 = p2 - p0;
		const glm::vec3 f0 = e1 * inverse.x + e2 * inverse.z;
		const glm::vec3 f1 = e1 * inverse.y + e2 * inverse.w;
		return {glm::dot(f0, f0), glm::dot(f0, f1), glm::dot(f1, f1), area};
	}

	glm::vec4 TensionOfStrain(float a, float b, float c) {
		const float half = 0.5f * (a + c);
		const float difference = 0.5f * (a - c);
		const float radius = std::sqrt(difference * difference + b * b);
		const float major = std::sqrt(std::max(half + radius, 0.0f));
		const float minor = std::sqrt(std::max(half - radius, 0.0f));
		glm::vec4 out(std::max(0.0f, 1.0f - minor), std::max(0.0f, major - 1.0f), 0.0f, 0.0f);
		// The major axis is at 2 theta = atan2(2b, a - c); the compression axis
		// is a quarter turn from it, so its doubled angle is the opposite.
		if (radius > 1e-6f * std::max(half, 1e-6f)) {
			out.z = -difference / radius;
			out.w = -b / radius;
		}
		return out;
	}

	void MeasureTension(
		const Topology &topology,
		const TensionRest &rest,
		std::span<const glm::vec3> positions,
		std::span<const float> slack,
		std::vector<glm::vec4> &out
	) {
		const size_t triangleCount = topology.Triangles.size() / 3;
		std::vector<glm::vec4> strain(triangleCount);
		for (size_t triangle = 0; triangle < triangleCount; ++triangle) {
			const uint32_t *c = &topology.Triangles[triangle * 3];
			strain[triangle] = TriangleStrain(
				rest.Inverse[triangle], rest.Area[triangle], positions[c[0]], positions[c[1]], positions[c[2]]
			);
		}
		out.resize(topology.VertexCount);
		for (uint32_t vertex = 0; vertex < topology.VertexCount; ++vertex) {
			glm::vec4 sum(0.0f);
			for (uint32_t at = topology.TriangleStart[vertex]; at < topology.TriangleStart[vertex + 1];
				 ++at) {
				const glm::vec4 &s = strain[topology.TriangleRing[at]];
				sum += glm::vec4(s.x * s.w, s.y * s.w, s.z * s.w, s.w);
			}
			glm::vec4 measured(0.0f);
			if (sum.w > 0.0f) measured = TensionOfStrain(sum.x / sum.w, sum.y / sum.w, sum.z / sum.w);
			if (vertex < slack.size()) measured.x = std::max(0.0f, measured.x - slack[vertex]);
			out[vertex] = measured;
		}
	}

	void FilterTension(
		std::span<glm::vec4> current,
		std::span<glm::vec4> state,
		float deltaSeconds,
		float smoothingSeconds,
		float memorySeconds,
		bool primed
	) {
		const size_t count = std::min(current.size(), state.size());
		const float keep = smoothingSeconds > 0.0f ? std::exp(-deltaSeconds / smoothingSeconds) : 0.0f;
		const float fade = memorySeconds > 0.0f ? std::exp(-deltaSeconds / memorySeconds) : 0.0f;
		for (size_t vertex = 0; vertex < count; ++vertex) {
			glm::vec4 value = current[vertex];
			if (primed) {
				const glm::vec4 last = state[vertex];
				value = last * keep + value * (1.0f - keep);
				const float held = last.x * fade;
				if (value.x < held) {
					value.x = held;
					value.z = last.z;
					value.w = last.w;
				}
			}
			current[vertex] = value;
			state[vertex] = value;
		}
	}

	float WrinkleHeight(
		glm::vec2 at, glm::vec2 axis, float compression, float wavelength, float sharpness, float seed
	) {
		const WrinkleProfile profile = ProfileAt(at, axis, compression, wavelength, seed);
		if (profile.Amplitude <= 0.0f) return 0.0f;
		const float crest = 0.5f * (1.0f + std::cos(profile.Phase));
		return profile.Amplitude * std::pow(crest, std::max(sharpness, 0.01f));
	}

	float WrinkleSlope(
		glm::vec2 at, glm::vec2 axis, float compression, float wavelength, float sharpness, float seed
	) {
		const WrinkleProfile profile = ProfileAt(at, axis, compression, wavelength, seed);
		if (profile.Amplitude <= 0.0f) return 0.0f;
		const float gamma = std::max(sharpness, 0.01f);
		const float crest = std::max(0.5f * (1.0f + std::cos(profile.Phase)), 1e-6f);
		return profile.Amplitude * gamma * std::pow(crest, gamma - 1.0f) * (-PI / wavelength) *
			   std::sin(profile.Phase);
	}

	float WrinkleWavelength(float fabricStiffness, float substrateStiffness) {
		if (!(fabricStiffness > 0.0f) || !(substrateStiffness > 0.0f)) return 0.0f;
		return 2.0f * PI * std::pow(fabricStiffness / substrateStiffness, 0.25f);
	}

	Brick
	BakeBrick(std::span<const glm::vec3> positions, std::span<const uint32_t> triangles, int32_t resolution) {
		Brick brick;
		if (positions.empty() || triangles.size() < 3) return brick;
		const int32_t n = std::clamp(resolution, 12, 64);
		glm::vec3 low(std::numeric_limits<float>::max()), high(-std::numeric_limits<float>::max());
		for (const glm::vec3 &p : positions) {
			low = glm::min(low, p);
			high = glm::max(high, p);
		}
		const float widest = std::max({high.x - low.x, high.y - low.y, high.z - low.z, 1e-4f});
		// Three cells of margin on every side, so the brick's rim is outside
		// the surface and the flood fill can start there.
		const float side = widest / (1.0f - 6.0f / float(n - 1));
		brick.Resolution = n;
		brick.Cell = side / float(n - 1);
		brick.Minimum = (low + high) * 0.5f - glm::vec3(side * 0.5f);
		brick.Band = 2.5f * brick.Cell;

		const Topology topology = BuildTopology(positions, {}, triangles);
		const size_t triangleCount = topology.Triangles.size() / 3;
		// Angle-weighted pseudo-normals (Baerentzen and Aanaes 2005) on weld
		// groups, and each edge's sum of its faces' normals.
		std::vector<glm::vec3> vertexNormal(positions.size(), glm::vec3(0.0f));
		struct EdgeNormal {
			uint64_t Key;
			glm::vec3 Normal;
		};
		std::vector<EdgeNormal> edgeNormals;
		const auto edgeKey = [&](uint32_t a, uint32_t b) {
			a = topology.Group[a];
			b = topology.Group[b];
			return (uint64_t(std::min(a, b)) << 32) | std::max(a, b);
		};
		// Triangles whose corners weld together (a pole of a lathed sphere) are
		// slivers whose normals point anywhere; they are left out of the tree.
		std::vector<uint32_t> solid;
		solid.reserve(topology.Triangles.size());
		for (size_t triangle = 0; triangle < triangleCount; ++triangle) {
			const uint32_t *c = &topology.Triangles[triangle * 3];
			const uint32_t a = topology.Group[c[0]], b = topology.Group[c[1]], g = topology.Group[c[2]];
			if (a != b && b != g && a != g) solid.insert(solid.end(), c, c + 3);
		}
		const size_t solidCount = solid.size() / 3;
		for (size_t triangle = 0; triangle < solidCount; ++triangle) {
			const uint32_t *c = &solid[triangle * 3];
			const glm::vec3 p[3]{positions[c[0]], positions[c[1]], positions[c[2]]};
			const glm::vec3 face = SafeNormalize(glm::cross(p[1] - p[0], p[2] - p[0]), glm::vec3(0.0f));
			for (int k = 0; k < 3; ++k) {
				const glm::vec3 a = SafeNormalize(p[(k + 1) % 3] - p[k], glm::vec3(0.0f));
				const glm::vec3 b = SafeNormalize(p[(k + 2) % 3] - p[k], glm::vec3(0.0f));
				const float angle = std::acos(std::clamp(glm::dot(a, b), -1.0f, 1.0f));
				vertexNormal[topology.Group[c[k]]] += face * angle;
				edgeNormals.push_back({edgeKey(c[k], c[(k + 1) % 3]), face});
			}
		}
		std::sort(edgeNormals.begin(), edgeNormals.end(), [](const EdgeNormal &l, const EdgeNormal &r) {
			return l.Key < r.Key;
		});
		const auto edgeNormal = [&](uint64_t key) {
			glm::vec3 sum(0.0f);
			auto at = std::lower_bound(
				edgeNormals.begin(), edgeNormals.end(), key, [](const EdgeNormal &e, uint64_t k) {
					return e.Key < k;
				}
			);
			for (; at != edgeNormals.end() && at->Key == key; ++at)
				sum += at->Normal;
			return sum;
		};

		std::vector<std::byte> positionBytes(positions.size() * sizeof(glm::vec3));
		std::memcpy(positionBytes.data(), positions.data(), positionBytes.size());
		std::vector<std::byte> triangleBytes(solid.size() * sizeof(uint32_t));
		std::memcpy(triangleBytes.data(), solid.data(), triangleBytes.size());
		const auto tree =
			core::math::tree::Build(positionBytes, triangleBytes, static_cast<uint32_t>(solidCount));
		if (!tree) return {};

		const size_t cells = size_t(n) * n * n;
		brick.Distances.assign(cells, 0.0f);
		// 0 unknown, 1 exact, 2 outside by flood, 3 inside.
		std::vector<uint8_t> known(cells, 0);
		std::vector<glm::vec3> nearest(cells, glm::vec3(0.0f));
		const auto index = [n](int x, int y, int z) {
			return size_t(x) + size_t(n) * (size_t(y) + size_t(n) * z);
		};
		for (int z = 0; z < n; ++z)
			for (int y = 0; y < n; ++y)
				for (int x = 0; x < n; ++x) {
					const glm::vec3 p = brick.Minimum + glm::vec3(x, y, z) * brick.Cell;
					const auto hit =
						core::math::tree::Closest(*tree, core::Vector3(p.x, p.y, p.z), brick.Band);
					if (!hit) continue;
					const uint32_t *c = &solid[size_t(hit->Triangle) * 3];
					const float w[3]{hit->Weights.A, hit->Weights.B, hit->Weights.C};
					constexpr float EDGE = 1e-5f;
					int zeros = 0, lone = 0;
					for (int k = 0; k < 3; ++k)
						if (w[k] < EDGE)
							zeros++;
						else
							lone = k;
					glm::vec3 pseudo;
					if (zeros == 0)
						pseudo =
							glm::cross(positions[c[1]] - positions[c[0]], positions[c[2]] - positions[c[0]]);
					else if (zeros == 1) {
						int a = -1, b = -1;
						for (int k = 0; k < 3; ++k)
							if (w[k] >= EDGE) (a < 0 ? a : b) = k;
						pseudo = edgeNormal(edgeKey(c[a], c[b]));
					} else
						pseudo = vertexNormal[topology.Group[c[lone]]];
					const glm::vec3 toPoint = p - ToGlm(hit->Position);
					const float sign = glm::dot(toPoint, pseudo) >= 0.0f ? 1.0f : -1.0f;
					brick.Distances[index(x, y, z)] = sign * hit->Distance;
					nearest[index(x, y, z)] = ToGlm(hit->Position);
					known[index(x, y, z)] = 1;
				}

		// Outside is whatever the rim reaches without crossing the band.
		std::deque<std::array<int, 3>> queue;
		for (int z = 0; z < n; ++z)
			for (int y = 0; y < n; ++y)
				for (int x = 0; x < n; ++x) {
					const bool rim = x == 0 || y == 0 || z == 0 || x == n - 1 || y == n - 1 || z == n - 1;
					if (rim && known[index(x, y, z)] == 0) {
						known[index(x, y, z)] = 2;
						queue.push_back({x, y, z});
					}
				}
		constexpr std::array<std::array<int, 3>, 6> STEPS{
			{{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}}
		};
		while (!queue.empty()) {
			const auto at = queue.front();
			queue.pop_front();
			for (const auto &step : STEPS) {
				const int x = at[0] + step[0], y = at[1] + step[1], z = at[2] + step[2];
				if (x < 0 || y < 0 || z < 0 || x >= n || y >= n || z >= n || known[index(x, y, z)] != 0)
					continue;
				known[index(x, y, z)] = 2;
				queue.push_back({x, y, z});
			}
		}
		for (size_t cell = 0; cell < cells; ++cell)
			if (known[cell] == 0) known[cell] = 3;

		// Closest points carried out of the exact band by sweeps in the eight
		// diagonal orders (a vector distance transform, Danielsson 1980): each
		// cell keeps whichever neighbour's surface point is nearest to it.
		std::vector<glm::vec3> closest(cells, glm::vec3(std::numeric_limits<float>::max()));
		std::vector<float> magnitude(cells, std::numeric_limits<float>::max());
		for (int z = 0; z < n; ++z)
			for (int y = 0; y < n; ++y)
				for (int x = 0; x < n; ++x) {
					const size_t at = index(x, y, z);
					if (known[at] != 1) continue;
					closest[at] = nearest[at];
					magnitude[at] = std::abs(brick.Distances[at]);
				}
		for (int round = 0; round < 2; ++round)
			for (int order = 0; order < 8; ++order) {
				const int sx = (order & 1) ? -1 : 1, sy = (order & 2) ? -1 : 1, sz = (order & 4) ? -1 : 1;
				for (int zi = 0; zi < n; ++zi)
					for (int yi = 0; yi < n; ++yi)
						for (int xi = 0; xi < n; ++xi) {
							const int x = sx > 0 ? xi : n - 1 - xi, y = sy > 0 ? yi : n - 1 - yi,
									  z = sz > 0 ? zi : n - 1 - zi;
							const size_t at = index(x, y, z);
							if (known[at] == 1) continue;
							const glm::vec3 p = brick.Minimum + glm::vec3(x, y, z) * brick.Cell;
							for (const auto &step : STEPS) {
								const int ax = x + step[0], ay = y + step[1], az = z + step[2];
								if (ax < 0 || ay < 0 || az < 0 || ax >= n || ay >= n || az >= n) continue;
								const size_t from = index(ax, ay, az);
								if (magnitude[from] == std::numeric_limits<float>::max()) continue;
								const float distance = Length(p - closest[from]);
								if (distance < magnitude[at]) {
									magnitude[at] = distance;
									closest[at] = closest[from];
								}
							}
						}
			}
		for (size_t cell = 0; cell < cells; ++cell)
			if (known[cell] != 1)
				brick.Distances[cell] = known[cell] == 3 ? -magnitude[cell] : magnitude[cell];
		return brick;
	}

	float SampleBrick(const Brick &brick, const glm::vec3 &point, glm::vec3 &gradient) {
		const int32_t n = brick.Resolution;
		if (n < 2 || brick.Distances.size() != size_t(n) * n * n) {
			gradient = glm::vec3(0, 1, 0);
			return std::numeric_limits<float>::max();
		}
		const glm::vec3 grid = (point - brick.Minimum) / brick.Cell;
		const glm::vec3 clamped = glm::clamp(grid, glm::vec3(0.0f), glm::vec3(float(n - 1)));
		const glm::vec3 base = glm::min(glm::floor(clamped), glm::vec3(float(n - 2)));
		const glm::vec3 f = clamped - base;
		const int x = int(base.x), y = int(base.y), z = int(base.z);
		const auto at = [&](int dx, int dy, int dz) {
			return brick
				.Distances[size_t(x + dx) + size_t(n) * (size_t(y + dy) + size_t(n) * size_t(z + dz))];
		};
		const float c000 = at(0, 0, 0), c100 = at(1, 0, 0), c010 = at(0, 1, 0), c110 = at(1, 1, 0);
		const float c001 = at(0, 0, 1), c101 = at(1, 0, 1), c011 = at(0, 1, 1), c111 = at(1, 1, 1);
		const float x00 = c000 + (c100 - c000) * f.x, x10 = c010 + (c110 - c010) * f.x;
		const float x01 = c001 + (c101 - c001) * f.x, x11 = c011 + (c111 - c011) * f.x;
		const float y0 = x00 + (x10 - x00) * f.y, y1 = x01 + (x11 - x01) * f.y;
		float distance = y0 + (y1 - y0) * f.z;
		const float dx = ((c100 - c000) * (1 - f.y) + (c110 - c010) * f.y) * (1 - f.z) +
						 ((c101 - c001) * (1 - f.y) + (c111 - c011) * f.y) * f.z;
		const float dy = (x10 - x00) * (1 - f.z) + (x11 - x01) * f.z;
		const float dz = y1 - y0;
		gradient = SafeNormalize(glm::vec3(dx, dy, dz), glm::vec3(0, 1, 0));
		const glm::vec3 outside = (grid - clamped) * brick.Cell;
		const float away = Length(outside);
		if (away > 0.0f) {
			distance += away;
			gradient = outside / away;
		}
		return distance;
	}

	float ContactorDistance(
		const Contactor &contactor, std::span<const Brick> bricks, const glm::vec3 &point, glm::vec3 &gradient
	) {
		const core::Vector3 local =
			contactor.Frame.PointToObjectSpace(core::Vector3(point.x, point.y, point.z));
		glm::vec3 p = ToGlm(local);
		glm::vec3 localGradient(0, 1, 0);
		float distance = std::numeric_limits<float>::max();
		switch (contactor.Shape) {
		case ContactorShape::Sphere:
			localGradient = SafeNormalize(p, glm::vec3(0, 1, 0));
			distance = Length(p) - contactor.Radius;
			break;
		case ContactorShape::Capsule: {
			const glm::vec3 axisPoint(
				0.0f, std::clamp(p.y, -contactor.HalfLength, contactor.HalfLength), 0.0f
			);
			localGradient = SafeNormalize(p - axisPoint, glm::vec3(1, 0, 0));
			distance = Length(p - axisPoint) - contactor.Radius;
			break;
		}
		case ContactorShape::Box:
			distance = BoxDistance(p, ToGlm(contactor.HalfExtent), localGradient);
			break;
		case ContactorShape::Plane:
			localGradient = glm::vec3(0, 1, 0);
			distance = p.y;
			break;
		case ContactorShape::Field:
			if (contactor.Brick < bricks.size())
				distance = SampleBrick(bricks[contactor.Brick], p, localGradient);
			break;
		}
		const core::Vector3 world = contactor.Frame.VectorToWorldSpace(
			core::Vector3(localGradient.x, localGradient.y, localGradient.z)
		);
		gradient = ToGlm(world);
		return distance;
	}

	float RimProfile(float distance, float patch) {
		const float peak = 0.3f * patch;
		if (!(peak > 0.0f) || distance <= 0.0f) return 0.0f;
		const float r = distance / peak;
		// Faded out over the patch's last 30%, so the rim meets the untouched skin
		// without a step where the patch ends.
		return r * std::exp(1.0f - r) * (1.0f - Smoothstep(0.7f * patch, patch, distance));
	}

	void FindSelfContacts(
		const Topology &topology, const ContactInputs &inputs, float restDistance, std::vector<SelfPair> &out
	) {
		out.clear();
		const size_t triangleCount = topology.Triangles.size() / 3;
		const float reach = std::max(restDistance, 1e-4f);
		for (uint32_t vertex = 0; vertex < topology.VertexCount; ++vertex) {
			const glm::vec3 x = inputs.Positions[vertex];
			float best = reach;
			glm::vec3 bestPoint(0.0f);
			bool found = false;
			for (size_t triangle = 0; triangle < triangleCount; ++triangle) {
				const uint32_t *c = &topology.Triangles[triangle * 3];
				const bool regions = !inputs.Region.empty();
				if (regions && inputs.Region[c[0]] == inputs.Region[vertex]) continue;
				const glm::vec3 p0 = inputs.Positions[c[0]], p1 = inputs.Positions[c[1]],
								p2 = inputs.Positions[c[2]];
				const auto weights = core::math::triangles::Closest(
										 core::Vector3(x.x, x.y, x.z),
										 {core::Vector3(p0.x, p0.y, p0.z),
										  core::Vector3(p1.x, p1.y, p1.z),
										  core::Vector3(p2.x, p2.y, p2.z)}
				)
										 .Weights;
				const glm::vec3 point = p0 * weights.A + p1 * weights.B + p2 * weights.C;
				const float distance = Length(point - x);
				if (distance >= best) continue;
				const glm::vec3 face = glm::cross(p1 - p0, p2 - p0);
				if (glm::dot(x - point, face) >= 0.0f) continue;
				if (!regions) {
					const glm::vec3 restPoint = inputs.Rest[c[0]] * weights.A +
												inputs.Rest[c[1]] * weights.B + inputs.Rest[c[2]] * weights.C;
					if (Length(restPoint - inputs.Rest[vertex]) <= restDistance) continue;
				}
				best = distance;
				bestPoint = point;
				found = true;
			}
			if (found) out.push_back({vertex, bestPoint});
		}
	}

	void SolveSkinContact(
		const Topology &topology,
		const SkinContact &settings,
		std::span<const Contactor> contactors,
		std::span<const Brick> bricks,
		const ContactInputs &inputs,
		float deltaSeconds,
		ContactState &state,
		ContactResult &out
	) {
		const uint32_t count = topology.VertexCount;
		state.Offset.resize(count, glm::vec3(0.0f));
		state.Velocity.resize(count, glm::vec3(0.0f));
		state.Memory.resize(count, 0.0f);

		// Per contactor: its deepest penetration.
		std::vector<float> depth(contactors.size(), 0.0f);
		std::vector<Probe> probes(count);
		for (uint32_t vertex = 0; vertex < count; ++vertex) {
			probes[vertex] = Nearest(contactors, bricks, inputs.Positions[vertex]);
			for (size_t c = 0; c < contactors.size(); ++c) {
				glm::vec3 gradient;
				const float d = ContactorDistance(contactors[c], bricks, inputs.Positions[vertex], gradient);
				depth[c] = std::max(depth[c], -d);
			}
		}

		// Penetration: inside vertices are fixed on the contactor's surface
		// along its own gradient; vertices past the patch are fixed at zero.
		std::vector<glm::vec3> u(count, glm::vec3(0.0f));
		std::vector<uint8_t> fixed(count, 1);
		std::vector<float> softness(count, 1.0f), hard(count, 0.0f), reach(count, 0.0f), patch(count, 0.0f);
		for (uint32_t vertex = 0; vertex < count; ++vertex) {
			const Probe &probe = probes[vertex];
			if (probe.Contactor < 0) continue;
			const float s = vertex < inputs.Softness.size() ? inputs.Softness[vertex] : 1.0f;
			softness[vertex] = s;
			const float contactDepth = depth[size_t(probe.Contactor)];
			const float radius = settings.Falloff * contactDepth;
			patch[vertex] = radius;
			if (probe.Distance < 0.0f) {
				const float d = -probe.Distance;
				const glm::vec3 n = vertex < inputs.Normals.size() ? inputs.Normals[vertex] : glm::vec3(0.0f);
				u[vertex] = ContactPush(
					contactors[size_t(probe.Contactor)], bricks, inputs.Positions[vertex], n, probe, s
				);
				hard[vertex] = (1.0f - s) * d + s * std::max(0.0f, d - settings.Softness);
			} else if (contactDepth > 0.0f && probe.Distance < radius) {
				fixed[vertex] = 0;
				reach[vertex] = probe.Distance;
			}
		}

		if (settings.SelfContact) {
			std::vector<SelfPair> pairs;
			FindSelfContacts(topology, inputs, settings.SelfContactDistance, pairs);
			for (const SelfPair &pair : pairs) {
				// Both sides go half the depth, so they meet on the midsurface.
				u[pair.Vertex] = 0.5f * (pair.Point - inputs.Positions[pair.Vertex]);
				fixed[pair.Vertex] = 1;
				hard[pair.Vertex] = std::max(hard[pair.Vertex], Length(u[pair.Vertex]));
			}
			// The flattened crease is smoothed like a dent: two rings round it go free.
			std::vector<uint8_t> near(count, 0), nearer(count, 0);
			for (const SelfPair &pair : pairs)
				near[pair.Vertex] = 1;
			for (int ring = 0; ring < 2; ++ring) {
				for (uint32_t v = 0; v < count; ++v) {
					nearer[v] = near[v];
					for (uint32_t at = topology.NeighbourStart[v]; at < topology.NeighbourStart[v + 1]; ++at)
						nearer[v] |= near[topology.NeighbourRing[at]];
				}
				near.swap(nearer);
			}
			for (uint32_t v = 0; v < count; ++v)
				if (near[v] && fixed[v] && Length(u[v]) == 0.0f) fixed[v] = 0;
		}

		// Spread: Jacobi sweeps of a harmonic extension with the contact fixed.
		std::vector<glm::vec3> next(count);
		for (int32_t sweep = 0; sweep < std::max(settings.Iterations, 0); ++sweep) {
			for (uint32_t vertex = 0; vertex < count; ++vertex) {
				if (fixed[vertex]) {
					next[vertex] = u[vertex];
					continue;
				}
				glm::vec3 sum(0.0f);
				float total = 0.0f;
				for (uint32_t at = topology.NeighbourStart[vertex]; at < topology.NeighbourStart[vertex + 1];
					 ++at) {
					sum += u[topology.NeighbourRing[at]] * topology.NeighbourWeight[at];
					total += topology.NeighbourWeight[at];
				}
				next[vertex] =
					total > 0.0f ? (1.0f - SPREAD_SHARE) * u[vertex] + SPREAD_SHARE * sum / total : u[vertex];
			}
			u.swap(next);
		}

		// Rim: the volume the dent and its spread took, net of what the spread
		// already pushed out, goes back along the normal outside the contact.
		float volume = 0.0f, weightSum = 0.0f;
		for (uint32_t vertex = 0; vertex < count; ++vertex) {
			const glm::vec3 n = vertex < inputs.Normals.size() ? inputs.Normals[vertex] : glm::vec3(0.0f);
			volume -= topology.VertexArea[vertex] * glm::dot(u[vertex], n);
			if (!fixed[vertex])
				weightSum += topology.VertexArea[vertex] * RimProfile(reach[vertex], patch[vertex]);
		}
		volume = std::max(volume, 0.0f);
		out.Target.assign(count, glm::vec3(0.0f));
		for (uint32_t vertex = 0; vertex < count; ++vertex) {
			glm::vec3 target = u[vertex];
			if (!fixed[vertex] && weightSum > 0.0f && settings.Bulge > 0.0f) {
				const glm::vec3 n = vertex < inputs.Normals.size() ? inputs.Normals[vertex] : glm::vec3(0.0f);
				const float contactDepth = patch[vertex] / std::max(settings.Falloff, 1e-6f);
				float rise = settings.Bulge * volume * RimProfile(reach[vertex], patch[vertex]) / weightSum;
				rise = std::min(rise, contactDepth / 3.0f);
				target += n * rise;
			}
			out.Target[vertex] = target;
		}

		// Dynamics: a spring of time constant `Recovery` toward the target.
		const float dt = std::max(deltaSeconds, 0.0f);
		const bool instant = !(settings.Recovery > 0.0f) || dt <= 0.0f;
		const float omega = RECOVERY_RATE / std::max(settings.Recovery, 1e-4f);
		const float zeta = std::clamp(1.0f - settings.Overshoot, 0.05f, 1.0f);
		const float memoryFade = settings.MemoryTime > 0.0f ? std::exp(-dt / settings.MemoryTime) : 0.0f;
		out.Positions.resize(count);
		out.Pressure.assign(count, 0.0f);
		out.Memory.resize(count);
		for (uint32_t vertex = 0; vertex < count; ++vertex) {
			glm::vec3 &offset = state.Offset[vertex];
			glm::vec3 &velocity = state.Velocity[vertex];
			if (instant) {
				offset = out.Target[vertex];
				velocity = glm::vec3(0.0f);
			} else {
				velocity = (velocity + dt * omega * omega * (out.Target[vertex] - offset)) /
						   (1.0f + 2.0f * zeta * omega * dt + omega * omega * dt * dt);
				offset += dt * velocity;
			}
			// The spring shapes release and wobble; it never leaves skin inside
			// a contactor, so the result is projected out of the nearest one.
			glm::vec3 position = inputs.Positions[vertex] + offset;
			const Probe after = Nearest(contactors, bricks, position);
			if (after.Contactor >= 0 && after.Distance < 0.0f) {
				position += after.Gradient * -after.Distance;
				offset = position - inputs.Positions[vertex];
				velocity -= after.Gradient * std::min(0.0f, glm::dot(velocity, after.Gradient));
			}
			out.Positions[vertex] = position;
			const float d = probes[vertex].Contactor >= 0 ? -probes[vertex].Distance : 0.0f;
			const float pressure = d > 0.0f ? std::clamp(hard[vertex] / d, 0.0f, 1.0f) : 0.0f;
			out.Pressure[vertex] = pressure;
			float &memory = state.Memory[vertex];
			memory = pressure + (memory - pressure) * memoryFade;
			out.Memory[vertex] = memory;
		}

		// Reports, one per contactor in touch.
		out.Reports.clear();
		for (size_t c = 0; c < contactors.size(); ++c) {
			if (!(depth[c] > 0.0f)) continue;
			ContactReport report;
			report.Contactor = contactors[c].Source;
			report.Depth = depth[c];
			glm::vec3 point(0.0f), normal(0.0f);
			float weight = 0.0f;
			for (uint32_t vertex = 0; vertex < count; ++vertex) {
				glm::vec3 gradient;
				const float d = -ContactorDistance(contactors[c], bricks, inputs.Positions[vertex], gradient);
				if (d <= 0.0f) continue;
				point += out.Positions[vertex] * d;
				normal -= gradient * d;
				weight += d;
				if (probes[vertex].Contactor == int32_t(c))
					report.Pressure = std::max(report.Pressure, out.Pressure[vertex]);
			}
			point /= weight;
			normal = SafeNormalize(normal, glm::vec3(0, 1, 0));
			report.Point = core::Vector3(point.x, point.y, point.z);
			report.Normal = core::Vector3(normal.x, normal.y, normal.z);
			out.Reports.push_back(report);
		}
	}

	glm::vec3 PnPoint(const glm::vec3 p[3], const glm::vec3 n[3], const glm::vec3 &w) {
		const auto lift = [&](int i, int j) {
			return (2.0f * p[i] + p[j] - glm::dot(p[j] - p[i], n[i]) * n[i]) / 3.0f;
		};
		const glm::vec3 b210 = lift(0, 1), b120 = lift(1, 0), b021 = lift(1, 2), b012 = lift(2, 1),
						b102 = lift(2, 0), b201 = lift(0, 2);
		const glm::vec3 edges = (b210 + b120 + b021 + b012 + b102 + b201) / 6.0f;
		const glm::vec3 centre = (p[0] + p[1] + p[2]) / 3.0f;
		const glm::vec3 b111 = edges + (edges - centre) * 0.5f;
		const float a = w.x, b = w.y, c = w.z;
		return p[0] * (a * a * a) + p[1] * (b * b * b) + p[2] * (c * c * c) + b210 * (3 * a * a * b) +
			   b120 * (3 * a * b * b) + b201 * (3 * a * a * c) + b021 * (3 * b * b * c) +
			   b102 * (3 * a * c * c) + b012 * (3 * b * c * c) + b111 * (6 * a * b * c);
	}

	WrinkleTopology BuildWrinkleTopology(
		const Topology &coarse,
		std::span<const glm::vec3> rest,
		std::span<const glm::vec3> restNormals,
		std::span<const glm::vec2> uvs,
		int32_t subdivision
	) {
		WrinkleTopology result;
		result.CoarseTriangles = coarse.Triangles;
		const uint32_t factor = 1u << std::clamp(subdivision, 0, 3);
		const size_t triangleCount = coarse.Triangles.size() / 3;
		std::vector<glm::vec3> coarseNormals(coarse.VertexCount);
		{
			std::vector<glm::vec4> unusedTangents;
			if (restNormals.size() == coarse.VertexCount)
				for (uint32_t v = 0; v < coarse.VertexCount; ++v)
					coarseNormals[v] = SafeNormalize(restNormals[v], glm::vec3(0, 1, 0));
			else
				RebuildNormals(coarse, rest, uvs, coarseNormals, unusedTangents);
		}

		// Studs per UV unit over the whole mesh, so seed coordinates are lengths.
		double restLength = 0.0, uvLength = 0.0;
		for (size_t t = 0; t < triangleCount && !uvs.empty(); ++t)
			for (int k = 0; k < 3; ++k) {
				const uint32_t a = coarse.Triangles[t * 3 + k], b = coarse.Triangles[t * 3 + (k + 1) % 3];
				restLength += Length(rest[b] - rest[a]);
				uvLength += std::sqrt(glm::dot(uvs[b] - uvs[a], uvs[b] - uvs[a]));
			}
		const float uvScale = uvLength > 1e-12 ? float(restLength / uvLength) : 1.0f;

		// Shared fine vertices: corners keep their coarse id; edge points are
		// keyed by their ordered coarse edge and step.
		std::unordered_map<uint64_t, uint32_t> edgePoints;
		std::vector<uint32_t> cornerPoint(coarse.VertexCount, UINT32_MAX);
		const auto add = [&](uint32_t triangle, const glm::vec3 &weights) {
			const uint32_t id = static_cast<uint32_t>(result.BaseTriangle.size());
			result.BaseTriangle.push_back(triangle);
			result.Barycentric.push_back(weights);
			return id;
		};
		const auto latticePoint = [&](uint32_t triangle, uint32_t i, uint32_t j) {
			// Weights (1 - (i + j) / f, i / f, j / f) on the triangle's corners.
			const uint32_t *c = &coarse.Triangles[size_t(triangle) * 3];
			const uint32_t k = factor - i - j;
			const glm::vec3 weights(float(k) / factor, float(i) / factor, float(j) / factor);
			if (i == 0 && j == 0) {
				if (cornerPoint[c[0]] == UINT32_MAX) cornerPoint[c[0]] = add(triangle, {1, 0, 0});
				return cornerPoint[c[0]];
			}
			if (i == factor) {
				if (cornerPoint[c[1]] == UINT32_MAX) cornerPoint[c[1]] = add(triangle, {0, 1, 0});
				return cornerPoint[c[1]];
			}
			if (j == factor) {
				if (cornerPoint[c[2]] == UINT32_MAX) cornerPoint[c[2]] = add(triangle, {0, 0, 1});
				return cornerPoint[c[2]];
			}
			// On an edge: the step from its lower coarse vertex.
			uint32_t a = UINT32_MAX, b = UINT32_MAX, step = 0;
			if (j == 0) {
				a = c[0];
				b = c[1];
				step = i;
			} else if (i == 0) {
				a = c[0];
				b = c[2];
				step = j;
			} else if (k == 0) {
				a = c[1];
				b = c[2];
				step = j;
			}
			if (a == UINT32_MAX) return add(triangle, weights);
			if (a > b) {
				std::swap(a, b);
				step = factor - step;
			}
			const uint64_t key = (uint64_t(a) << 34) | (uint64_t(b) << 4) | step;
			const auto found = edgePoints.find(key);
			if (found != edgePoints.end()) return found->second;
			const uint32_t id = add(triangle, weights);
			edgePoints.emplace(key, id);
			return id;
		};
		for (uint32_t triangle = 0; triangle < triangleCount; ++triangle) {
			std::vector<uint32_t> row;
			const auto point = [&](uint32_t i, uint32_t j) { return latticePoint(triangle, i, j); };
			for (uint32_t i = 0; i < factor; ++i)
				for (uint32_t j = 0; j < factor - i; ++j) {
					const uint32_t p = point(i, j), q = point(i + 1, j), r = point(i, j + 1);
					result.Triangles.insert(result.Triangles.end(), {p, q, r});
					if (i + j + 1 < factor) {
						const uint32_t s = point(i + 1, j + 1);
						result.Triangles.insert(result.Triangles.end(), {q, s, r});
					}
				}
		}

		const auto fineCount = static_cast<uint32_t>(result.BaseTriangle.size());
		result.Rest.resize(fineCount);
		result.UVs.resize(fineCount);
		result.Coordinates.resize(fineCount);
		std::vector<glm::vec3> fineNormals(fineCount);
		for (uint32_t vertex = 0; vertex < fineCount; ++vertex) {
			const uint32_t *c = &coarse.Triangles[size_t(result.BaseTriangle[vertex]) * 3];
			const glm::vec3 p[3]{rest[c[0]], rest[c[1]], rest[c[2]]};
			const glm::vec3 n[3]{coarseNormals[c[0]], coarseNormals[c[1]], coarseNormals[c[2]]};
			const glm::vec3 w = result.Barycentric[vertex];
			result.Rest[vertex] = PnPoint(p, n, w);
			fineNormals[vertex] = SafeNormalize(n[0] * w.x + n[1] * w.y + n[2] * w.z, glm::vec3(0, 1, 0));
			if (!uvs.empty()) result.UVs[vertex] = uvs[c[0]] * w.x + uvs[c[1]] * w.y + uvs[c[2]] * w.z;
			result.Coordinates[vertex] = result.UVs[vertex] * uvScale;
		}
		result.Fine = BuildTopology(result.Rest, fineNormals, result.Triangles);
		result.EdgeRest.resize(result.Fine.NeighbourRing.size());
		for (uint32_t vertex = 0; vertex < fineCount; ++vertex)
			for (uint32_t at = result.Fine.NeighbourStart[vertex];
				 at < result.Fine.NeighbourStart[vertex + 1];
				 ++at)
				result.EdgeRest[at] =
					Length(result.Rest[result.Fine.NeighbourRing[at]] - result.Rest[vertex]);

		// Bending links: across each fine edge (by group), its two opposite vertices.
		struct Opposite {
			uint64_t Edge;
			uint32_t Vertex;
		};
		std::vector<Opposite> opposites;
		const auto &group = result.Fine.Group;
		for (size_t t = 0; t < result.Triangles.size() / 3; ++t)
			for (int k = 0; k < 3; ++k) {
				const uint32_t a = group[result.Triangles[t * 3 + (k + 1) % 3]];
				const uint32_t b = group[result.Triangles[t * 3 + (k + 2) % 3]];
				opposites.push_back(
					{(uint64_t(std::min(a, b)) << 32) | std::max(a, b), group[result.Triangles[t * 3 + k]]}
				);
			}
		std::sort(opposites.begin(), opposites.end(), [](const Opposite &l, const Opposite &r) {
			return l.Edge != r.Edge ? l.Edge < r.Edge : l.Vertex < r.Vertex;
		});
		std::vector<std::vector<uint32_t>> bend(fineCount);
		for (size_t at = 0; at + 1 < opposites.size(); ++at) {
			if (opposites[at].Edge != opposites[at + 1].Edge) continue;
			const uint32_t a = opposites[at].Vertex, b = opposites[at + 1].Vertex;
			if (a == b) continue;
			bend[a].push_back(b);
			bend[b].push_back(a);
		}
		result.BendStart.assign(1, 0);
		for (uint32_t vertex = 0; vertex < fineCount; ++vertex) {
			auto &list = bend[group[vertex]];
			std::sort(list.begin(), list.end());
			list.erase(std::unique(list.begin(), list.end()), list.end());
			for (const uint32_t other : list) {
				result.BendRing.push_back(other);
				result.BendRest.push_back(Length(result.Rest[other] - result.Rest[vertex]));
			}
			result.BendStart.push_back(static_cast<uint32_t>(result.BendRing.size()));
		}

		// A fine vertex on an open coarse edge is held: hems and seams do not wave.
		result.Pinned.assign(fineCount, 0);
		for (uint32_t vertex = 0; vertex < fineCount; ++vertex)
			result.Pinned[vertex] = result.Fine.Boundary[vertex];
		return result;
	}

	void SolveWrinkles(
		const WrinkleTopology &topology,
		const WrinkleMesh &settings,
		std::span<const glm::vec3> coarsePositions,
		std::span<const glm::vec3> coarseNormals,
		std::span<const glm::vec4> tension,
		std::span<const float> radiusScale,
		WrinkleState &state,
		std::vector<glm::vec3> &out
	) {
		const auto count = static_cast<uint32_t>(topology.BaseTriangle.size());
		state.Offset.resize(count, glm::vec3(0.0f));
		std::vector<glm::vec3> anchor(count), anchorNormal(count), x(count), next(count);
		std::vector<glm::vec3> frameU(count), frameV(count), frameN(count);
		std::vector<float> radius(count);
		const float wavelength =
			settings.Wavelength > 0.0f
				? settings.Wavelength
				: WrinkleWavelength(settings.FabricStiffness, settings.SubstrateStiffness);
		// Each fine vertex's base plane: the coarse triangle's own plane, which
		// it never goes under, even where the PN patch of a concave crease would.
		std::vector<float> plane(count);
		const auto project = [&](uint32_t vertex, const glm::vec3 &position) {
			glm::vec3 offset = position - anchor[vertex];
			const float r = radius[vertex];
			const glm::vec3 n = anchorNormal[vertex];
			float along = std::clamp(glm::dot(offset, n), 0.0f, r);
			glm::vec3 slide = offset - n * glm::dot(offset, n);
			const float slideLength = Length(slide);
			const float slideLimit = WRINKLE_TANGENTIAL_SHARE * r;
			if (slideLength > slideLimit) slide *= slideLimit / slideLength;
			offset = n * along + slide;
			const float total = Length(offset);
			if (total > r) offset *= r / std::max(total, 1e-20f);
			const glm::vec3 projected = anchor[vertex] + offset;
			return projected +
				   frameN[vertex] * std::max(0.0f, plane[vertex] - glm::dot(projected, frameN[vertex]));
		};
		for (uint32_t vertex = 0; vertex < count; ++vertex) {
			const uint32_t *c = &topology.CoarseTriangles[size_t(topology.BaseTriangle[vertex]) * 3];
			const glm::vec3 p[3]{coarsePositions[c[0]], coarsePositions[c[1]], coarsePositions[c[2]]};
			const glm::vec3 n[3]{
				SafeNormalize(coarseNormals[c[0]], glm::vec3(0, 1, 0)),
				SafeNormalize(coarseNormals[c[1]], glm::vec3(0, 1, 0)),
				SafeNormalize(coarseNormals[c[2]], glm::vec3(0, 1, 0)),
			};
			const glm::vec3 w = topology.Barycentric[vertex];
			anchorNormal[vertex] = SafeNormalize(n[0] * w.x + n[1] * w.y + n[2] * w.z, glm::vec3(0, 1, 0));
			frameU[vertex] = SafeNormalize(p[1] - p[0], glm::vec3(1, 0, 0));
			frameN[vertex] = SafeNormalize(glm::cross(p[1] - p[0], p[2] - p[0]), anchorNormal[vertex]);
			frameV[vertex] = glm::cross(frameN[vertex], frameU[vertex]);
			plane[vertex] = glm::dot(p[0] * w.x + p[1] * w.y + p[2] * w.z, frameN[vertex]);
			// The PN point hides the facets where it bulges; where a concave
			// crease would put it under its triangle, it sits on the triangle.
			const glm::vec3 curved = PnPoint(p, n, w);
			anchor[vertex] =
				curved + frameN[vertex] * std::max(0.0f, plane[vertex] - glm::dot(curved, frameN[vertex]));
			const float scale = radiusScale.empty() ? 1.0f
													: radiusScale[c[0]] * w.x + radiusScale[c[1]] * w.y +
														  radiusScale[c[2]] * w.z;
			radius[vertex] = topology.Pinned[vertex] ? 0.0f : std::max(settings.Radius * scale, 0.0f);
			const glm::vec3 &held = state.Offset[vertex];
			glm::vec3 guess =
				anchor[vertex] + frameU[vertex] * held.x + frameV[vertex] * held.y + frameN[vertex] * held.z;
			// Seeds: where the base is squashed, the fabric's own crest pattern.
			const glm::vec4 measured = tension.empty()
										   ? glm::vec4(0.0f)
										   : tension[c[0]] * w.x + tension[c[1]] * w.y + tension[c[2]] * w.z;
			const float turn = 0.5f * std::atan2(measured.w, measured.z);
			if (measured.x > 0.0f && (measured.z != 0.0f || measured.w != 0.0f)) {
				const float seed = WrinkleHeight(
					topology.Coordinates[vertex],
					glm::vec2(std::cos(turn), std::sin(turn)),
					measured.x,
					wavelength,
					settings.Sharpness,
					settings.Seed
				);
				const float lifted = glm::dot(guess - anchor[vertex], anchorNormal[vertex]);
				if (lifted < seed) guess += anchorNormal[vertex] * (seed - lifted);
			}
			x[vertex] = project(vertex, guess);
		}
		const auto &fine = topology.Fine;
		const float shrink = std::clamp(settings.PreStretch, 0.1f, 1.0f);
		const float bending = std::clamp(settings.Bending, 0.0f, 1.0f);
		for (int32_t sweep = 0; sweep < std::max(settings.Iterations, 0); ++sweep) {
			for (uint32_t vertex = 0; vertex < count; ++vertex) {
				if (radius[vertex] <= 0.0f) {
					next[vertex] = anchor[vertex];
					continue;
				}
				glm::vec3 correction(0.0f);
				float links = 0.0f;
				for (uint32_t at = fine.NeighbourStart[vertex]; at < fine.NeighbourStart[vertex + 1]; ++at) {
					const glm::vec3 d = x[fine.NeighbourRing[at]] - x[vertex];
					const float length = Length(d);
					if (length > 1e-12f)
						correction += 0.5f * (length - shrink * topology.EdgeRest[at]) * d / length;
					links += 1.0f;
				}
				for (uint32_t at = topology.BendStart[vertex]; at < topology.BendStart[vertex + 1]; ++at) {
					const glm::vec3 d = x[topology.BendRing[at]] - x[vertex];
					const float length = Length(d);
					if (length > 1e-12f)
						correction += bending * 0.5f * (length - shrink * topology.BendRest[at]) * d / length;
					links += bending;
				}
				next[vertex] =
					project(vertex, x[vertex] + WRINKLE_RELAXATION * correction / std::max(links, 1.0f));
			}
			x.swap(next);
		}
		out.resize(count);
		for (uint32_t vertex = 0; vertex < count; ++vertex) {
			// Seam twins draw their group's position, so a seam cannot open.
			const uint32_t group = fine.Group[vertex];
			out[vertex] = x[group];
			const glm::vec3 offset = x[group] - anchor[group];
			state.Offset[vertex] = glm::vec3(
				glm::dot(offset, frameU[vertex]),
				glm::dot(offset, frameV[vertex]),
				glm::dot(offset, frameN[vertex])
			);
		}
	}
}
