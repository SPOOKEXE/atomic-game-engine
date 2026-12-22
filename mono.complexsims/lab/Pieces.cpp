// See `Pieces.hpp`.

#include "Pieces.hpp"

#include <algorithm>
#include <chrono>

namespace complexsims {

	namespace {
		using deform::LinkKind;

		// The root of `i`, halving the path on the way (`ClothIslands.cpp`).
		uint32_t Root(std::vector<uint32_t> &parent, uint32_t i) {
			while (parent[i] != i) {
				parent[i] = parent[parent[i]];
				i = parent[i];
			}
			return i;
		}

		bool Ties(const deform::Link &link, PieceRule rule) {
			if (link.Torn) return false;
			if (link.Kind == LinkKind::Stretch || link.Kind == LinkKind::Seam) return true;
			return rule == PieceRule::Holds && link.Kind == LinkKind::Shear;
		}

		uint64_t Since(std::chrono::steady_clock::time_point began) {
			return uint64_t(
				std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - began)
					.count()
			);
		}
	}

	void FindPieces(const deform::ParticleSystem &system, PieceRule rule, std::vector<uint32_t> &labels) {
		const uint32_t count = uint32_t(system.Count());
		labels.resize(count);
		for (uint32_t i = 0; i < count; ++i)
			labels[i] = i;
		for (const deform::Link &link : system.Links) {
			if (!Ties(link, rule)) continue;
			const uint32_t a = Root(labels, link.A), b = Root(labels, link.B);
			// The lower root is kept, so a set's root is its lowest particle
			// whatever order the links come in.
			if (a < b)
				labels[b] = a;
			else if (b < a)
				labels[a] = b;
		}
		// Roots are lowest, so each particle's root is final once every lower
		// one has been resolved: one pass in index order.
		for (uint32_t i = 0; i < count; ++i)
			labels[i] = labels[labels[i]];
	}

	std::vector<Piece> ListPieces(const deform::ParticleSystem &system, std::span<const uint32_t> labels) {
		std::vector<Piece> pieces;
		std::vector<uint32_t> slot(labels.size(), 0);
		for (uint32_t i = 0; i < uint32_t(labels.size()); ++i)
			if (labels[i] == i) {
				slot[i] = uint32_t(pieces.size());
				pieces.push_back({i, 0, false});
			}
		for (uint32_t i = 0; i < uint32_t(labels.size()); ++i) {
			Piece &piece = pieces[slot[labels[i]]];
			++piece.Particles;
			if (i < system.InverseMasses.size() && system.InverseMasses[i] == 0.0f) piece.Held = true;
		}
		for (const deform::Anchor &anchor : system.Anchors)
			if (anchor.Strength > 0.0f && anchor.Particle < labels.size())
				pieces[slot[labels[anchor.Particle]]].Held = true;
		return pieces;
	}

	bool PieceWatch::Update(const Cloth &cloth) {
		const size_t torn = cloth.TornLinks();
		if (torn == SeenTorn) return false;
		SeenTorn = torn;
		const auto began = std::chrono::steady_clock::now();
		FindPieces(cloth.System(), Rule, Labels);
		Count = 0;
		for (uint32_t i = 0; i < uint32_t(Labels.size()); ++i)
			Count += Labels[i] == i;
		LastNanoseconds = Since(began);
		TotalNanoseconds += LastNanoseconds;
		++Finds;
		return true;
	}

	deform::ParticleSystem MakeRingSheet(uint32_t across) {
		deform::ParticleSystem system;
		deform::LatticeShape shape;
		shape.Columns = shape.Rows = across;
		const deform::Lattice grid = deform::BuildLattice(system, shape);
		const uint32_t low = grid.Columns / 4, high = 3 * grid.Columns / 4;
		auto inside = [&](uint32_t p) {
			const uint32_t c = (p - grid.First) % grid.Columns, r = (p - grid.First) / grid.Columns;
			return c >= low && c < high && r >= low && r < high;
		};
		for (deform::Link &link : system.Links)
			if (inside(link.A) != inside(link.B)) link.Torn = true;
		return system;
	}

	uint64_t PieceFindCost(uint32_t across, PieceRule rule, int repeats) {
		const deform::ParticleSystem system = MakeRingSheet(across);
		std::vector<uint32_t> labels;
		FindPieces(system, rule, labels);
		uint64_t best = UINT64_MAX;
		for (int k = 0; k < std::max(1, repeats); ++k) {
			const auto began = std::chrono::steady_clock::now();
			FindPieces(system, rule, labels);
			best = std::min(best, Since(began));
		}
		return best;
	}
}
