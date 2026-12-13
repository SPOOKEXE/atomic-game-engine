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

#include <array>
#include <cstddef>
#include <cstdint>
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
	ConvexSeparation CompoundClosestPoints(const ShapeInstance &first, const ShapeInstance &second);

	// `PenetrationBetween` for a pair that names a compound: the deepest hulls.
	ConvexPenetration CompoundPenetration(const ShapeInstance &first, const ShapeInstance &second);
}
