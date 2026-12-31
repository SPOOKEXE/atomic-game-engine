#include "StableFilter.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/graph/Cull.hpp>
#include <engine/graph/RowBounds.hpp>
#include <engine/graph/Shadow.hpp>
#include <engine/parallel/Jobs.hpp>

#include <algorithm>
#include <array>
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

		// A plane of a view, with which corner of a box lies furthest along it.
		struct Side {
			explicit Side(const Plane &plane)
				: Normal(plane.Normal), Distance(plane.Distance), X(Normal.X >= 0.0f), Y(Normal.Y >= 0.0f),
				  Z(Normal.Z >= 0.0f) {}

			// How far inside the corner furthest along it lies, summed as `Frustum::Intersects` does.
			float Furthest(const core::AABB &box) const {
				return Normal.X * (X ? box.Maximum.X : box.Minimum.X) +
					   Normal.Y * (Y ? box.Maximum.Y : box.Minimum.Y) +
					   Normal.Z * (Z ? box.Maximum.Z : box.Minimum.Z) + Distance;
			}
			// And the corner least far.
			float Nearest(const core::AABB &box) const {
				return Normal.X * (X ? box.Minimum.X : box.Maximum.X) +
					   Normal.Y * (Y ? box.Minimum.Y : box.Maximum.Y) +
					   Normal.Z * (Z ? box.Minimum.Z : box.Maximum.Z) + Distance;
			}

			core::Vector3 Normal;
			float Distance;
			bool X, Y, Z;
		};
	}

	namespace {
		// Whether no box inside `bounds` whose diagonal is `narrowest` or more is left out.
		// The other end of `SmallestSeen::LeavesOutAll`.
		bool KeepsAll(const SmallestSeen &smallest, const core::AABB &bounds, float narrowest) {
			const auto deepest = [](float axis, float low, float high) {
				return axis * (axis > 0.0f ? high : low);
			};
			const float depth = deepest(smallest.Depth.x, bounds.Minimum.X, bounds.Maximum.X) +
								deepest(smallest.Depth.y, bounds.Minimum.Y, bounds.Maximum.Y) +
								deepest(smallest.Depth.z, bounds.Minimum.Z, bounds.Maximum.Z) +
								smallest.Depth.w;
			return smallest.Width * depth * 1.001f <= narrowest;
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
		float widest = 0.0f, narrowest = std::numeric_limits<float>::infinity();
		for (size_t index = begin; index < end; index++) {
			shared.Bounds = shared.Bounds.Union(boxes[index]);
			shared.Skinned = shared.Skinned || (traits[index] & SKINNED) != 0;
			shared.Strays = shared.Strays || (traits[index] & STRAYS) != 0;
			const float diagonal = (boxes[index].Maximum - boxes[index].Minimum).MagnitudeSquared();
			const bool always = (traits[index] & SHOWS_SMALL) != 0;
			widest = always ? std::numeric_limits<float>::infinity() : std::max(widest, diagonal);
			narrowest = always ? narrowest : std::min(narrowest, diagonal);
			shared.Odd = shared.Odd || !IsPlain(boxes[index]);
		}
		shared.Widest = std::sqrt(widest);
		shared.Narrowest = std::sqrt(narrowest);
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
		// Room for all of them, and in the end as many as were seen.
		visible.resize(std::min(endBlock * BLOCK_ROWS, instances.size()) - firstBlock * BLOCK_ROWS);
		uint32_t *const seen = visible.data();
		size_t count = 0;
		const scene::DrawInstance *const rows = instances.data();
		const core::AABB *const boxes = Boxed.data();
		const uint8_t *const traits = Traits.data();
		const bool sizes = smallest.Width > 0.0f;
		std::array<Side, Frustum::COUNT> sides{
			Side(frustum.Planes[0]),
			Side(frustum.Planes[1]),
			Side(frustum.Planes[2]),
			Side(frustum.Planes[3]),
			Side(frustum.Planes[4]),
			Side(frustum.Planes[5]),
		};
		for (size_t block = firstBlock; block < endBlock; block++) {
			const Block &shared = Blocks[block];
			if (shared.Odd) {
				const size_t end = std::min((block + 1) * BLOCK_ROWS, instances.size());
				for (size_t index = block * BLOCK_ROWS; index < end; index++)
					if (Sees(instances, index, frustum, smallest))
						seen[count++] = static_cast<uint32_t>(index);
				continue;
			}
			// **Neither shortcut can answer otherwise than the rows would.** A row's corner
			// is nowhere further along a plane's normal than its block's, and rounding
			// keeps that order through the products and the sums of a distance. So a block
			// beyond a plane has no row to see, and a plane the whole block lies inside of
			// needs no row asked.
			std::array<const Side *, Frustum::COUNT> cutting;
			size_t cuts = 0;
			bool outside = false;
			for (const Side &side : sides) {
				outside = side.Furthest(shared.Bounds) < 0.0f;
				if (outside) break;
				// Asked this way round, a distance that is no number is not inside.
				if (!(side.Nearest(shared.Bounds) >= 0.0f)) cutting[cuts++] = &side;
			}
			if (outside && !shared.Skinned) continue;
			if (sizes && smallest.LeavesOutAll(shared.Bounds, shared.Widest)) continue;
			const size_t begin = block * BLOCK_ROWS;
			const size_t end = std::min(begin + BLOCK_ROWS, instances.size());
			const bool asksSize = sizes && !KeepsAll(smallest, shared.Bounds, shared.Narrowest);
			if (!asksSize && !outside && cuts == 0) {
				for (size_t index = begin; index < end; index++)
					seen[count++] = static_cast<uint32_t>(index);
				continue;
			}
			// Each row is written and gone on from only when it is seen: at the edge of a view
			// no branch could be guessed.
			for (size_t index = begin; index < end; index++) {
				const core::AABB &box = boxes[index];
				bool sees = !outside;
				for (size_t cut = 0; cut < cuts; cut++)
					sees = sees & !(cutting[cut]->Furthest(box) < 0.0f);
				// The rows are large and lie scattered, so only one with bones is read.
				if (shared.Skinned && !sees && (traits[index] & SKINNED) != 0)
					sees = MaySee(frustum, rows[index], box);
				if (asksSize) sees = sees & ((traits[index] & SHOWS_SMALL) != 0 || !smallest.LeavesOut(box));
				seen[count] = static_cast<uint32_t>(index);
				count += sees ? 1 : 0;
			}
		}
		visible.resize(count);
	}

	size_t RowBounds::CullAndBound(
		std::span<const scene::DrawInstance> instances,
		const Frustum &frustum,
		std::vector<uint32_t> &visible,
		core::AABB &bounds,
		uint64_t revision,
		const SmallestSeen &smallest,
		const RowsWritten &written
	) {
		ENGINE_PROFILE_CAT("graph.cull-bound", core::ProfileCategory::Render);
		MadeCount = 0;
		CallCount++;
		const bool promised = revision != 0 && revision == PromisedRevision &&
							  instances.data() == PromisedRows && instances.size() == Placements.size();
		// Whoever says what was written since then may have written it into another buffer.
		const bool told = revision != 0 && !promised && written.From != 0 &&
						  written.From == PromisedRevision &&
						  Placements.size() == (written.Had != 0 ? written.Had : instances.size());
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
		if (told) {
			Written.assign(blocks, 0);
			for (const uint32_t row : written.Rows)
				if (row < rows) Written[row / BLOCK_ROWS] = 1;
			// The part block at the end of either list, and all behind it.
			if (before != rows)
				std::fill(Written.begin() + static_cast<ptrdiff_t>(known / BLOCK_ROWS), Written.end(), 1);
		}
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
							if (!promised && (!told || Written[block] != 0))
								changed = Refresh(instances, block, known, chunk) || changed;
							chunk.Odd = chunk.Odd || Blocks[block].Odd;
						}
						if (changed) {
							chunk.Bounds = Blocks[first].Bounds;
							for (size_t block = first + 1; block < last; block++)
								chunk.Bounds = chunk.Bounds.Union(Blocks[block].Bounds);
						}
						if (sameView && !changed) continue;
						Look(instances, frustum, smallest, first, last, chunk.Visible);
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
		// Rows whose boxes were compared again, and those that are other boxes now.
		if (!promised) ENGINE_DELTA_ROWS("graph.rows.bound", told ? written.Rows.size() : rows, MadeCount);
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
			bounds = Chunks[0].Bounds;
			for (size_t index = 1; index < chunkCount; index++)
				bounds = bounds.Union(Chunks[index].Bounds);
			// The order boxes that are no numbers are joined in shows in the bound, so they are
			// joined as the plain walk does it.
			if (odd) {
				const size_t share = rows < detail::FILTER_PARALLEL_MINIMUM ? rows : detail::FILTER_GRAIN;
				for (size_t begin = 0; begin < rows; begin += share) {
					core::AABB joined = Boxed[begin];
					for (size_t row = begin + 1; row < std::min(begin + share, rows); row++)
						joined = joined.Union(Boxed[row]);
					bounds = begin == 0 ? joined : bounds.Union(joined);
				}
			}
		}
		core::Metrics::Count("graph.cull.boxes-made", static_cast<double>(MadeCount));
		return count;
	}
}
