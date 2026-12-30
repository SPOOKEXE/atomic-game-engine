#include "StableFilter.hpp"

#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/graph/Cull.hpp>
#include <engine/graph/RowBounds.hpp>
#include <engine/graph/Shadow.hpp>
#include <engine/parallel/Jobs.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#include <type_traits>
#include <utility>

namespace engine::graph {
	namespace {
		// Whether the tests over a block of boxes hold for this one too. The limit keeps
		// every distance far from overflow, and a value that is no number fails it.
		bool IsPlain(const core::AABB &box) {
			constexpr float LIMIT = 1e18f;
			const core::Vector3 &low = box.Minimum, &high = box.Maximum;
			return low.X > -LIMIT && low.Y > -LIMIT && low.Z > -LIMIT && high.X < LIMIT && high.Y < LIMIT &&
				   high.Z < LIMIT && low.X <= high.X && low.Y <= high.Y && low.Z <= high.Z;
		}

		bool SameView(const Frustum &left, const Frustum &right) {
			static_assert(sizeof(Frustum) == Frustum::COUNT * 4 * sizeof(float));
			return std::memcmp(&left, &right, sizeof(Frustum)) == 0;
		}
	}

	uint8_t RowBounds::TraitsOf(const scene::DrawInstance &row) {
		return uint8_t(
			(row.SkinCount != 0 ? SKINNED : 0) | (ShowsWhenSmall(row) ? SHOWS_SMALL : 0) |
			(row.SkinCount != 0 || row.Shader.IsValid() ? STRAYS : 0)
		);
	}

	// Makes the boxes of a block's rows that are new or moved. `known` rows were kept.
	// Says whether what a view sees of the block may be another.
	bool RowBounds::Refresh(
		std::span<const scene::DrawInstance> instances, size_t block, size_t known, Chunk &chunk
	) {
		static_assert(std::is_standard_layout_v<scene::DrawInstance>);
		static_assert(offsetof(scene::DrawInstance, Frame) == offsetof(Placement, Frame));
		static_assert(offsetof(scene::DrawInstance, HalfExtent) == offsetof(Placement, HalfExtent));
		static_assert(sizeof(Placement) == sizeof(core::CFrame) + sizeof(core::Vector3));

		const size_t begin = block * BLOCK_ROWS;
		const size_t end = std::min(begin + BLOCK_ROWS, instances.size());
		// Plain pointers: this runs for every row of every view, and an unoptimised build
		// spends more on a vector's index operator than on the comparison.
		const scene::DrawInstance *const rows = instances.data();
		Placement *const placements = Placements.data();
		core::AABB *const boxes = Boxed.data();
		uint8_t *const traits = Traits.data();
		size_t made = 0;
		bool traitsChanged = false;
		for (size_t index = begin; index < end; index++) {
			const scene::DrawInstance &row = rows[index];
			const uint8_t has = TraitsOf(row);
			if (index >= known || traits[index] != has) {
				traits[index] = has;
				traitsChanged = true;
			}
			if (index < known && std::memcmp(&placements[index], &row, sizeof(Placement)) == 0) continue;
			placements[index] = {row.Frame, row.HalfExtent};
			boxes[index] = BoundsOf(row);
			made++;
		}
		// A list that got shorter leaves its last block with fewer rows, and that block is
		// passed here as unknown.
		if (made == 0 && !traitsChanged) return false;

		Block &shared = Blocks[block];
		shared = {boxes[begin]};
		float widest = 0.0f;
		for (size_t index = begin; index < end; index++) {
			shared.Bounds = shared.Bounds.Union(boxes[index]);
			shared.Skinned = shared.Skinned || (traits[index] & SKINNED) != 0;
			shared.Strays = shared.Strays || (traits[index] & STRAYS) != 0;
			widest = (traits[index] & SHOWS_SMALL) != 0
						 ? std::numeric_limits<float>::infinity()
						 : std::max(widest, (boxes[index].Maximum - boxes[index].Minimum).MagnitudeSquared());
			shared.Odd = shared.Odd || !IsPlain(boxes[index]);
		}
		shared.Widest = std::sqrt(widest);
		chunk.Made += made;
		return true;
	}

	void RowBounds::Look(
		std::span<const scene::DrawInstance> instances,
		const Frustum &frustum,
		const SmallestSeen &smallest,
		size_t firstBlock,
		size_t endBlock,
		std::vector<uint32_t> &visible
	) const {
		visible.clear();
		visible.reserve(std::min(endBlock * BLOCK_ROWS, instances.size()) - firstBlock * BLOCK_ROWS);
		const scene::DrawInstance *const rows = instances.data();
		const core::AABB *const boxes = Boxed.data();
		const uint8_t *const traits = Traits.data();
		const bool sizes = smallest.Width > 0.0f;
		for (size_t block = firstBlock; block < endBlock; block++) {
			const Block &shared = Blocks[block];
			const size_t begin = block * BLOCK_ROWS;
			const size_t end = std::min(begin + BLOCK_ROWS, instances.size());
			// **Neither shortcut can answer otherwise than the rows would.** A row's corner
			// is nowhere further along a plane's normal than its block's, and rounding
			// keeps that order through the products and the sums of a distance.
			if (!shared.Skinned && !frustum.Intersects(shared.Bounds)) continue;
			if (sizes && smallest.LeavesOutAll(shared.Bounds, shared.Widest)) continue;
			const bool all = frustum.Contains(shared.Bounds);
			for (size_t index = begin; index < end; index++) {
				if (sizes && (traits[index] & SHOWS_SMALL) == 0 && smallest.LeavesOut(boxes[index])) continue;
				if (all || MaySee(frustum, rows[index], boxes[index]))
					visible.push_back(static_cast<uint32_t>(index));
			}
		}
	}

