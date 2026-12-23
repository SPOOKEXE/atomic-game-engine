#pragma once

// A concave solid as a short list of convex hulls, for the moving collider that
// has to keep its holes.
//
// `ConvexHull` fills a bowl and `TriangleMesh` has no inside, so neither can be
// a concave prop that moves. A `CompoundHull` is a solid with both: every hull
// answers the support query the narrow phase already asks, and the gaps between
// hulls are the gaps in the mesh.
//
// @tier L5 · shared
// @since v0.27

#include <engine/collision/ConvexHull.hpp>
#include <engine/core/types/AABB.hpp>
#include <engine/core/types/Vector3.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::collision {

	// The most hulls one compound holds. It bounds what a pair of colliders can
	// cost, whatever mesh a file or a script supplied.
	inline constexpr size_t MAXIMUM_COMPOUND_HULLS = 32;

	// The most corners one hull of a compound holds. A support query scans them,
	// so this is the other half of that cost. A mesh that is already convex
	// becomes one hull and may use `MAXIMUM_HULL_POINTS`.
	inline constexpr size_t MAXIMUM_COMPOUND_HULL_POINTS = 32;

	// One box of the tree over a compound's hulls. A leaf holds exactly one hull.
	struct CompoundNode {
		// Encloses every hull below this node, in the compound's own space.
		core::AABB Bounds;
		// The hull index in a leaf. The left child in an internal node.
		uint32_t First = 0;
		// Zero in a leaf. The right child in an internal node.
		uint32_t Right = 0;

		// Whether `First` is a hull index.
		bool Leaf() const {
			return Right == 0;
		}
	};

	// What a uniform solid made of the hulls weighs, at a density of one.
	struct MassProperties {
		// Cubic metres. Overlapping hulls count twice.
		float Volume = 0.0f;
		// The centre of mass.
		core::Vector3 Centre;
		// The mean of the squared offsets from `Centre` along X, Y and Z, and of
		// the products XY, XZ and YZ. Multiplied by a mass these are the second
		// moments, from which a caller builds the inertia tensor.
		//@{
		core::Vector3 Squared;
		core::Vector3 Products;
		//@}
	};

	// Convex hulls in one shared local space, with a box tree over them.
	struct CompoundHull {
		// The hulls, in the order the tree's leaves hold them. An index is stable
		// for the life of the bake and the same in every bake of one mesh, so a
		// contact may be keyed on it.
		std::vector<ConvexHull> Hulls;

		// The tree, root first. Empty when there are no hulls.
		std::vector<CompoundNode> Nodes;

		// Encloses every hull. The same box as the root node, and the early reject.
		core::AABB Bounds;

		// The weight of the hulls.
		MassProperties Mass;

		// An upper bound on how far any point of a hull lies from the solid the
		// mesh encloses, in metres. It is how much of a hollow the hulls fill.
		// Zero in a compound that was assembled rather than decomposed.
		float Error = 0.0f;

		// Whether there is anything to collide with.
		bool Solid() const {
			return !Hulls.empty();
		}
	};

	// Splits a triangle mesh into convex hulls that follow its hollows.
	//
	// Approximate and concavity driven: the mesh is laid on a voxel grid, the
	// piece with the deepest hollow is cut where the cut leaves least empty space,
	// and pieces whose union is nearly convex are joined again. A hollow
	// shallower than about one and a half cells, which is a fortieth of the mesh's
	// longest side, is filled in.
	//
	// The same input gives the same bytes. No clock, hash or thread order is read,
	// and every count and loop is bounded, so a hostile mesh costs a bounded bake.
	//
	// A mesh with holes is handled as the surface it is: the inside is whatever
	// the outside cannot reach, and a sheet becomes thin hulls. Triangles with a
	// bad index or a coordinate that is not finite are dropped.
	//
	// @param vertices The corners.
	// @param indices  Triangle list, three indices per triangle.
	// @return The hulls, or nothing solid when no usable triangle was given.
	CompoundHull
	BuildCompoundHull(std::span<const core::Vector3> vertices, std::span<const uint32_t> indices);

	// Arranges hulls into a compound: orders them, builds the tree, and weighs
	// them. Hulls that are not solid are dropped, as are any past
	// `MAXIMUM_COMPOUND_HULLS`.
	//
	// @param hulls The hulls, in one space.
	// @return The compound.
	CompoundHull AssembleCompoundHull(std::vector<ConvexHull> hulls);

	// A copy of a compound with every point moved to `(point - centre) * stretch`,
	// weighed again. The hulls keep their numbers.
	//
	// @param compound The compound to copy.
	// @param centre   The point that lands on the origin.
	// @param stretch  What each axis is multiplied by. All above zero.
	// @since v0.28
	CompoundHull
	RefitCompound(const CompoundHull &compound, const core::Vector3 &centre, const core::Vector3 &stretch);

	// Every hull whose bound overlaps `box`, in ascending order.
	//
	// @param compound The compound, in the same space as `box`.
	// @param box      The query volume.
	// @param out      Where the hull indices go.
	// @return How many were written, at most `out.size()`.
	size_t OverlapHulls(const CompoundHull &compound, const core::AABB &box, std::span<uint32_t> out);

	// Weighs one convex hull at a density of one.
	//
	// @param hull The hull. One that is not solid weighs nothing.
	// @return Its volume, centre and second moments.
	MassProperties MassOfHull(const ConvexHull &hull);
}
