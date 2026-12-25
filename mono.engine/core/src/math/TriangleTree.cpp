// See `engine/core/math/TriangleTree.hpp`.
//
// Tree layout, all little-endian 4-byte words:
//   header   magic 'TRT1', triangle count, node count
//   nodes    low xyz, high xyz (f32), first, count (u32); count 0 means an
//            inner node whose children are nodes `first` and `first + 1`
//   order    u32 triangle index per leaf slot
//   corners  9 f32 per triangle, in triangle order
// Nodes are built by median split on the widest centre axis.

#include <engine/core/math/Boxes.hpp>
#include <engine/core/math/Raycast.hpp>
#include <engine/core/math/TriangleTree.hpp>
#include <engine/core/math/Triangles.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace engine::core::math::tree {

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

		AABB BoundsAt(ConstBytes tree, uint32_t node) {
			return Read<AABB>(tree, HEADER + size_t(node) * NODE);
		}

		Triangle TriangleAt(ConstBytes tree, const Layout &layout, uint32_t triangle) {
			return Read<Triangle>(tree, layout.CornersAt + size_t(triangle) * CORNERS);
		}

		// Visits every leaf triangle whose box the ray reaches within `visit.Bound`,
		// which the visit may shorten.
		template <typename Visit> void WalkRay(ConstBytes tree, const Ray &ray, Visit &&visit) {
			const Layout layout = LayoutOf(Read<uint32_t>(tree, 4), Read<uint32_t>(tree, 8));
			if (layout.Nodes == 0) return;
			const raycast::Reciprocal reciprocal(ray.Direction);
			std::vector<uint32_t> stack{0};
			while (!stack.empty()) {
				const uint32_t node = stack.back();
				stack.pop_back();
				if (!raycast::BoxWindow(ray, reciprocal, BoundsAt(tree, node), visit.Bound).Touched) continue;
				const size_t at = HEADER + size_t(node) * NODE;
				const uint32_t first = Read<uint32_t>(tree, at + 24), count = Read<uint32_t>(tree, at + 28);
				if (count == 0) {
					stack.push_back(first + 1);
					stack.push_back(first);
					continue;
				}
				for (uint32_t slot = first; slot < first + count; ++slot) {
					const uint32_t triangle = Read<uint32_t>(tree, layout.OrderAt + size_t(slot) * 4);
					visit(triangle, TriangleAt(tree, layout, triangle));
				}
			}
		}
	}

	namespace {
		// The tree over `corners`, three per triangle in triangle order.
		std::vector<std::byte> BuildFrom(std::vector<Vector3> corners) {
			const uint32_t triangleCount = uint32_t(corners.size() / 3);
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
	}

	std::optional<std::vector<std::byte>> Build(const MeshView &mesh) {
		if (Validate(mesh) != MeshFault::None) return std::nullopt;
		std::vector<Vector3> corners(mesh.IndexCount);
		for (uint32_t i = 0; i < mesh.IndexCount; ++i)
			corners[i] = mesh.Position(mesh.Index(i));
		return BuildFrom(std::move(corners));
	}

	std::optional<std::vector<std::byte>>
	Build(ConstBytes positions, ConstBytes triangles, uint32_t triangleCount) {
		if (triangles.size() / 12 < triangleCount || triangleCount > UINT32_MAX / 3) return std::nullopt;
		MeshView mesh;
		mesh.Positions = positions;
		mesh.VertexCount = uint32_t(std::min<size_t>(positions.size() / 12, UINT32_MAX));
		mesh.Indices = triangles;
		mesh.IndexCount = triangleCount * 3;
		return Build(mesh);
	}

	bool IsTree(ConstBytes tree) {
		if (tree.size() < HEADER || Read<uint32_t>(tree, 0) != MAGIC) return false;
		const uint32_t triangles = Read<uint32_t>(tree, 4), nodes = Read<uint32_t>(tree, 8);
		if (nodes > (tree.size() / NODE)) return false;
		if (LayoutOf(triangles, nodes).Size != tree.size()) return false;
		// A script can edit the bytes. Every node must point inside the tree, no
		// node may have two parents and the leaves may not name a slot twice, or
		// a walk of a small buffer could take for ever.
		std::vector<bool> owned(nodes);
		uint64_t slots = 0;
		for (uint32_t node = 0; node < nodes; ++node) {
			const size_t at = HEADER + size_t(node) * NODE;
			const uint32_t first = Read<uint32_t>(tree, at + 24), count = Read<uint32_t>(tree, at + 28);
			if (count == 0 ? (first <= node || uint64_t(first) + 1 >= nodes)
						   : uint64_t(first) + count > triangles)
				return false;
			if ((slots += count) > triangles) return false;
			if (count != 0) continue;
			if (owned[first] || owned[first + 1]) return false;
			owned[first] = owned[first + 1] = true;
		}
		const size_t orderAt = HEADER + size_t(nodes) * NODE;
		for (uint32_t slot = 0; slot < triangles; ++slot)
			if (Read<uint32_t>(tree, orderAt + size_t(slot) * 4) >= triangles) return false;
		return true;
	}

	uint32_t TriangleCount(ConstBytes tree) {
		return Read<uint32_t>(tree, 4);
	}

	namespace {
		// What a cast does with each triangle it is shown.
		struct NearestHit {
			const core::Ray Ray;
			float Bound;
			bool TwoSided;
			std::optional<Hit> Best;
			void operator()(uint32_t t, const Triangle &triangle) {
				const auto hit = raycast::Triangle(Ray, triangle, Bound, TwoSided);
				if (!hit) return;
				Bound = hit->Distance;
				Best = Hit{t, hit->Distance, hit->Weights, triangles::Evaluate(triangle, hit->Weights)};
			}
		};

		struct EveryHit {
			const core::Ray Ray;
			float Bound;
			bool TwoSided;
			std::vector<Hit> Hits;
			void operator()(uint32_t t, const Triangle &triangle) {
				const auto hit = raycast::Triangle(Ray, triangle, Bound, TwoSided);
				if (hit)
					Hits.push_back(
						{t, hit->Distance, hit->Weights, triangles::Evaluate(triangle, hit->Weights)}
					);
			}
			std::vector<Hit> Sorted() {
				std::sort(Hits.begin(), Hits.end(), [](const Hit &p, const Hit &q) {
					return p.Distance != q.Distance ? p.Distance < q.Distance : p.Triangle < q.Triangle;
				});
				return std::move(Hits);
			}
		};

		// The closest point so far, within `Bound` squared.
		struct NearestPoint {
			const Vector3 Point;
			float Bound;
			std::optional<Hit> Best;
			void operator()(uint32_t t, const Triangle &triangle) {
				const Barycentric w = triangles::Closest(Point, triangle).Weights;
				const Vector3 q = triangles::Evaluate(triangle, w);
				const float d = (q - Point).MagnitudeSquared();
				if (d <= Bound && (!Best || d < Best->Distance * Best->Distance)) {
					Bound = d;
					Best = Hit{t, std::sqrt(d), w, q};
				}
			}
		};

		template <class Visit> void EveryTriangle(const MeshView &mesh, Visit &visit) {
			for (uint32_t t = 0; t < mesh.TriangleCount(); ++t)
				visit(
					t,
					{mesh.Position(mesh.Index(t * 3)),
					 mesh.Position(mesh.Index(t * 3 + 1)),
					 mesh.Position(mesh.Index(t * 3 + 2))}
				);
		}
	}

	std::optional<Hit>
	Cast(ConstBytes tree, const Vector3 &origin, const Vector3 &direction, float limit, bool twoSided) {
		NearestHit visit{{origin, direction}, limit, twoSided, std::nullopt};
		WalkRay(tree, visit.Ray, visit);
		return visit.Best;
	}

	std::optional<Hit>
	Cast(const MeshView &mesh, const Vector3 &origin, const Vector3 &direction, float limit, bool twoSided) {
		NearestHit visit{{origin, direction}, limit, twoSided, std::nullopt};
		EveryTriangle(mesh, visit);
		return visit.Best;
	}

	std::vector<Hit>
	CastAll(ConstBytes tree, const Vector3 &origin, const Vector3 &direction, float limit, bool twoSided) {
		EveryHit visit{{origin, direction}, limit, twoSided, {}};
		WalkRay(tree, visit.Ray, visit);
		return visit.Sorted();
	}

	std::vector<Hit> CastAll(
		const MeshView &mesh, const Vector3 &origin, const Vector3 &direction, float limit, bool twoSided
	) {
		EveryHit visit{{origin, direction}, limit, twoSided, {}};
		EveryTriangle(mesh, visit);
		return visit.Sorted();
	}

	std::optional<Hit> Closest(const MeshView &mesh, const Vector3 &point, float limit) {
		NearestPoint visit{point, limit * limit, std::nullopt};
		EveryTriangle(mesh, visit);
		return visit.Best;
	}

	std::optional<Hit> Closest(ConstBytes tree, const Vector3 &point, float limit) {
		const Layout layout = LayoutOf(Read<uint32_t>(tree, 4), Read<uint32_t>(tree, 8));
		if (layout.Nodes == 0) return std::nullopt;
		NearestPoint visit{point, limit * limit, std::nullopt};
		std::vector<uint32_t> stack{0};
		while (!stack.empty()) {
			const uint32_t node = stack.back();
			stack.pop_back();
			if (boxes::DistanceSquared(point, BoundsAt(tree, node)) > visit.Bound) continue;
			const size_t at = HEADER + size_t(node) * NODE;
			const uint32_t first = Read<uint32_t>(tree, at + 24), count = Read<uint32_t>(tree, at + 28);
			if (count == 0) {
				// Nearer child last, so it is searched first and tightens the bound.
				const float left = boxes::DistanceSquared(point, BoundsAt(tree, first));
				const float right = boxes::DistanceSquared(point, BoundsAt(tree, first + 1));
				stack.push_back(left <= right ? first + 1 : first);
				stack.push_back(left <= right ? first : first + 1);
				continue;
			}
			for (uint32_t slot = first; slot < first + count; ++slot) {
				const uint32_t t = Read<uint32_t>(tree, layout.OrderAt + size_t(slot) * 4);
				visit(t, TriangleAt(tree, layout, t));
			}
		}
		return visit.Best;
	}
}
