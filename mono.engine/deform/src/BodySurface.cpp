// See `engine/deform/BodySurface.hpp`.

#include <engine/deform/BodySurface.hpp>
#include <engine/scene/deform/MeshTracker.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <map>

namespace engine::deform {

	namespace {
		float Length(const Vector3 &v) {
			return std::sqrt(v.MagnitudeSquared());
		}

		Vector3 Normalised(const Vector3 &v) {
			const float l = Length(v);
			return l > 1e-12f ? v / l : Vector3(0, 1, 0);
		}

		Vector3 Lerp(const Vector3 &a, const Vector3 &b, float t) {
			return a + (b - a) * t;
		}

		Vector3 Min(const Vector3 &a, const Vector3 &b) {
			return Vector3(std::min(a.X, b.X), std::min(a.Y, b.Y), std::min(a.Z, b.Z));
		}

		Vector3 Max(const Vector3 &a, const Vector3 &b) {
			return Vector3(std::max(a.X, b.X), std::max(a.Y, b.Y), std::max(a.Z, b.Z));
		}

		float BoxDistanceSquared(const Vector3 &p, const Vector3 &low, const Vector3 &high) {
			const float dx = std::max({low.X - p.X, 0.0f, p.X - high.X});
			const float dy = std::max({low.Y - p.Y, 0.0f, p.Y - high.Y});
			const float dz = std::max({low.Z - p.Z, 0.0f, p.Z - high.Z});
			return dx * dx + dy * dy + dz * dz;
		}

