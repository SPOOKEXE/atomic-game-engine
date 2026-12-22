#pragma once

// A posed mesh's surface for cloth and tissue to press against: posed once a
// step, the step before kept, and asked part way between the two, so every
// substep meets the surface where it is then and its motion is known.
//
//     BodySurface body;
//     body.Update(store, part);                      // once a step
//     auto hit = body.Nearest(point, 0.5f, hint);    // per particle, per substep
//
// Triangles are welded by position, so a seam in the mesh's UVs is one
// surface; inside and outside come from angle-weighted pseudo-normals
// (Baerentzen and Aanaes 2005), which tell a point inside a closed mesh from
// one outside however deep. A tree of boxes over where each triangle was and
// is is refitted each step, not rebuilt, and a query starts from the triangle
// a particle was nearest last time, walking to better neighbours before
// searching the tree, so most queries test a handful of triangles.
//
// Each triangle carries a region (a label from a mesh attribute, or the bone
// that moves it most), and a query can ask for the nearest point outside a
// region: where skinning folds a body into itself, a point between the thigh
// and the belly finds both sides and can be put between them.
//
// Deterministic: no hashing into results, no threads. A surface is asked
// from one thread at a time: it keeps the corners posed at the last time it
// was asked, which every query at that time shares.
//
// @tier L9 · shared

#include <engine/core/math/Triangles.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::deform {

	using core::Vector3;

	// One mesh posed at the start and end of a step, asked for its nearest
	// surface point at any time between them.
	class BodySurface {
	  public:
		// The nearest surface point to a query, at the time asked.
		struct Hit {
			Vector3 Point;
			// Outward: the pseudo-normal of the nearest feature (face, edge or
			// corner), so it points out of a closed surface even from inside.
			Vector3 Normal;
			// Signed distance along `Normal`: below 0 inside.
			float Distance = 0.0f;
			uint32_t Triangle = 0;
			uint16_t Region = 0;
			// How far that surface point moves over the whole step.
			Vector3 Motion;
			// The triangle's welded corners and the point's weights on them.
			// Corners are numbered in the order vertices were first given, so a
			// surface built from distinct points numbers its corners as those
			// points.
			uint32_t Corners[3] = {};
			Vector3 Weights;
			// The nearest feature is on an open edge of the surface (a hem):
			// the point is beside the surface, not under it.
			bool Boundary = false;
		};

		// Where labels come from: an attribute channel's fourth component
		// (0 to 3) or, with -1, the joint with the largest skin weight.
		void SetRegionSource(int channel) {
			RegionChannel = channel;
		}

		// Poses `mesh` now, keeping the last pose as the step's start. Rebuilds
		// the welding and tree when the mesh's topology changes; the first pose
		// after a rebuild is both start and end. False when the mesh is gone.
		bool Update(const ecs::Store &store, ecs::Entity mesh);

		// Takes posed vertices directly (in the mesh's vertex order), for
		// tests and callers that pose a mesh themselves; `indices` three per
		// triangle and `labels` one per vertex or empty.
		void Update(
			const std::vector<Vector3> &posed,
			const std::vector<uint32_t> &indices,
			const std::vector<uint16_t> &labels
		);

		// Moves the whole surface by `offset`, its last pose too, so it does
		// not count as motion.
		void Translate(const Vector3 &offset);

		// The nearest point to `point` on the surface `t` of the way through
		// the step (0 its start, 1 its end). `hint` is a triangle to start
		// from (UINT32_MAX for none); `skipRegion` leaves out one region's
		// triangles; `limit` bounds the distance searched.
		std::optional<Hit> Nearest(
			const Vector3 &point,
			float t,
			uint32_t hint = UINT32_MAX,
			int skipRegion = -1,
			float limit = INFINITY
		) const;

		// Whether `point` could be within `margin` of the surface at any time
		// in the step: a cheap test against the whole tree's box.
		bool Near(const Vector3 &point, float margin) const;

		// How far any of the surface has moved by `t` of the way through this
		// step since `Pose` last changed: what was d from it is at least d less
		// the difference now.
		double Travelled(float t) const {
			return Travel + double(Furthest) * double(std::clamp(t, 0.0f, 1.0f));
		}

		// A number no other surface has, new whenever this one is built again
		// or moved without motion.
		uint64_t Pose() const {
			return PoseNumber;
		}

		// Whether it has no open edge and is all one region, so a point outside
		// it stays outside until the surface reaches it.
		bool Closed() const {
			return Whole;
		}

		size_t TriangleCount() const {
			return Triangles.size() / 3;
		}

		// How many distinct regions the triangles carry.
		size_t RegionCount() const {
			return Regions;
		}

		bool Empty() const {
			return Triangles.empty();
		}

	  private:
		struct Node {
			Vector3 Low, High;
			// A leaf's first triangle in `Order` and its count, or for an inner
			// node its left child (the right is `First + 1` past the left's
			// subtree, stored in `Right`).
			uint32_t First = 0;
			uint32_t Count = 0;
			uint32_t Right = 0;
		};

		void Rebuild(const std::vector<Vector3> &posed, const std::vector<uint16_t> &labels);
		void Refit();
		uint32_t BuildNode(uint32_t first, uint32_t count, const std::vector<Vector3> &centres);
		void Normals(const std::vector<Vector3> &positions, std::vector<Vector3> &vertexNormals) const;
		// Poses the corners and the tree's boxes at `t`, unless they are posed
		// there.
		void PoseAt(float t) const;
		// The nearest triangle found so far.
		struct Found {
			bool Any = false;
			uint32_t Triangle = 0;
			core::math::triangles::Nearest Nearest;
			Vector3 Point;
			float Squared = INFINITY;
		};
		// Tests one triangle (posed in `Posed`), keeping it when nearer.
		void Test(const Vector3 &point, uint32_t triangle, Found &best) const;
		// What a query answers for the triangle it found.
		Hit HitOf(const Vector3 &point, float t, const Found &best) const;

		// Only ever compared for being the same.
		static uint64_t NextPose();

		int RegionChannel = -1;
		// The mesh's index list and vertex count the welding was built for.
		std::vector<uint32_t> SourceIndices;
		size_t SourceVertices = 0;
		uint64_t SourceTopology = 0;
		// Mesh vertex to welded vertex.
		std::vector<uint32_t> Weld;
		// Welded triangles, three welded vertices each.
		std::vector<uint32_t> Triangles;
		// Per triangle, the triangle across each edge (ab, bc, ca), or
		// UINT32_MAX at an open edge.
		std::vector<uint32_t> Across;
		// Per welded vertex, whether it is on an open edge.
		std::vector<uint8_t> Open;
		std::vector<uint16_t> TriangleRegions;
		size_t Regions = 1;
		std::vector<Vector3> Was, Now;
		std::vector<Vector3> WasNormals, NowNormals;
		// The welded corners `PosedTime` of the way through the step (NaN for
		// none yet), shared by the queries at that time: with the furthest
		// any is from the origin on an axis, and each tree node's box
		// around them.
		mutable std::vector<Vector3> Posed;
		mutable float PosedTime = NAN;
		mutable float PosedReach = 0.0f;
		mutable std::vector<Vector3> PosedLow, PosedHigh;
		std::vector<Node> Nodes;
		std::vector<uint32_t> Order;
		bool Fresh = true;
		bool Whole = false;
		uint64_t PoseNumber = 0;
		// See `Travelled`: what earlier steps moved, and the furthest any corner
		// goes this one.
		double Travel = 0.0;
		float Furthest = 0.0f;
	};
}
