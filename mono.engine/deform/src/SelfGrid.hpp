#pragma once

// Finds which particles of a system press on each other: a hashed grid over
// where they are as a pass begins, read a column of three cells at a time with
// its particles' places side by side, so most candidates are ruled out four
// together.
//
// @tier L9 · shared

#include "Four.hpp"

#include <engine/core/types/Vector3.hpp>
#include <engine/deform/ParticleSystem.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

namespace engine::deform::detail {

	class SelfGrid {
	  public:
		// Notes the system's whole links: particles a whole link joins never
		// press on each other, and a torn link joins nothing (cloth-pieces.md
		// PS6), so a flap meets the rim it tore from. Read again when a link
		// tears or is mended.
		void Follow(const ParticleSystem &system);
		bool Linked(uint32_t a, uint32_t b) const;

		// Sorts the particles into cells `cell` wide.
		void Sort(std::span<const Vector3> positions, float cell);

		// Calls `meet(j)` for each later particle `j` whose distance squared
		// from `i` is at most `most`, out of the cell of `i` and the 26 round
		// it: by cell (x, then y, then z), then by index. A meeting that moves
		// either returns true, having told `Moved` of both, and those after it
		// are measured from where it left them.
		template <typename Meet>
		void Each(uint32_t i, const std::vector<Vector3> &positions, float most, Meet &&meet) {
			const Cell own = CellOf(positions[i]);
			const Four furthest = Four::Of(most);
			for (int column = 0; column < 9; ++column) {
				const int32_t x = own.X + column / 3 - 1, y = own.Y + column % 3 - 1;
				const uint32_t low = BucketOf(x, y, own.Z - 1);
				// The table's end runs on into its start.
				const uint32_t first = std::min(3u, Mask + 1 - low);
				Run(i, x, y, Start[low], Start[low + first], positions, furthest, meet);
				if (first < 3) Run(i, x, y, Start[0], Start[3 - first], positions, furthest, meet);
			}
		}

		void Moved(uint32_t i, const Vector3 &to) {
			const uint32_t at = Slot[i];
			X[at] = to.X, Y[at] = to.Y, Z[at] = to.Z;
		}

		// How many places have been measured.
		uint64_t Tried = 0;

	  private:
		struct Cell {
			int32_t X = 0, Y = 0, Z = 0;
		};
		Cell CellOf(const Vector3 &p) const {
			// A place past what a cell's number holds, or NaN, goes in the
			// first. Rounded down by hand: `std::floor` is a call on targets
			// without an instruction for it.
			auto of = [&](float v) {
				const float at = v / Size;
				if (!(std::abs(at) < 1e9f)) return 0;
				const int32_t toward = int32_t(at);
				return toward - (float(toward) > at ? 1 : 0);
			};
			return {of(p.X), of(p.Y), of(p.Z)};
		}
		// Cells one above another are neighbours in the table.
		uint32_t BucketOf(int32_t x, int32_t y, int32_t z) const {
			return ((uint32_t(x) * 73856093u ^ uint32_t(y) * 19349663u) + uint32_t(z)) & Mask;
		}

		template <typename Meet>
		void
		Run(uint32_t i,
			int32_t x,
			int32_t y,
			uint32_t at,
			uint32_t end,
			const std::vector<Vector3> &positions,
			Four furthest,
			Meet &&meet) {
			Tried += end - at;
			for (; at < end; at += 4) {
				uint32_t left = end - at >= 4 ? 15u : (1u << (end - at)) - 1u;
				while (left != 0) {
					const Vector3 &p = positions[i];
					const Four dx = Four::Load(&X[at]) - Four::Of(p.X),
							   dy = Four::Load(&Y[at]) - Four::Of(p.Y),
							   dz = Four::Load(&Z[at]) - Four::Of(p.Z);
					uint32_t near = left & Four::MaskUpTo(dx * dx + dy * dy + dz * dz, furthest);
					left = 0;
					for (; near != 0; near &= near - 1) {
						const uint32_t lane = uint32_t(std::countr_zero(near)), j = Items[at + lane];
						// Another column may hash to the same places.
						if (j <= i || Cells[at + lane].first != x || Cells[at + lane].second != y) continue;
						if (!meet(j)) continue;
						// Measured again for the rest of the four.
						left = 14u << lane & (end - at >= 4 ? 15u : (1u << (end - at)) - 1u);
						break;
					}
				}
			}
		}

		float Size = 1.0f;
		uint32_t Mask = 0;
		// The links the neighbours were read from, by their ends and whether
		// each was torn.
		struct End {
			uint32_t A = 0, B = 0;
			bool Torn = false;
		};
		std::vector<End> Ends;
		std::vector<uint32_t> NeighbourStart, Neighbours;
		// Particles by bucket and then index, with each one's column and place,
		// and where in that order each particle is.
		std::vector<uint32_t> Start, Items, Slot, Fill, Buckets;
		std::vector<std::pair<int32_t, int32_t>> Cells;
		std::vector<float> X, Y, Z;
		std::vector<Cell> Own;
	};
}
