// See `SelfGrid.hpp`.

#include "SelfGrid.hpp"

#include <algorithm>

namespace engine::deform::detail {

	void SelfGrid::Follow(const ParticleSystem &system) {
		const size_t n = system.Positions.size();
		const std::vector<Link> &links = system.Links;
		bool same = Ends.size() == links.size() && NeighbourStart.size() == n + 1;
		for (size_t l = 0; same && l < links.size(); ++l)
			same = Ends[l].A == links[l].A && Ends[l].B == links[l].B && Ends[l].Torn == links[l].Torn;
		if (same) return;
		Ends.clear();
		NeighbourStart.assign(n + 1, 0);
		for (const Link &link : links) {
			Ends.push_back({link.A, link.B, link.Torn});
			if (link.Torn) continue;
			++NeighbourStart[link.A + 1];
			++NeighbourStart[link.B + 1];
		}
		for (size_t i = 0; i < n; ++i)
			NeighbourStart[i + 1] += NeighbourStart[i];
		Neighbours.resize(NeighbourStart[n]);
		Fill.assign(NeighbourStart.begin(), NeighbourStart.end() - 1);
		for (const Link &link : links) {
			if (link.Torn) continue;
			Neighbours[Fill[link.A]++] = link.B;
			Neighbours[Fill[link.B]++] = link.A;
		}
	}

	bool SelfGrid::Linked(uint32_t a, uint32_t b) const {
		const auto first = Neighbours.begin() + NeighbourStart[a],
				   last = Neighbours.begin() + NeighbourStart[a + 1];
		return std::find(first, last, b) != last;
	}

	void SelfGrid::Sort(std::span<const Vector3> positions, float cell) {
		const uint32_t n = uint32_t(positions.size());
		Size = cell;
		Mask = std::bit_ceil(std::max(64u, n * 2)) - 1;
		Start.assign(size_t(Mask) + 2, 0);
		Own.resize(n);
		Buckets.resize(n);
		for (uint32_t i = 0; i < n; ++i) {
			Own[i] = CellOf(positions[i]);
			Buckets[i] = BucketOf(Own[i].X, Own[i].Y, Own[i].Z);
			++Start[Buckets[i] + 1];
		}
		for (uint32_t b = 0; b <= Mask; ++b)
			Start[b + 1] += Start[b];
		Items.resize(n);
		Slot.resize(n);
		Cells.resize(n);
		// Padded so the last few are read four at a time too.
		X.resize(n + 3), Y.resize(n + 3), Z.resize(n + 3);
		Fill.assign(Start.begin(), Start.end() - 1);
		for (uint32_t i = 0; i < n; ++i) {
			const uint32_t at = Fill[Buckets[i]]++;
			Items[at] = i;
			Slot[i] = at;
			Cells[at] = {Own[i].X, Own[i].Y};
			X[at] = positions[i].X, Y[at] = positions[i].Y, Z[at] = positions[i].Z;
		}
	}
}