		// Where on triangle abc the nearest point to p lies: 0 the face, 1 to 3
		// corner a, b or c, 4 to 6 edge ab, bc or ca (Ericson, Real-Time
		// Collision Detection, 5.1.5), with its barycentric weights.
		int ClosestOnTriangle(
			const Vector3 &p, const Vector3 &a, const Vector3 &b, const Vector3 &c, Vector3 &weights
		) {
			const Vector3 ab = b - a, ac = c - a, ap = p - a;
			const float d1 = ab.Dot(ap), d2 = ac.Dot(ap);
			if (d1 <= 0.0f && d2 <= 0.0f) {
				weights = Vector3(1, 0, 0);
				return 1;
			}
			const Vector3 bp = p - b;
			const float d3 = ab.Dot(bp), d4 = ac.Dot(bp);
			if (d3 >= 0.0f && d4 <= d3) {
				weights = Vector3(0, 1, 0);
				return 2;
			}
			const float vc = d1 * d4 - d3 * d2;
			if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) {
				const float v = d1 / (d1 - d3);
				weights = Vector3(1 - v, v, 0);
				return 4;
			}
			const Vector3 cp = p - c;
			const float d5 = ab.Dot(cp), d6 = ac.Dot(cp);
			if (d6 >= 0.0f && d5 <= d6) {
				weights = Vector3(0, 0, 1);
				return 3;
			}
			const float vb = d5 * d2 - d1 * d6;
			if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) {
				const float w = d2 / (d2 - d6);
				weights = Vector3(1 - w, 0, w);
				return 6;
			}
			const float va = d3 * d6 - d5 * d4;
			if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) {
				const float w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
				weights = Vector3(0, 1 - w, w);
				return 5;
			}
			const float denom = 1.0f / (va + vb + vc);
			const float v = vb * denom, w = vc * denom;
			weights = Vector3(1 - v - w, v, w);
			return 0;
		}

		uint64_t TopologyKey(const std::vector<uint32_t> &indices, size_t vertices) {
			uint64_t hash = 1469598103934665603ull ^ (uint64_t(vertices) << 32) ^ indices.size();
			for (size_t i = 0; i < indices.size(); i += 1 + indices.size() / 4096)
				hash = (hash ^ indices[i]) * 1099511628211ull;
			return hash;
		}
	}

	bool BodySurface::Update(const ecs::Store &store, ecs::Entity mesh) {
		std::vector<Vector3> posed;
		if (!scene::PoseMesh(store, mesh, posed)) return false;
		const uint32_t triangles = scene::MeshTriangleCount(store, mesh);
		if (triangles == 0) return false;
		// The index list is read through the topology, which also gives the
		// vertex count; read only when the vertex count or triangle count moves
		// or nothing is built yet.
		std::vector<uint32_t> indices;
		std::vector<uint16_t> labels;
		if (Triangles.empty() || posed.size() != SourceVertices ||
			size_t(triangles) * 3 != SourceIndices.size()) {
			scene::MeshTopology topology;
			if (!scene::TopologyOf(store, mesh, topology)) return false;
			indices = std::move(topology.Indices);
			(void)scene::VertexLabels(store, mesh, RegionChannel, labels);
			Update(posed, indices, labels);
			return true;
		}
		Update(posed, SourceIndices, {});
		return true;
	}

	void BodySurface::Update(
		const std::vector<Vector3> &posed,
		const std::vector<uint32_t> &indices,
		const std::vector<uint16_t> &labels
	) {
		const uint64_t key = TopologyKey(indices, posed.size());
		if (Triangles.empty() || key != SourceTopology || posed.size() != SourceVertices) {
			SourceIndices = indices;
			SourceVertices = posed.size();
			SourceTopology = key;
			Rebuild(posed, labels);
			Fresh = true;
		}
		// Welded positions: the first mesh vertex of each weld.
		std::vector<Vector3> welded(Was.size());
		std::vector<uint8_t> set(Was.size(), 0);
		for (size_t v = 0; v < Weld.size() && v < posed.size(); ++v) {
			const uint32_t w = Weld[v];
			if (!set[w]) {
				welded[w] = posed[v];
				set[w] = 1;
			}
		}
		if (Fresh) {
			Was = welded;
			Now = std::move(welded);
			Normals(Now, NowNormals);
			WasNormals = NowNormals;
			Fresh = false;
		} else {
			Was.swap(Now);
			WasNormals.swap(NowNormals);
			Now = std::move(welded);
			Normals(Now, NowNormals);
		}
		PosedTime = NAN;
		Refit();
	}

	void BodySurface::Rebuild(const std::vector<Vector3> &posed, const std::vector<uint16_t> &labels) {
		// Weld by position at a scale relative to the mesh's size.
		float extent = 0.0f;
		for (const Vector3 &p : posed)
			extent = std::max(extent, std::abs(p.X) + std::abs(p.Y) + std::abs(p.Z));
		const float cell = std::max(extent, 1.0f) * 1e-6f;
		std::map<std::array<int64_t, 3>, uint32_t> welded;
		Weld.assign(posed.size(), 0);
		uint32_t count = 0;
		for (size_t v = 0; v < posed.size(); ++v) {
			const Vector3 &p = posed[v];
			const std::array<int64_t, 3> key{
				int64_t(std::llround(p.X / cell)),
				int64_t(std::llround(p.Y / cell)),
				int64_t(std::llround(p.Z / cell))
			};
			const auto [it, added] = welded.emplace(key, count);
			if (added) ++count;
			Weld[v] = it->second;
		}
		Was.assign(count, Vector3());
		Now.assign(count, Vector3());

		Triangles.clear();
		TriangleRegions.clear();
		std::map<uint16_t, uint8_t> distinct;
		for (size_t t = 0; t + 2 < SourceIndices.size(); t += 3) {
			const uint32_t ia = SourceIndices[t], ib = SourceIndices[t + 1], ic = SourceIndices[t + 2];
			if (ia >= Weld.size() || ib >= Weld.size() || ic >= Weld.size()) continue;
			const uint32_t a = Weld[ia], b = Weld[ib], c = Weld[ic];
			if (a == b || b == c || a == c) continue;
			Triangles.insert(Triangles.end(), {a, b, c});
			const uint16_t region = ia < labels.size() ? labels[ia] : 0;
			TriangleRegions.push_back(region);
			distinct[region] = 1;
		}
		Regions = std::max<size_t>(distinct.size(), 1);

		// Neighbours across each edge, by the edge's welded ends.
		const size_t n = Triangles.size() / 3;
		Across.assign(n * 3, UINT32_MAX);
		std::map<std::pair<uint32_t, uint32_t>, std::pair<uint32_t, uint8_t>> open;
		for (uint32_t t = 0; t < n; ++t)
			for (uint8_t e = 0; e < 3; ++e) {
				const uint32_t u = Triangles[t * 3 + e], v = Triangles[t * 3 + (e + 1) % 3];
				const auto key = std::pair(std::min(u, v), std::max(u, v));
				const auto found = open.find(key);
				if (found == open.end()) {
					open.emplace(key, std::pair(t, e));
				} else {
					Across[size_t(t) * 3 + e] = found->second.first;
					Across[size_t(found->second.first) * 3 + found->second.second] = t;
					open.erase(found);
				}
			}
		Open.assign(count, 0);
		for (const auto &[edge, owner] : open)
			Open[edge.first] = Open[edge.second] = 1;

		// A median-split tree over the triangles as first posed.
		std::vector<Vector3> centres(n);
		std::vector<Vector3> positions(count);
		for (size_t v = 0; v < Weld.size(); ++v)
			positions[Weld[v]] = posed[v];
		for (size_t t = 0; t < n; ++t)
			centres[t] = (positions[Triangles[t * 3]] + positions[Triangles[t * 3 + 1]] +
						  positions[Triangles[t * 3 + 2]]) /
						 3.0f;
		Order.resize(n);
		for (uint32_t t = 0; t < n; ++t)
			Order[t] = t;
		Nodes.clear();
		Nodes.reserve(n * 2);
		if (n > 0) BuildNode(0, uint32_t(n), centres);
	}

	uint32_t BodySurface::BuildNode(uint32_t first, uint32_t count, const std::vector<Vector3> &centres) {
		const uint32_t index = uint32_t(Nodes.size());
		Nodes.emplace_back();
		if (count <= 4) {
			Nodes[index].First = first;
			Nodes[index].Count = count;
			return index;
		}
		Vector3 low = centres[Order[first]], high = low;
		for (uint32_t k = first; k < first + count; ++k) {
			low = Min(low, centres[Order[k]]);
			high = Max(high, centres[Order[k]]);
		}
		const Vector3 size = high - low;
		const int axis = size.X >= size.Y && size.X >= size.Z ? 0 : (size.Y >= size.Z ? 1 : 2);
		auto along = [axis](const Vector3 &v) { return axis == 0 ? v.X : (axis == 1 ? v.Y : v.Z); };
		const uint32_t half = count / 2;
		std::nth_element(
			Order.begin() + first,
			Order.begin() + first + half,
			Order.begin() + first + count,
			[&](uint32_t a, uint32_t b) {
				const float ca = along(centres[a]), cb = along(centres[b]);
				return ca < cb || (ca == cb && a < b);
			}
		);
		const uint32_t left = BuildNode(first, half, centres);
		const uint32_t right = BuildNode(first + half, count - half, centres);
		Nodes[index].First = left;
		Nodes[index].Right = right;
		Nodes[index].Count = 0;
		return index;
	}

	void BodySurface::Refit() {
		// Children always follow their parent, so a backwards pass sees both
		// children of a node before the node.
		for (size_t i = Nodes.size(); i-- > 0;) {
			Node &node = Nodes[i];
			if (node.Count > 0) {
				const uint32_t t0 = Order[node.First];
				node.Low = node.High = Was[Triangles[size_t(t0) * 3]];
				for (uint32_t k = node.First; k < node.First + node.Count; ++k) {
					const size_t t = Order[k];
					for (int c = 0; c < 3; ++c) {
						const uint32_t v = Triangles[t * 3 + size_t(c)];
						node.Low = Min(node.Low, Min(Was[v], Now[v]));
						node.High = Max(node.High, Max(Was[v], Now[v]));
					}
				}
			} else {
				node.Low = Min(Nodes[node.First].Low, Nodes[node.Right].Low);
				node.High = Max(Nodes[node.First].High, Nodes[node.Right].High);
			}
		}
	}

	void
	BodySurface::Normals(const std::vector<Vector3> &positions, std::vector<Vector3> &vertexNormals) const {
		// Angle-weighted: each face adds its normal times its corner angle.
		vertexNormals.assign(positions.size(), Vector3());
		for (size_t t = 0; t + 2 < Triangles.size(); t += 3) {
			const uint32_t v[3] = {Triangles[t], Triangles[t + 1], Triangles[t + 2]};
			const Vector3 face =
				Normalised((positions[v[1]] - positions[v[0]]).Cross(positions[v[2]] - positions[v[0]]));
			for (int k = 0; k < 3; ++k) {
				const Vector3 e1 = Normalised(positions[v[(k + 1) % 3]] - positions[v[k]]);
				const Vector3 e2 = Normalised(positions[v[(k + 2) % 3]] - positions[v[k]]);
				const float angle = std::acos(std::clamp(e1.Dot(e2), -1.0f, 1.0f));
				vertexNormals[v[k]] = vertexNormals[v[k]] + face * angle;
			}
		}
		for (Vector3 &n : vertexNormals)
			n = Normalised(n);
	}

	bool BodySurface::Near(const Vector3 &point, float margin) const {
		if (Nodes.empty()) return false;
		return BoxDistanceSquared(point, Nodes[0].Low, Nodes[0].High) <= margin * margin;
	}

	void BodySurface::PoseAt(float t) const {
		if (t == PosedTime) return;
		PosedTime = t;
		Posed.resize(Now.size());
		PosedReach = 0.0f;
		for (size_t v = 0; v < Now.size(); ++v) {
			Posed[v] = Lerp(Was[v], Now[v], t);
			PosedReach =
				std::max({PosedReach, std::abs(Posed[v].X), std::abs(Posed[v].Y), std::abs(Posed[v].Z)});
		}
		// The tree's boxes around the posed corners, children before parents.
		PosedLow.resize(Nodes.size());
		PosedHigh.resize(Nodes.size());
		for (size_t i = Nodes.size(); i-- > 0;) {
			const Node &node = Nodes[i];
			if (node.Count > 0) {
				PosedLow[i] = PosedHigh[i] = Posed[Triangles[size_t(Order[node.First]) * 3]];
				for (uint32_t k = node.First; k < node.First + node.Count; ++k)
					for (int c = 0; c < 3; ++c) {
						const Vector3 &v = Posed[Triangles[size_t(Order[k]) * 3 + size_t(c)]];
						PosedLow[i] = Min(PosedLow[i], v);
						PosedHigh[i] = Max(PosedHigh[i], v);
					}
			} else {
				PosedLow[i] = Min(PosedLow[node.First], PosedLow[node.Right]);
				PosedHigh[i] = Max(PosedHigh[node.First], PosedHigh[node.Right]);
			}
		}
	}

	void BodySurface::Test(
		const Vector3 &point, float t, uint32_t triangle, std::optional<Hit> &best, float &bestSquared
	) const {
		const size_t base = size_t(triangle) * 3;
		const uint32_t ia = Triangles[base], ib = Triangles[base + 1], ic = Triangles[base + 2];
		const Vector3 &a = Posed[ia], &b = Posed[ib], &c = Posed[ic];
		Vector3 weights;
		const int feature = ClosestOnTriangle(point, a, b, c, weights);
		const Vector3 q = a * weights.X + b * weights.Y + c * weights.Z;
		const float squared = (point - q).MagnitudeSquared();
		if (best && squared >= bestSquared) return;
		const Vector3 face = Normalised((b - a).Cross(c - a));
		Vector3 pseudo = face;
		auto faceOf = [&](uint32_t other) {
			const size_t o = size_t(other) * 3;
			const Vector3 &pa = Posed[Triangles[o]], &pb = Posed[Triangles[o + 1]],
						  &pc = Posed[Triangles[o + 2]];
			return Normalised((pb - pa).Cross(pc - pa));
		};
		bool boundary = false;
		if (feature >= 1 && feature <= 3) {
			const uint32_t v = Triangles[base + size_t(feature - 1)];
			pseudo = Normalised(Lerp(WasNormals[v], NowNormals[v], t));
			boundary = v < Open.size() && Open[v];
		} else if (feature >= 4) {
			const uint32_t other = Across[base + size_t(feature - 4)];
			if (other != UINT32_MAX)
				pseudo = Normalised(face + faceOf(other));
			else
				boundary = true;
		}
		const Vector3 offset = point - q;
		const float distance = std::sqrt(squared);
		const float side = offset.Dot(pseudo);
		Hit hit;
		hit.Point = q;
		hit.Distance = side < 0.0f ? -distance : distance;
		// Out along the offset when well outside (sharper at a convex corner),
		// along the pseudo-normal otherwise.
		hit.Normal = side > 1e-6f && distance > 1e-6f ? offset / distance : pseudo;
		hit.Triangle = triangle;
		hit.Region = TriangleRegions[triangle];
		const Vector3 was = Was[ia] * weights.X + Was[ib] * weights.Y + Was[ic] * weights.Z;
		const Vector3 now = Now[ia] * weights.X + Now[ib] * weights.Y + Now[ic] * weights.Z;
		hit.Motion = now - was;
		hit.Boundary = boundary;
		hit.Corners[0] = ia;
		hit.Corners[1] = ib;
		hit.Corners[2] = ic;
		hit.Weights = weights;
		best = hit;
		bestSquared = squared;
	}

	std::optional<BodySurface::Hit>
	BodySurface::Nearest(const Vector3 &point, float t, uint32_t hint, int skipRegion, float limit) const {
		std::optional<Hit> best;
		float bestSquared = std::isfinite(limit) ? limit * limit : INFINITY;
		const size_t n = TriangleCount();
		if (n == 0) return best;
		const float time = std::clamp(t, 0.0f, 1.0f);
		PoseAt(time);
		auto skipped = [&](uint32_t triangle) {
			return skipRegion >= 0 && TriangleRegions[triangle] == uint16_t(skipRegion);
		};

		// Walk from the hint to better neighbours: a tight bound for the tree.
		// Once there is a best, testing a triangle again changes nothing, so
		// the walked ones are not tested again in the tree.
		std::array<uint32_t, 1 + 8 * 3> walked;
		size_t walkedCount = 0;
		if (hint < n && !skipped(hint)) {
			Test(point, time, hint, best, bestSquared);
			walked[walkedCount++] = hint;
			for (int step = 0; step < 8 && best; ++step) {
				const uint32_t at = best->Triangle;
				for (int e = 0; e < 3; ++e) {
					const uint32_t next = Across[size_t(at) * 3 + size_t(e)];
					if (next != UINT32_MAX && !skipped(next)) {
						Test(point, time, next, best, bestSquared);
						walked[walkedCount++] = next;
					}
				}
				if (best->Triangle == at) break;
			}
		}
		auto tested = [&](uint32_t triangle) {
			return std::find(walked.begin(), walked.begin() + long(walkedCount), triangle) !=
				   walked.begin() + long(walkedCount);
		};

		// Once there is a best, a node whose box as posed now lies further
		// than it, by more than a test's rounding could take off a distance,
		// holds nothing nearer. Its box over the whole step is tested first
		// all the same, so the nodes visited and their order are a part of
		// what that box alone would visit.
		const float rounding =
			1e-5f * (PosedReach + std::max({std::abs(point.X), std::abs(point.Y), std::abs(point.Z)})) +
			1e-7f;
		float clearSquared = INFINITY, clearFor = -1.0f;
		auto clear = [&](uint32_t node) {
			if (!best) return false;
			if (bestSquared != clearFor) {
				const float beyond = std::sqrt(bestSquared) + rounding;
				clearSquared = beyond * beyond;
				clearFor = bestSquared;
			}
			return BoxDistanceSquared(point, PosedLow[node], PosedHigh[node]) > clearSquared;
		};

		// Then the tree, nearer child first, pruning boxes past the best.
		uint32_t stack[64];
		int top = 0;
		stack[top++] = 0;
		while (top > 0) {
			const uint32_t at = stack[--top];
			const Node &node = Nodes[at];
			if (BoxDistanceSquared(point, node.Low, node.High) > bestSquared) continue;
			if (clear(at)) continue;
			if (node.Count > 0) {
				for (uint32_t k = node.First; k < node.First + node.Count; ++k)
					if (!skipped(Order[k]) && !(best && tested(Order[k])))
						Test(point, time, Order[k], best, bestSquared);
				continue;
			}
			const float dl = BoxDistanceSquared(point, Nodes[node.First].Low, Nodes[node.First].High);
			const float dr = BoxDistanceSquared(point, Nodes[node.Right].Low, Nodes[node.Right].High);
			if (top + 2 > 64) continue;
			if (dl <= dr) {
				stack[top++] = node.Right;
				stack[top++] = node.First;
			} else {
				stack[top++] = node.First;
				stack[top++] = node.Right;
			}
		}
		return best;
	}
}
