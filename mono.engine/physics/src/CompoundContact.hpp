#pragma once

// Pairs in which one collider is a set of convex hulls. Private to this module.
//
// A compound answers no support query of its own: the furthest point of a bowl
// in a direction says nothing about its hollow. So every question about one is
// asked of the hulls near the other shape, and the answers are joined here.
// `ContactBetween`, `SeparatedBetween`, `ClosestPoints`, `PenetrationBetween`
// and the sweeps send their compound pairs to this file, which hands each hull
// back to them as an ordinary `ShapeKind::Hull`.

#include "ContactPairs.hpp"
#include "ConvexQuery.hpp"
#include "ShapeSupport.hpp"

#include <engine/collision/CompoundHull.hpp>
#include <engine/core/types/AABB.hpp>
#include <engine/core/types/Vector3.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>

namespace engine::physics {

	// The most manifolds one pair of colliders gets. Two rings linked through
	// each other need a few directions at once; past this the shallowest go.
	inline constexpr size_t MAXIMUM_PAIR_MANIFOLDS = 4;

	// Every direction one pair of colliders pushes in, deepest first.
	struct PairContacts {
		std::array<ContactSolution, MAXIMUM_PAIR_MANIFOLDS> Solutions;
		size_t Count = 0;
	};

	// Whether either side is a compound.
	inline bool NamesCompound(const ShapeInstance &first, const ShapeInstance &second) {
		return first.Compound != nullptr || second.Compound != nullptr;
	}

	// How many convex pieces a shape has: the hull count of a compound, one for
	// anything else, a triangle mesh included.
	inline uint32_t PieceCount(const ShapeInstance &shape) {
		return shape.Compound == nullptr ? 1u : static_cast<uint32_t>(shape.Compound->Hulls.size());
	}

	// One piece of a shape, placed. The shape itself when it is not a compound.
	ShapeInstance PieceOf(const ShapeInstance &shape, uint32_t piece);

	// The world box of one piece.
	core::AABB PieceReach(const ShapeInstance &shape, uint32_t piece);

	// The pieces of `shape` whose boxes meet a world box, ascending.
	//
	// @param out Where the piece indices go. `MAXIMUM_COMPOUND_HULLS` is enough.
	// @return How many were written.
	size_t PiecesNear(const ShapeInstance &shape, const core::AABB &world, std::span<uint32_t> out);

	// What one pass over a pair that names a compound costs, in the units of
	// `PhysicsShapeWork`: the trees of both, and one kernel for every hull or
	// triangle that the other shape's box comes within `reach` of.
	uint64_t CompoundPairWork(const ShapeInstance &first, const ShapeInstance &second, float reach);

	// Which pieces of one shape a piece of another can reach.
	//
	// Each piece is boxed along its own shape's axes and pairs are tried along
	// both sets, which rejects far more of a turned ring or bowl than world boxes
	// do. A shape that is not a compound is one piece in its world box.
	class PieceBoxes {
	public:
		PieceBoxes(const ShapeInstance &first, const ShapeInstance &second);

		// The pieces of `second` that piece `piece` of `first` may come within
		// `margin` of while it moves by `travel`, ascending.
		//
		// @param out Where the piece indices go. `MAXIMUM_COMPOUND_HULLS` is enough.
		// @return How many were written.
		size_t Near(
			uint32_t piece, const core::Vector3 &travel, float margin, std::span<uint32_t> out
		) const;

	private:
		struct Side {
			std::array<core::Vector3, 3> Axes;
			// One box a piece, then the box of the whole shape at `Count`.
			std::array<core::Vector3, collision::MAXIMUM_COMPOUND_HULLS + 1> Centres;
			std::array<core::Vector3, collision::MAXIMUM_COMPOUND_HULLS + 1> Halves;
			uint32_t Count = 0;
		};
		static void Fill(const ShapeInstance &shape, Side &side);

		Side First;
		Side Second;
		// `Turn[i][j]` is how much of axis `j` of the second lies along axis `i`
		// of the first, without sign.
		float Turn[3][3] = {};
	};

	// The contacts of a pair that names a compound.
	//
	// Every hull pair whose boxes meet is solved as convex shapes. Contacts on a
	// face that is buried inside a neighbouring hull are dropped, since the
	// solid has no surface there. What is left is grouped by normal, each group
	// is cut to the points that hold it, and the deepest groups are kept.
	//
	// The hull indices are in the top byte of each feature key, so the same
	// contact on the same hulls has the same key next tick.
	//
	// @param first  The shape the normals point away from.
	// @param second The shape they point toward. One of the two is a compound.
	// @return The contacts; `Count` is zero when the two do not touch.
	PairContacts CompoundContacts(const ShapeInstance &first, const ShapeInstance &second);

	// `ClosestPoints` for a pair that names a compound: the nearest hulls.
	//
	// @param within Hulls further apart than this are not looked at. A pair with
	//               none nearer answers the greatest float as its distance.
	ConvexSeparation CompoundClosestPoints(
		const ShapeInstance &first,
		const ShapeInstance &second,
		float within = std::numeric_limits<float>::max()
	);

	// `PenetrationBetween` for a pair that names a compound: the deepest hulls.
	ConvexPenetration CompoundPenetration(const ShapeInstance &first, const ShapeInstance &second);
}
