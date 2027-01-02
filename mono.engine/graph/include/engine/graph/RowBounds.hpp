#pragma once

// The world boxes of a draw list, kept from one frame to the next.
//
// `CullAndBound` turns every row's rotation into a box each frame, though most rows
// stand still. This keeps the box beside the placement it was made from, and makes it
// again only for a row that moved. Sixty-four neighbours share one box, so a block that
// lies wholly in or out of the view is settled by that one test.
//
// **The answer is `CullAndBound`'s to the last bit**, visible rows and bound alike, less
// the rows that look too small when a caller asks for that. The key is the rows' own
// content, so no caller has to say what changed, though one that knows spares the reading.
//
// @tier L9 · shared

#include <engine/core/types/AABB.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/graph/Cull.hpp>
#include <engine/graph/Frustum.hpp>
#include <engine/scene/DrawInstance.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::graph {

	// Which rows of a list are others than under an earlier revision of it.
	//
	// @since v0.28
	struct RowsWritten {
		// The revision the rows had before, or zero when nobody knows what was written. It
		// names them wherever they lay then, so no two lists may share it.
		uint64_t From = 0;
		// The rows that may be others since then, in any order. Those behind the end of the
		// list before are others without being named.
		std::span<const uint32_t> Rows;
		// How many rows the list had before, or zero for as many as it has now.
		size_t Had = 0;
	};

	// One view's kept boxes. Not safe to use from two threads at once.
	//
	// @since v0.28
	class RowBounds {
	  public:
		// `engine::graph::CullAndBound` over boxes kept from the last call.
		//
		// @param instances The draw list. Any list will do; the closer it is to the
		//                  last one, the less there is to do.
		// @param frustum   The view.
		// @param visible   Filled in with indices into `instances`. Cleared first.
		// @param bounds    Set to the union of every row's box.
		// @param revision  A number that promises the same rows while it and the span stay the
		//                  same, so that they are not read again, or zero for no promise.
		// @param smallest  What looks smaller than this is not visible, though it counts to
		//                  the bound. See `ShowsWhenSmall` for the rows it never touches.
		// @param written   What was written since the revision before, so that only those rows
		//                  are read again.
		// @return How many are visible.
		size_t CullAndBound(
			std::span<const scene::DrawInstance> instances,
			const Frustum &frustum,
			std::vector<uint32_t> &visible,
			core::AABB &bounds,
			uint64_t revision = 0,
			const SmallestSeen &smallest = {},
			const RowsWritten &written = {}
		);

		// The rows of the last call that may touch some place, in their order. A row whose
		// bones or whose own shader may draw it outside its box is always one of them.
		//
		// @param touches `bool(const core::AABB &)`, asked for a box around many rows and
		//                then for each of theirs. It must say yes to a box that holds one it
		//                says yes to.
		// @param rows    Filled in with indices into the list of that call. Cleared first.
		template <class Touches> void Gather(Touches touches, std::vector<uint32_t> &rows) const {
			rows.clear();
			for (size_t block = 0; block < Blocks.size() && !Boxed.empty(); block++) {
				const Block &shared = Blocks[block];
				if (!shared.Strays && !shared.Odd && !touches(shared.Bounds)) continue;
				const size_t end = std::min((block + 1) * BLOCK_ROWS, Boxed.size());
				for (size_t index = block * BLOCK_ROWS; index < end; index++)
					if ((Traits[index] & STRAYS) != 0 || shared.Odd || touches(Boxed[index]))
						rows.push_back(static_cast<uint32_t>(index));
			}
		}

		// How often `CullAndBound` was called, so that a caller can tell whose rows these are.
		uint64_t Calls() const {
			return CallCount;
		}

		// The box of each row of the last call, or nothing when they were not kept.
		std::span<const core::AABB> Boxes() const {
			return Boxed;
		}

		// The rows of the last call that a view may see away from their box, for their bones.
		void GatherSkinned(std::vector<uint32_t> &rows) const {
			rows.clear();
			for (size_t block = 0; block < Blocks.size() && !Boxed.empty(); block++) {
				if (!Blocks[block].Skinned) continue;
				const size_t end = std::min((block + 1) * BLOCK_ROWS, Boxed.size());
				for (size_t index = block * BLOCK_ROWS; index < end; index++)
					if ((Traits[index] & SKINNED) != 0) rows.push_back(static_cast<uint32_t>(index));
			}
		}

		// Whether `CullAndBound` would call a row of the last call visible.
		//
		// @param instances The list of that call, unchanged.
		// @threadsafe
		bool Sees(
			std::span<const scene::DrawInstance> instances,
			size_t row,
			const Frustum &frustum,
			const SmallestSeen &smallest = {}
		) const {
			const bool small = smallest.Width > 0.0f && (Traits[row] & SHOWS_SMALL) == 0;
			return !(small && smallest.LeavesOut(Boxed[row])) && MaySee(frustum, instances[row], Boxed[row]);
		}

		// How many boxes the last call had to make.
		size_t Made() const {
			return MadeCount;
		}

	  private:
		static constexpr size_t BLOCK_ROWS = 64;
		// What is kept of a row beside its box.
		static constexpr uint8_t SKINNED = 1, SHOWS_SMALL = 2, STRAYS = 4;
		static uint8_t TraitsOf(const scene::DrawInstance &row);

		// What a box is made from, laid out as the head of `DrawInstance`.
		struct Placement {
			core::CFrame Frame;
			core::Vector3 HalfExtent;
		};

		struct Block {
			core::AABB Bounds;
			// The widest diagonal of a row's box, or endless when a row shows when small.
			float Widest = 0.0f;
			// The least diagonal of a row that does not show when small, or endless.
			float Narrowest = 0.0f;
			// Bones may take a row out of its box, so each row is asked.
			bool Skinned = false;
			// Bones or a shader may take one out of it.
			bool Strays = false;
			// Holds a box that is not finite, or has its corners crossed. The tests over a
			// whole block say nothing about such a row.
			bool Odd = false;
		};

		// A job's share: whole blocks, and the rows of them the view sees.
		struct Chunk {
			std::vector<uint32_t> Visible;
			size_t End = 0;
			size_t Made = 0;
			// Around every row of the share, seen or not.
			core::AABB Bounds;
			bool Odd = false;
		};

		bool
		Refresh(std::span<const scene::DrawInstance> instances, size_t block, size_t known, Chunk &chunk);
		void Look(
			std::span<const scene::DrawInstance> instances,
			const Frustum &frustum,
			const SmallestSeen &smallest,
			size_t firstBlock,
			size_t endBlock,
			std::vector<uint32_t> &visible
		) const;

		std::vector<Placement> Placements;
		std::vector<core::AABB> Boxed;
		// `SKINNED`, `SHOWS_SMALL` and `STRAYS` of each row.
		std::vector<uint8_t> Traits;
		std::vector<Block> Blocks;
		// Which blocks hold a written row, for a call that is told of them.
		std::vector<uint8_t> Written;
		std::vector<Chunk> Chunks;
		// The list the boxes are of, as its caller promised it.
		const scene::DrawInstance *PromisedRows = nullptr;
		uint64_t PromisedRevision = 0;
		// The view the chunks' visible rows are of.
		Frustum Seen;
		SmallestSeen SeenSmallest;
		size_t MadeCount = 0;
		uint64_t CallCount = 0;
		bool HaveSeen = false;
	};
}