	size_t RowBounds::CullAndBound(
		std::span<const scene::DrawInstance> instances,
		const Frustum &frustum,
		std::vector<uint32_t> &visible,
		core::AABB &bounds,
		uint64_t revision,
		const SmallestSeen &smallest
	) {
		ENGINE_PROFILE_CAT("graph.cull-bound", core::ProfileCategory::Render);
		MadeCount = 0;
		CallCount++;
		const bool promised = revision != 0 && revision == PromisedRevision &&
							  instances.data() == PromisedRows && instances.size() == Placements.size();
		PromisedRows = instances.data();
		PromisedRevision = revision;
		if (instances.empty()) {
			Boxed.clear();
			Placements.clear();
			return graph::CullAndBound(instances, frustum, visible, bounds);
		}

		const size_t rows = instances.size();
		constexpr size_t CHUNK_BLOCKS = detail::FILTER_GRAIN / BLOCK_ROWS;
		static_assert(detail::FILTER_GRAIN % BLOCK_ROWS == 0);
		const size_t blocks = (rows + BLOCK_ROWS - 1) / BLOCK_ROWS;
		// The last block of either list may be a part one, so it is made again when the
		// lists end in different places.
		const size_t before = Placements.size();
		const size_t known = before == rows ? rows : std::min(before, rows) / BLOCK_ROWS * BLOCK_ROWS;
		const bool sameView = HaveSeen && SameView(Seen, frustum) && SeenSmallest == smallest;
		Placements.resize(rows);
		Boxed.resize(rows);
		Traits.resize(rows);
		Blocks.resize(blocks);
		const size_t chunkCount = (blocks + CHUNK_BLOCKS - 1) / CHUNK_BLOCKS;
		if (Chunks.size() < chunkCount) Chunks.resize(chunkCount);
		{
			ENGINE_PROFILE_CAT("cull-bound.kept boxes", core::ProfileCategory::Render);
			parallel::Jobs::For(
				chunkCount,
				1,
				[&](size_t firstChunk, size_t lastChunk) {
					for (size_t index = firstChunk; index < lastChunk; index++) {
						Chunk &chunk = Chunks[index];
						const size_t first = index * CHUNK_BLOCKS;
						const size_t last = std::min(first + CHUNK_BLOCKS, blocks);
						// A list that got shorter ends its last chunk sooner with no row changed.
						const size_t end = std::min(last * BLOCK_ROWS, rows);
						bool changed = std::exchange(chunk.End, end) != end;
						chunk.Made = 0;
						chunk.Odd = false;
						for (size_t block = first; block < last; block++) {
							if (!promised) changed = Refresh(instances, block, known, chunk) || changed;
							chunk.Odd = chunk.Odd || Blocks[block].Odd;
						}
						if (sameView && !changed) continue;
						if (!chunk.Odd) Look(instances, frustum, smallest, first, last, chunk.Visible);
					}
				},
				detail::FILTER_PARALLEL_MINIMUM / detail::FILTER_GRAIN
			);
		}
		Seen = frustum;
		SeenSmallest = smallest;
		HaveSeen = true;

		bool odd = false;
		size_t count = 0;
		for (size_t index = 0; index < chunkCount; index++) {
			odd = odd || Chunks[index].Odd;
			count += Chunks[index].Visible.size();
			MadeCount += Chunks[index].Made;
		}
		if (odd) {
			// The order such boxes are joined in shows in the bound, so the plain walk does it.
			HaveSeen = false;
			graph::CullAndBound(instances, frustum, visible, bounds);
			if (smallest.Width > 0.0f)
				std::erase_if(visible, [&](uint32_t index) {
					return (Traits[index] & SHOWS_SMALL) == 0 && smallest.LeavesOut(Boxed[index]);
				});
			return visible.size();
		}

		{
			ENGINE_PROFILE_CAT("cull-bound.join", core::ProfileCategory::Render);
			visible.resize(count);
			size_t at = 0;
			for (size_t index = 0; index < chunkCount; index++) {
				const std::vector<uint32_t> &seen = Chunks[index].Visible;
				if (!seen.empty())
					std::memcpy(visible.data() + at, seen.data(), seen.size() * sizeof(uint32_t));
				at += seen.size();
			}
			core::AABB total = Blocks[0].Bounds;
			for (size_t block = 1; block < blocks; block++)
				total = total.Union(Blocks[block].Bounds);
			bounds = total;
		}
		core::Metrics::Count("graph.cull.boxes-made", static_cast<double>(MadeCount));
		return count;
	}
}
