#pragma once

// The union-find cloth islands and cloth pieces share: path halving, and the
// lower root kept on a join, so a set's root is its lowest member whatever
// order the joins come in. Answers depend on which joins were made, never on
// their order or on workers.
//
//     std::vector<uint32_t> parent(n);
//     std::iota(parent.begin(), parent.end(), 0u);
//     detail::JoinLower(parent, a, b);
//     detail::Flatten(parent);   // each entry now its set's lowest member
//
// Its first copy was `physics/src/SolveOrder.cpp`'s.
//
// @tier L9 · shared

#include <algorithm>
#include <vector>

namespace engine::deform::detail {

	// The root of `i`, halving the path on the way. A step that would write
	// what is already there does not: most finds of a cloth's pieces are one
	// step to the root, and skipping those stores took a scratch copy of a
	// 128 x 128 sheet's find from 46 to 34 us.
	template <class Index> Index FindRoot(std::vector<Index> &parent, Index i) {
		while (parent[i] != i) {
			const Index grand = parent[parent[i]];
			if (grand != parent[i]) parent[i] = grand;
			i = grand;
		}
		return i;
	}

	// Joins the sets of `a` and `b` under the lower of their roots.
	template <class Index> void JoinLower(std::vector<Index> &parent, Index a, Index b) {
		a = FindRoot(parent, a);
		b = FindRoot(parent, b);
		if (a != b) parent[std::max(a, b)] = std::min(a, b);
	}

	// Points every entry straight at its root. One pass in index order is
	// enough: a parent is always lower than its child, so it is final by then.
	template <class Index> void Flatten(std::vector<Index> &parent) {
		for (size_t i = 0; i < parent.size(); ++i)
			parent[i] = parent[size_t(parent[i])];
	}
}
