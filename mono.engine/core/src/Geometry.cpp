// See `engine/script/Geometry.hpp`.
//
// Tree layout, all little-endian 4-byte words:
//   header   magic 'TRT1', triangle count, node count
//   nodes    low xyz, high xyz (f32), first, count (u32); count 0 means an
//            inner node whose children are nodes `first` and `first + 1`
//   order    u32 triangle index per leaf slot
//   corners  9 f32 per triangle, in triangle order
// Nodes are built by median split on the widest centre axis.

#include <engine/core/Geometry.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace engine::core::geometry {

	using Vector3 = engine::core::Vector3;

	namespace {
		constexpr uint32_t MAGIC = 0x31545254u; // "TRT1"
		constexpr uint32_t HEADER = 12;
		constexpr uint32_t NODE = 32;
		constexpr uint32_t CORNERS = 36;
		constexpr uint32_t LEAF = 6;

		template <typename T> T Read(ConstBytes bytes, size_t at) {
			T value;
			std::memcpy(&value, bytes.data() + at, sizeof(T));
			return value;
		}

		template <typename T> void Write(std::vector<std::byte> &bytes, size_t at, T value) {
			std::memcpy(bytes.data() + at, &value, sizeof(T));
		}

		struct Layout {
			uint32_t Triangles = 0;
			uint32_t Nodes = 0;
			size_t OrderAt = 0;
			size_t CornersAt = 0;
			size_t Size = 0;
		};

		Layout LayoutOf(uint32_t triangles, uint32_t nodes) {
			Layout layout{triangles, nodes};
			layout.OrderAt = HEADER + size_t(nodes) * NODE;
			layout.CornersAt = layout.OrderAt + size_t(triangles) * 4;
			layout.Size = layout.CornersAt + size_t(triangles) * CORNERS;
			return layout;
		}

		Vector3 Corner(ConstBytes tree, const Layout &layout, uint32_t triangle, uint32_t corner) {
			const size_t at = layout.CornersAt + size_t(triangle) * CORNERS + corner * 12;
			return {Read<float>(tree, at), Read<float>(tree, at + 4), Read<float>(tree, at + 8)};
		}

		// Entry distance of the ray into node `node`'s box, or a negative value
		// when it misses or enters past `limit`.
		float
		EnterBox(ConstBytes tree, uint32_t node, const Vector3 &origin, const Vector3 &inverse, float limit) {
			const size_t at = HEADER + size_t(node) * NODE;
			float entry = 0.0f, exit = limit;
			const float o[3] = {origin.X, origin.Y, origin.Z};
			const float inv[3] = {inverse.X, inverse.Y, inverse.Z};
			for (int axis = 0; axis < 3; ++axis) {
				const float t0 = (Read<float>(tree, at + axis * 4) - o[axis]) * inv[axis];
				const float t1 = (Read<float>(tree, at + 12 + axis * 4) - o[axis]) * inv[axis];
				entry = std::max(entry, std::min(t0, t1));
				exit = std::min(exit, std::max(t0, t1));
			}
			return entry <= exit ? entry : -1.0f;
		}

		// Squared distance from `point` to node `node`'s box.
		float BoxDistanceSquared(ConstBytes tree, uint32_t node, const Vector3 &point) {
			const size_t at = HEADER + size_t(node) * NODE;
			const float p[3] = {point.X, point.Y, point.Z};
			float sum = 0.0f;
			for (int axis = 0; axis < 3; ++axis) {
				const float low = Read<float>(tree, at + axis * 4);
				const float high = Read<float>(tree, at + 12 + axis * 4);
				const float d = p[axis] < low ? low - p[axis] : (p[axis] > high ? p[axis] - high : 0.0f);
				sum += d * d;
			}
			return sum;
		}

		Vector3 Inverse(const Vector3 &d) {
			auto inv = [](float v) { return std::abs(v) < 1e-20f ? std::copysign(1e20f, v) : 1.0f / v; };
			return {inv(d.X), inv(d.Y), inv(d.Z)};
		}

		// Visits every leaf triangle whose box the ray reaches before `limit()`.
		template <typename Visit>
		void WalkRay(
			ConstBytes tree, const Vector3 &origin, const Vector3 &direction, float limit, Visit &&visit
		) {
			const Layout layout = LayoutOf(Read<uint32_t>(tree, 4), Read<uint32_t>(tree, 8));
			if (layout.Nodes == 0) return;
			const Vector3 inverse = Inverse(direction);
			std::vector<uint32_t> stack{0};
			while (!stack.empty()) {
				const uint32_t node = stack.back();
				stack.pop_back();
				if (EnterBox(tree, node, origin, inverse, visit.Limit(limit)) < 0.0f) continue;
				const size_t at = HEADER + size_t(node) * NODE;
				const uint32_t first = Read<uint32_t>(tree, at + 24), count = Read<uint32_t>(tree, at + 28);
				if (count == 0) {
					stack.push_back(first + 1);
					stack.push_back(first);
					continue;
				}
				for (uint32_t slot = first; slot < first + count; ++slot) {
					const uint32_t triangle = Read<uint32_t>(tree, layout.OrderAt + size_t(slot) * 4);
					visit(
						triangle,
						Corner(tree, layout, triangle, 0),
						Corner(tree, layout, triangle, 1),
						Corner(tree, layout, triangle, 2)
					);
				}
			}
		}
	}

	Barycentric ClosestBarycentric(const Vector3 &p, const Vector3 &a, const Vector3 &b, const Vector3 &c) {
		const Vector3 ab = b - a, ac = c - a, ap = p - a;
		const float d1 = ab.Dot(ap), d2 = ac.Dot(ap);
		if (d1 <= 0.0f && d2 <= 0.0f) return {1, 0, 0};
		const Vector3 bp = p - b;
		const float d3 = ab.Dot(bp), d4 = ac.Dot(bp);
		if (d3 >= 0.0f && d4 <= d3) return {0, 1, 0};
		const float vc = d1 * d4 - d3 * d2;
		if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) {
			const float v = d1 / (d1 - d3);
			return {1 - v, v, 0};
		}
		const Vector3 cp = p - c;
		const float d5 = ab.Dot(cp), d6 = ac.Dot(cp);
		if (d6 >= 0.0f && d5 <= d6) return {0, 0, 1};
		const float vb = d5 * d2 - d1 * d6;
		if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) {
			const float w = d2 / (d2 - d6);
			return {1 - w, 0, w};
		}
		const float va = d3 * d6 - d5 * d4;
		if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) {
			const float w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
			return {0, 1 - w, w};
		}
		const float sum = va + vb + vc;
		if (!(std::abs(sum) > 0.0f)) return {1, 0, 0};
		const float v = vb / sum, w = vc / sum;
		return {1 - v - w, v, w};
	}

	Vector3 Evaluate(const Vector3 &a, const Vector3 &b, const Vector3 &c, const Barycentric &w) {
		return a * w.A + b * w.B + c * w.C;
	}

	Vector3 Normal(const Vector3 &a, const Vector3 &b, const Vector3 &c) {
		const Vector3 n = (b - a).Cross(c - a);
		const float length = std::sqrt(n.MagnitudeSquared());
		return length > 0.0f ? n / length : Vector3{};
	}

	float Area(const Vector3 &a, const Vector3 &b, const Vector3 &c) {
		return 0.5f * std::sqrt((b - a).Cross(c - a).MagnitudeSquared());
	}

	std::optional<RayHit> Raycast(
		const Vector3 &origin,
		const Vector3 &direction,
		const Vector3 &a,
		const Vector3 &b,
		const Vector3 &c,
		float limit,
		bool twoSided
	) {
		const Vector3 e1 = b - a, e2 = c - a;
		const Vector3 p = direction.Cross(e2);
		const float det = e1.Dot(p);
		// det = -direction . ((b - a) x (c - a)), so it is positive for a ray
		// against the front face.
		if (twoSided ? std::abs(det) < 1e-12f : det < 1e-12f) return std::nullopt;
		const float inv = 1.0f / det;
		const Vector3 s = origin - a;
		const float u = s.Dot(p) * inv;
		if (u < 0.0f || u > 1.0f) return std::nullopt;
		const Vector3 q = s.Cross(e1);
		const float v = direction.Dot(q) * inv;
		if (v < 0.0f || u + v > 1.0f) return std::nullopt;
		const float t = e2.Dot(q) * inv;
		if (!(t > 0.0f) || t > limit) return std::nullopt;
		return RayHit{t, {1 - u - v, u, v}};
	}

	std::optional<std::vector<std::byte>>
	BuildTree(ConstBytes positions, ConstBytes triangles, uint32_t triangleCount) {
		if (triangles.size() / 12 < triangleCount) return std::nullopt;
		const size_t vertices = positions.size() / 12;
		std::vector<Vector3> corners(size_t(triangleCount) * 3);
		for (uint32_t t = 0; t < triangleCount; ++t) {
			for (uint32_t k = 0; k < 3; ++k) {
				const uint32_t index = Read<uint32_t>(triangles, size_t(t) * 12 + k * 4);
				if (index >= vertices) return std::nullopt;
				const size_t at = size_t(index) * 12;
				corners[t * 3 + k] = {
					Read<float>(positions, at), Read<float>(positions, at + 4), Read<float>(positions, at + 8)
				};
			}
		}

		struct Node {
			Vector3 Low, High;
			uint32_t First = 0, Count = 0;
		};
		std::vector<Node> nodes;
		std::vector<uint32_t> order(triangleCount);
		for (uint32_t t = 0; t < triangleCount; ++t)
			order[t] = t;
		auto centre = [&](uint32_t t, int axis) {
			const Vector3 sum = corners[t * 3] + corners[t * 3 + 1] + corners[t * 3 + 2];
			return axis == 0 ? sum.X : (axis == 1 ? sum.Y : sum.Z);
		};

		if (triangleCount > 0) {
			struct Task {
				uint32_t First, Last, Slot;
			};
			nodes.push_back({});
			std::vector<Task> stack{{0, triangleCount, 0}};
			while (!stack.empty()) {
				const Task task = stack.back();
				stack.pop_back();
				constexpr float INF = std::numeric_limits<float>::infinity();
				Vector3 low{INF, INF, INF}, high{-INF, -INF, -INF};
				for (uint32_t slot = task.First; slot < task.Last; ++slot) {
					for (uint32_t k = 0; k < 3; ++k) {
						const Vector3 &v = corners[order[slot] * 3 + k];
						low = {std::min(low.X, v.X), std::min(low.Y, v.Y), std::min(low.Z, v.Z)};
						high = {std::max(high.X, v.X), std::max(high.Y, v.Y), std::max(high.Z, v.Z)};
					}
				}
				nodes[task.Slot].Low = low;
				nodes[task.Slot].High = high;
				if (task.Last - task.First <= LEAF) {
					nodes[task.Slot].First = task.First;
					nodes[task.Slot].Count = task.Last - task.First;
					continue;
				}
				const Vector3 size = high - low;
				const int axis = size.X >= size.Y && size.X >= size.Z ? 0 : (size.Y >= size.Z ? 1 : 2);
				const uint32_t middle = task.First + (task.Last - task.First) / 2;
				std::nth_element(
					order.begin() + task.First,
					order.begin() + middle,
					order.begin() + task.Last,
					[&](uint32_t p, uint32_t q) { return centre(p, axis) < centre(q, axis); }
				);
				const uint32_t left = uint32_t(nodes.size());
				nodes.push_back({});
				nodes.push_back({});
				nodes[task.Slot].First = left;
				nodes[task.Slot].Count = 0;
				stack.push_back({task.First, middle, left});
				stack.push_back({middle, task.Last, left + 1});
			}
		}

		const Layout layout = LayoutOf(triangleCount, uint32_t(nodes.size()));
		std::vector<std::byte> tree(layout.Size);
		Write(tree, 0, MAGIC);
		Write(tree, 4, triangleCount);
		Write(tree, 8, layout.Nodes);
		for (size_t i = 0; i < nodes.size(); ++i) {
			const size_t at = HEADER + i * NODE;
			const float box[6] = {
				nodes[i].Low.X,
				nodes[i].Low.Y,
				nodes[i].Low.Z,
				nodes[i].High.X,
				nodes[i].High.Y,
				nodes[i].High.Z
			};
			for (int k = 0; k < 6; ++k)
				Write(tree, at + k * 4, box[k]);
			Write(tree, at + 24, nodes[i].First);
			Write(tree, at + 28, nodes[i].Count);
		}
		for (uint32_t slot = 0; slot < triangleCount; ++slot)
			Write(tree, layout.OrderAt + size_t(slot) * 4, order[slot]);
		for (size_t i = 0; i < corners.size(); ++i) {
			const size_t at = layout.CornersAt + i * 12;
			Write(tree, at, corners[i].X);
			Write(tree, at + 4, corners[i].Y);
			Write(tree, at + 8, corners[i].Z);
		}
		return tree;
	}

	bool IsTree(ConstBytes tree) {
		if (tree.size() < HEADER || Read<uint32_t>(tree, 0) != MAGIC) return false;
		const uint32_t triangles = Read<uint32_t>(tree, 4), nodes = Read<uint32_t>(tree, 8);
		if (nodes > (tree.size() / NODE)) return false;
		if (LayoutOf(triangles, nodes).Size != tree.size()) return false;
		// Every node must point inside the tree; a script can edit the bytes.
		for (uint32_t node = 0; node < nodes; ++node) {
			const size_t at = HEADER + size_t(node) * NODE;
			const uint32_t first = Read<uint32_t>(tree, at + 24), count = Read<uint32_t>(tree, at + 28);
			if (count == 0 ? (first <= node || uint64_t(first) + 1 >= nodes)
						   : uint64_t(first) + count > triangles)
				return false;
		}
		const size_t orderAt = HEADER + size_t(nodes) * NODE;
		for (uint32_t slot = 0; slot < triangles; ++slot)
			if (Read<uint32_t>(tree, orderAt + size_t(slot) * 4) >= triangles) return false;
		return true;
	}

	uint32_t TreeTriangleCount(ConstBytes tree) {
		return Read<uint32_t>(tree, 4);
	}

	std::optional<TreeHit>
	CastTree(ConstBytes tree, const Vector3 &origin, const Vector3 &direction, float limit, bool twoSided) {
		struct Nearest {
			std::optional<TreeHit> Best;
			float Bound;
			const Vector3 &Origin, &Direction;
			bool TwoSided;
			float Limit(float) const {
				return Bound;
			}
			void operator()(uint32_t t, const Vector3 &a, const Vector3 &b, const Vector3 &c) {
				const auto hit = Raycast(Origin, Direction, a, b, c, Bound, TwoSided);
				if (!hit) return;
				Bound = hit->Distance;
				Best = TreeHit{t, hit->Distance, hit->Weights, Evaluate(a, b, c, hit->Weights)};
			}
		} visit{std::nullopt, limit, origin, direction, twoSided};
		WalkRay(tree, origin, direction, limit, visit);
		return visit.Best;
	}

	std::vector<TreeHit> CastTreeAll(
		ConstBytes tree, const Vector3 &origin, const Vector3 &direction, float limit, bool twoSided
	) {
		struct All {
			std::vector<TreeHit> Hits;
			const Vector3 &Origin, &Direction;
			bool TwoSided;
			float Bound;
			float Limit(float) const {
				return Bound;
			}
			void operator()(uint32_t t, const Vector3 &a, const Vector3 &b, const Vector3 &c) {
				const auto hit = Raycast(Origin, Direction, a, b, c, Bound, TwoSided);
				if (hit) Hits.push_back({t, hit->Distance, hit->Weights, Evaluate(a, b, c, hit->Weights)});
			}
		} visit{{}, origin, direction, twoSided, limit};
		WalkRay(tree, origin, direction, limit, visit);
		std::sort(visit.Hits.begin(), visit.Hits.end(), [](const TreeHit &p, const TreeHit &q) {
			return p.Distance != q.Distance ? p.Distance < q.Distance : p.Triangle < q.Triangle;
		});
		return std::move(visit.Hits);
	}

	std::optional<TreeHit> NearestInTree(ConstBytes tree, const Vector3 &point, float limit) {
		const Layout layout = LayoutOf(Read<uint32_t>(tree, 4), Read<uint32_t>(tree, 8));
		if (layout.Nodes == 0) return std::nullopt;
		float bound = limit * limit;
		std::optional<TreeHit> best;
		std::vector<uint32_t> stack{0};
		while (!stack.empty()) {
			const uint32_t node = stack.back();
			stack.pop_back();
			if (BoxDistanceSquared(tree, node, point) > bound) continue;
			const size_t at = HEADER + size_t(node) * NODE;
			const uint32_t first = Read<uint32_t>(tree, at + 24), count = Read<uint32_t>(tree, at + 28);
			if (count == 0) {
				// Nearer child last, so it is searched first and tightens the bound.
				const float left = BoxDistanceSquared(tree, first, point);
				const float right = BoxDistanceSquared(tree, first + 1, point);
				stack.push_back(left <= right ? first + 1 : first);
				stack.push_back(left <= right ? first : first + 1);
				continue;
			}
			for (uint32_t slot = first; slot < first + count; ++slot) {
				const uint32_t t = Read<uint32_t>(tree, layout.OrderAt + size_t(slot) * 4);
				const Vector3 a = Corner(tree, layout, t, 0), b = Corner(tree, layout, t, 1),
							  c = Corner(tree, layout, t, 2);
				const Barycentric w = ClosestBarycentric(point, a, b, c);
				const Vector3 q = Evaluate(a, b, c, w);
				const float d = (q - point).MagnitudeSquared();
				if (d <= bound && (!best || d < best->Distance * best->Distance)) {
					bound = d;
					best = TreeHit{t, std::sqrt(d), w, q};
				}
			}
		}
		return best;
	}
}
