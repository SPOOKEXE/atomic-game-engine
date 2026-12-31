#include "GridInternals.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/spatial/HashGrid.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numeric>
#include <type_traits>
#include <utility>

namespace engine::spatial {

	namespace {
		// The fewest buckets a grid ever has.
		//
		// Small enough that an almost-empty grid costs nothing to hold, large
		// enough that a handful of proxies do not all land in one bucket and
		// turn every query into a scan of the whole index.
		constexpr size_t MINIMUM_BUCKET_COUNT = 64;

		// The most it ever has: sixteen megabytes of bucket offsets, reached by a
		// grid of two million entries. The radix path sorts twenty bits of bucket
		// and its scratch cap keeps it well under that many.
		constexpr size_t MAXIMUM_BUCKET_COUNT = size_t{1} << 22;

		// A promoted level only pays when its cells separate candidates. The
		// distributed promoted benchmark stays sparse at this limit, while the
		// identical-overlap benchmark otherwise builds a large table that every
		// query has to scan anyway.
		constexpr uint32_t MAXIMUM_COARSE_BUCKET_POPULATION = 256;

		// Logical shards come from the proxy count alone. A machine with more
		// workers receives the same cells in the same order as one that runs the
		// dispatcher inline; workers only change how quickly the fixed shards end.
		constexpr size_t PARALLEL_PROXY_GRAIN = 2048;

		// Runs of buckets that are sorted apart from each other. Enough to keep every
		// worker busy, and few enough that a run of entries fits its cache.
		constexpr size_t PARALLEL_PARTITIONS = MINIMUM_BUCKET_COUNT;

		size_t ShardBegin(size_t shard, size_t shardCount, size_t proxyCount) {
			return proxyCount * shard / shardCount;
		}

		// A power of two at least as large as the entry count.
		//
		// A power of two so that selecting a bucket is a mask rather than a
		// remainder. Not micro-optimisation for its own sake: selection happens
		// once per cell per query, and an integer division costs many times
		// what an AND does.
		size_t ChooseBucketCount(size_t entries) {
			size_t buckets = MINIMUM_BUCKET_COUNT;
			while (buckets < entries && buckets < MAXIMUM_BUCKET_COUNT) {
				buckets <<= 1;
			}
			return buckets;
		}

		// Every cell of an inclusive range, in the ascending order the query
		// walk uses.
		//
		// Both build passes go through here, so the counting pass and the
		// filling pass cannot disagree about which cells a proxy occupies -
		// which would corrupt the bucket offsets rather than merely misplace
		// something. A range whose maximum is below its minimum yields nothing,
		// and that is how an oversized proxy is kept out of the cells.
		template <class Visit>
		void ForEachCell(
			int32_t minimumX,
			int32_t minimumY,
			int32_t minimumZ,
			int32_t maximumX,
			int32_t maximumY,
			int32_t maximumZ,
			Visit &&visit
		) {
			for (int32_t cellZ = minimumZ; cellZ <= maximumZ; cellZ++) {
				for (int32_t cellY = minimumY; cellY <= maximumY; cellY++) {
					for (int32_t cellX = minimumX; cellX <= maximumX; cellX++) {
						visit(cellX, cellY, cellZ);
					}
				}
			}
		}
	}

	HashGrid::HashGrid(float cellSize) {
		// A zero or negative spacing makes the reciprocal an infinity or flips
		// every cell coordinate, and both reach every later query as a wrong
		// answer rather than as a failure. Falling back is louder than it
		// sounds: the grid keeps working and the caller's own cell-size
		// experiment stops changing anything, which is the symptom that gets
		// investigated.
		Spacing = cellSize > 0.0f ? cellSize : DEFAULT_CELL_SIZE;
		InverseSpacing = 1.0f / Spacing;

		// The symptom of the fallback is a cell-size experiment that stops
		// changing anything, so it says so rather than quietly working.
		if (!(cellSize > 0.0f)) {
			ENGINE_WARN("cell size {} is not positive; using the default {}", cellSize, DEFAULT_CELL_SIZE);
		}
	}

	inline HashGrid::Entry
	HashGrid::EntryOf(const CellRange &range, int32_t cellX, int32_t cellY, int32_t cellZ, size_t index) {
		static_assert(Entry::FIRST_X == 1 && Entry::FIRST_Y == 2 && Entry::FIRST_Z == 4);
		const uint32_t first = static_cast<uint32_t>(cellX == range.MinimumX) |
							   static_cast<uint32_t>(cellY == range.MinimumY) << 1 |
							   static_cast<uint32_t>(cellZ == range.MinimumZ) << 2;
		return Entry{
			cellX,
			cellY,
			cellZ,
			static_cast<uint32_t>(index) & ((1u << Entry::INDEX_BITS) - 1),
			first & Entry::FIRST
		};
	}

	HashGridStats HashGrid::Stats() const {
		auto bytes = [](const auto &values, size_t live) {
			using Value = typename std::remove_reference_t<decltype(values)>::value_type;
			return HashGridStats{live * sizeof(Value), values.capacity() * sizeof(Value)};
		};
		auto add = [](HashGridStats &total, HashGridStats part) {
			total.LiveBytes += part.LiveBytes;
			total.RetainedBytes += part.RetainedBytes;
		};

		HashGridStats total{};
		add(total, bytes(Proxies, Proxies.size()));
		add(total, bytes(Ranges, Ranges.size()));
		add(total, bytes(BucketStart, BucketStart.size()));
		add(total, bytes(Entries, Entries.size()));
		add(total, bytes(Oversized, Oversized.size()));
		add(total, bytes(ParallelHistogram, ParallelHistogram.size()));
		add(total, bytes(ParallelEntryScratch, ParallelEntryScratch.size()));
		for (const LevelStorage &level : CoarseLevels) {
			add(total, bytes(level.BucketStart, level.BucketStart.size()));
			add(total, bytes(level.Entries, level.Entries.size()));
		}
		return total;
	}

	void HashGrid::ReleaseSpare() {
		ParallelHistogram.clear();
		ParallelEntryScratch.clear();
		const auto cut = [](auto &...values) { (values.shrink_to_fit(), ...); };
		cut(Proxies, Ranges, BucketStart, Entries, Oversized);
		cut(ParallelHistogram, ParallelEntryScratch);
		for (LevelStorage &level : CoarseLevels)
			cut(level.BucketStart, level.Entries);
	}

	bool HashGrid::Refit(size_t index, const core::AABB &bounds) {
		if (index >= Proxies.size() || index >= Ranges.size()) return false;
		const CellRange &range = Ranges[index];
		if (range.Level != 0 || range.MaximumX < range.MinimumX) return false;
		const bool finite = std::isfinite(bounds.Minimum.X) && std::isfinite(bounds.Minimum.Y) &&
							std::isfinite(bounds.Minimum.Z) && std::isfinite(bounds.Maximum.X) &&
							std::isfinite(bounds.Maximum.Y) && std::isfinite(bounds.Maximum.Z);
		if (!finite || CellCoordinateOf(bounds.Minimum.X, InverseSpacing) != range.MinimumX ||
			CellCoordinateOf(bounds.Minimum.Y, InverseSpacing) != range.MinimumY ||
			CellCoordinateOf(bounds.Minimum.Z, InverseSpacing) != range.MinimumZ ||
			CellCoordinateOf(bounds.Maximum.X, InverseSpacing) != range.MaximumX ||
			CellCoordinateOf(bounds.Maximum.Y, InverseSpacing) != range.MaximumY ||
			CellCoordinateOf(bounds.Maximum.Z, InverseSpacing) != range.MaximumZ)
			return false;
		if (std::find(Oversized.begin(), Oversized.end(), static_cast<uint32_t>(index)) != Oversized.end())
			return false;
		Proxies[index].Bounds = bounds;
		return true;
	}

	void HashGrid::Clear() {
		// Cleared, not freed. A grid rebuilt every tick over a steady scene
		// allocates on the first tick and never again.
		Proxies.clear();
		Ranges.clear();
		BucketStart.clear();
		Entries.clear();
		for (LevelStorage &level : CoarseLevels) {
			level.BucketStart.clear();
			level.Entries.clear();
		}
		Oversized.clear();
		ParallelHistogram.clear();
		ParallelEntryScratch.clear();
		HasHierarchy = false;
	}

	void HashGrid::Rebuild(std::span<const Proxy> proxies) {
		Proxies.assign(proxies.begin(), proxies.end());
		BuildIndex();
	}

	void HashGrid::RebuildParallel(std::span<const Proxy> proxies, const RangeDispatcher &dispatcher) {
		Proxies.assign(proxies.begin(), proxies.end());
		BuildIndexParallel(dispatcher, nullptr, 0);
	}

	// The passes of a parallel build, each run over shards of proxies or over
	// partitions of the table.
	struct HashGrid::ParallelBuild {
		HashGrid *Grid;
		size_t Shards;
		size_t Buckets;

		// The part of the table a bucket is in. Parts are runs of buckets, so
		// each owns one run of `BucketStart` and one of `Entries`.
		size_t PartitionOf(uint32_t bucket) const {
			return bucket / (Buckets / PARALLEL_PARTITIONS);
		}

		uint32_t *HistogramOf(size_t shard) const {
			return Grid->ParallelHistogram.data() + shard * PARALLEL_PARTITIONS;
		}

		template <class Visit> void EachEntry(size_t shard, Visit &&visit) const {
			const size_t end = ShardBegin(shard + 1, Shards, Grid->Proxies.size());
			for (size_t index = ShardBegin(shard, Shards, Grid->Proxies.size()); index < end; index++) {
				const CellRange &range = Grid->Ranges[index];
				ForEachCell(
					range.MinimumX,
					range.MinimumY,
					range.MinimumZ,
					range.MaximumX,
					range.MaximumY,
					range.MaximumZ,
					[&](int32_t cellX, int32_t cellY, int32_t cellZ) {
						visit(
							HashCell(cellX, cellY, cellZ) & static_cast<uint32_t>(Buckets - 1),
							EntryOf(range, cellX, cellY, cellZ, index)
						);
					}
				);
			}
		}

		// Finds each proxy's cells. False where one needs a coarse level.
		bool Classify(size_t shard, size_t &entries) const {
			const float inverse = Grid->InverseSpacing;
			const size_t end = ShardBegin(shard + 1, Shards, Grid->Proxies.size());
			entries = 0;
			for (size_t index = ShardBegin(shard, Shards, Grid->Proxies.size()); index < end; index++) {
				const core::AABB &bounds = Grid->Proxies[index].Bounds;
				CellRange &range = Grid->Ranges[index];
				range.Level = 0;
				range.MinimumX = CellCoordinateOf(bounds.Minimum.X, inverse);
				range.MinimumY = CellCoordinateOf(bounds.Minimum.Y, inverse);
				range.MinimumZ = CellCoordinateOf(bounds.Minimum.Z, inverse);
				range.MaximumX = CellCoordinateOf(bounds.Maximum.X, inverse);
				range.MaximumY = CellCoordinateOf(bounds.Maximum.Y, inverse);
				range.MaximumZ = CellCoordinateOf(bounds.Maximum.Z, inverse);
				const int64_t spanX = static_cast<int64_t>(range.MaximumX) - range.MinimumX + 1;
				const int64_t spanY = static_cast<int64_t>(range.MaximumY) - range.MinimumY + 1;
				const int64_t spanZ = static_cast<int64_t>(range.MaximumZ) - range.MinimumZ + 1;
				if (spanX <= 0 || spanY <= 0 || spanZ <= 0) return false;
				const int64_t cells = spanX * spanY * spanZ;
				if (cells > static_cast<int64_t>(MAXIMUM_CELLS_PER_PROXY)) return false;
				entries += static_cast<size_t>(cells);
			}
			return true;
		}

		void Count(size_t shard) const {
			uint32_t *histogram = HistogramOf(shard);
			std::fill_n(histogram, PARALLEL_PARTITIONS, 0u);
			EachEntry(shard, [&](uint32_t bucket, const Entry &) { histogram[PartitionOf(bucket)]++; });
		}

		static void ClassifyAndCount(void *bodyContext, size_t begin, size_t end) {
			const auto &context = *static_cast<const ParallelBuild *>(bodyContext);
			for (size_t shard = begin; shard < end; shard++) {
				const bool base = context.Classify(shard, context.Grid->ParallelShardEntries[shard]);
				context.Grid->ParallelShardBaseOnly[shard] = base ? 1 : 0;
				if (base) context.Count(shard);
			}
		}

		static void CountAgain(void *bodyContext, size_t begin, size_t end) {
			const auto &context = *static_cast<const ParallelBuild *>(bodyContext);
			for (size_t shard = begin; shard < end; shard++)
				context.Count(shard);
		}

		// Moves a shard's entries to their partitions. The histogram holds where
		// each of them starts by now.
		static void Scatter(void *bodyContext, size_t begin, size_t end) {
			const auto &context = *static_cast<const ParallelBuild *>(bodyContext);
			Entry *scratch = context.Grid->ParallelEntryScratch.data();
			for (size_t shard = begin; shard < end; shard++) {
				uint32_t *cursors = context.HistogramOf(shard);
				context.EachEntry(shard, [&](uint32_t bucket, const Entry &entry) {
					scratch[cursors[context.PartitionOf(bucket)]++] = entry;
				});
			}
		}

		// Counting sort of one partition by bucket, straight into the table. It
		// keeps the order entries arrived in, which is proxy order.
		static void Sort(void *bodyContext, size_t begin, size_t end) {
			const auto &context = *static_cast<const ParallelBuild *>(bodyContext);
			HashGrid &grid = *context.Grid;
			const size_t width = context.Buckets / PARALLEL_PARTITIONS;
			for (size_t partition = begin; partition < end; partition++) {
				const uint32_t first = grid.ParallelPartitionStart[partition];
				const uint32_t last = grid.ParallelPartitionStart[partition + 1];
				uint32_t *starts = grid.BucketStart.data() + partition * width;
				std::fill_n(starts, width, 0u);
				const auto slot = [&](const Entry &entry) -> uint32_t & {
					return starts[HashCell(entry.CellX, entry.CellY, entry.CellZ) & (width - 1)];
				};
				for (uint32_t at = first; at < last; at++)
					slot(grid.ParallelEntryScratch[at])++;
				uint32_t cursor = first;
				for (size_t bucket = 0; bucket < width; bucket++)
					cursor += std::exchange(starts[bucket], cursor);
				for (uint32_t at = first; at < last; at++)
					grid.Entries[slot(grid.ParallelEntryScratch[at])++] = grid.ParallelEntryScratch[at];
				// Each slot is now where the next bucket starts.
				std::copy_backward(starts, starts + width - 1, starts + width);
				starts[0] = first;
			}
		}
	};

	bool HashGrid::BuildIndexParallel(
		const RangeDispatcher &dispatcher, TraversalBudget *budget, size_t maximumEntries
	) {
		const auto publishSelection = [](size_t logicalShards) {
			core::Metrics::SetGauge(
				"spatial.grid.parallel.logical_shards", static_cast<double>(logicalShards)
			);
			core::Metrics::SetGauge("spatial.grid.parallel.used", logicalShards > 1 ? 1.0 : 0.0);
		};
		const auto serial = [&]() {
			publishSelection(1);
			if (budget != nullptr) return BuildIndexBounded(*budget, maximumEntries);
			BuildIndex();
			return true;
		};

		const size_t shards = std::min(
			MAXIMUM_PARALLEL_SHARDS, (Proxies.size() + PARALLEL_PROXY_GRAIN - 1) / PARALLEL_PROXY_GRAIN
		);
		if (dispatcher.Run == nullptr || Proxies.size() < PARALLEL_MINIMUM_PROXIES || shards < 2 ||
			(budget != nullptr && budget->Lease != nullptr)) {
			return serial();
		}
		if (HasHierarchy) {
			// The last build needed a coarse level, so this one most likely does
			// too: skip a classification pass only to find that out.
			core::Metrics::Count("spatial.grid.parallel.hierarchy_cached_serial_fallbacks", 1.0);
			return serial();
		}

		const core::ScopedObservation timed("spatial.grid.rebuild.parallel");
		// Sized and not cleared: every slot is written below, and zeroing these
		// first is serial work of the same order as the whole build.
		Ranges.resize(Proxies.size());
		ParallelHistogram.resize(shards * PARALLEL_PARTITIONS);

		// The partitions depend on the bucket count, and that on the entry count
		// this pass finds. The last build's is nearly always right.
		ParallelBuild context{
			this, shards, BucketStart.empty() ? MINIMUM_BUCKET_COUNT : BucketStart.size() - 1
		};
		dispatcher.Run(dispatcher.Context, shards, &ParallelBuild::ClassifyAndCount, &context);
		if (std::any_of(
				ParallelShardBaseOnly.begin(), ParallelShardBaseOnly.begin() + shards, [](uint8_t value) {
					return value == 0;
				}
			)) {
			core::Metrics::Count("spatial.grid.parallel.hierarchy_serial_fallbacks", 1.0);
			return serial();
		}
		const size_t entryCount =
			std::accumulate(ParallelShardEntries.begin(), ParallelShardEntries.begin() + shards, size_t{0});
		const size_t buckets = ChooseBucketCount(entryCount);
		if (entryCount > MAXIMUM_PARALLEL_ENTRIES) return serial();
		if (budget != nullptr) {
			// What the serial build charges for the same proxies.
			const size_t units = Proxies.size() * 4 + entryCount * 2 + buckets * 4;
			if (entryCount > maximumEntries || budget->Remaining < units) return serial();
			budget->Consume(units);
			budget->GeneratedEntries += entryCount;
		}
		if (buckets != context.Buckets) {
			context.Buckets = buckets;
			dispatcher.Run(dispatcher.Context, shards, &ParallelBuild::CountAgain, &context);
		}

		uint32_t cursor = 0;
		for (size_t partition = 0; partition < PARALLEL_PARTITIONS; partition++) {
			ParallelPartitionStart[partition] = cursor;
			for (size_t shard = 0; shard < shards; shard++)
				cursor += std::exchange(context.HistogramOf(shard)[partition], cursor);
		}
		ParallelPartitionStart[PARALLEL_PARTITIONS] = cursor;

		if (ParallelEntryScratch.size() < entryCount) {
			// An eighth over, so a crowd that thickens does not grow it every tick.
			ParallelEntryScratch.reserve(std::min(entryCount + entryCount / 8, MAXIMUM_PARALLEL_ENTRIES));
			ParallelEntryScratch.resize(entryCount);
		}
		dispatcher.Run(dispatcher.Context, shards, &ParallelBuild::Scatter, &context);

		for (LevelStorage &level : CoarseLevels) {
			level.BucketStart.clear();
			level.Entries.clear();
		}
		Oversized.clear();
		PublishedHierarchy = false;
		BucketStart.resize(buckets + 1);
		BucketStart[buckets] = static_cast<uint32_t>(entryCount);
		Entries.resize(entryCount);
		dispatcher.Run(dispatcher.Context, PARALLEL_PARTITIONS, &ParallelBuild::Sort, &context);

		core::Metrics::Count("spatial.grid.proxies", static_cast<double>(Proxies.size()));
		publishSelection(shards);
		ENGINE_TRACE(
			"rebuilt in parallel: {} proxies, {} cell entries, {} buckets, {} logical shards",
			Proxies.size(),
			entryCount,
			buckets,
			shards
		);
		return true;
	}

	bool HashGrid::Rebuild(std::span<const Proxy> proxies, TraversalBudget &budget, size_t maximumEntries) {
		if (!budget.Consume(proxies.size())) {
			Clear();
			return false;
		}
		Proxies.assign(proxies.begin(), proxies.end());
		return BuildIndexBounded(budget, maximumEntries);
	}

	bool HashGrid::RebuildParallel(
		std::span<const Proxy> proxies,
		const RangeDispatcher &dispatcher,
		TraversalBudget &budget,
		size_t maximumEntries
	) {
		if (!budget.Consume(proxies.size())) {
			Clear();
			return false;
		}
		Proxies.assign(proxies.begin(), proxies.end());
		return BuildIndexParallel(dispatcher, &budget, maximumEntries);
	}

	float HashGrid::SuggestGeneratedCellSize() {
		return SuggestCellSize(Proxies);
	}

	void HashGrid::BuildIndex() {
		BuildIndexImpl<false>(nullptr, 0);
	}

	bool HashGrid::BuildIndexBounded(TraversalBudget &budget, size_t maximumEntries) {
		if (!BuildIndexImpl<true>(&budget, maximumEntries)) {
			Clear();
			return false;
		}
		return true;
	}

	template <bool Bounded> bool HashGrid::BuildIndexImpl(TraversalBudget *budget, size_t maximumEntries) {
		// **A histogram and not a counter.** This runs once a tick over the whole
		// scene, and what a stutter needs is the worst rebuild rather than the
		// mean of sixty of them.
		const core::ScopedObservation timed("spatial.grid.rebuild");
		ParallelHistogram.clear();
		ParallelEntryScratch.clear();

		Ranges.clear();
		BucketStart.clear();
		Entries.clear();
		for (LevelStorage &level : CoarseLevels) {
			level.BucketStart.clear();
			level.Entries.clear();
		}
		Oversized.clear();
		Ranges.resize(Proxies.size());

		// Pass one: each proxy's cell range, and how many entries the whole set
		// needs. The ranges are kept rather than recomputed, because the two
		// passes below and every later query all want them, and six floors per
		// proxy repeated three times costs more than the bytes.
		std::array<size_t, HIERARCHY_LEVEL_COUNT> entryCounts{};
		std::array<size_t, HIERARCHY_LEVEL_COUNT> proxyCounts{};
		{
			const core::ScopedObservation rangeTimed("spatial.grid.ranges");
			for (size_t index = 0; index < Proxies.size(); index++) {
				if constexpr (Bounded) {
					if (!budget->Consume()) return false;
				}
				const core::AABB &bounds = Proxies[index].Bounds;
				CellRange &range = Ranges[index];

				// The usual case is deliberately the old six-coordinate path. It
				// avoids validating every ordinary proxy and avoids entering the
				// hierarchy loop until the base placement actually fails.
				range.MinimumX = CellCoordinateOf(bounds.Minimum.X, InverseSpacing);
				range.MinimumY = CellCoordinateOf(bounds.Minimum.Y, InverseSpacing);
				range.MinimumZ = CellCoordinateOf(bounds.Minimum.Z, InverseSpacing);
				range.MaximumX = CellCoordinateOf(bounds.Maximum.X, InverseSpacing);
				range.MaximumY = CellCoordinateOf(bounds.Maximum.Y, InverseSpacing);
				range.MaximumZ = CellCoordinateOf(bounds.Maximum.Z, InverseSpacing);
				const int64_t spanX = static_cast<int64_t>(range.MaximumX) - range.MinimumX + 1;
				const int64_t spanY = static_cast<int64_t>(range.MaximumY) - range.MinimumY + 1;
				const int64_t spanZ = static_cast<int64_t>(range.MaximumZ) - range.MinimumZ + 1;
				const bool inverted = spanX <= 0 || spanY <= 0 || spanZ <= 0;
				const int64_t cells = inverted ? 0 : spanX * spanY * spanZ;
				if (!inverted && cells <= static_cast<int64_t>(MAXIMUM_CELLS_PER_PROXY)) {
					if constexpr (Bounded) {
						if (static_cast<size_t>(cells) >
							std::numeric_limits<size_t>::max() - entryCounts[0]) {
							budget->Exhausted = true;
							return false;
						}
					}
					// Said here, because `Ranges` is resized rather than cleared and
					// would otherwise keep a level from an earlier build.
					range.Level = 0;
					entryCounts[0] += static_cast<size_t>(cells);
					continue;
				}

				const bool valid = std::isfinite(bounds.Minimum.X) && std::isfinite(bounds.Minimum.Y) &&
								   std::isfinite(bounds.Minimum.Z) && std::isfinite(bounds.Maximum.X) &&
								   std::isfinite(bounds.Maximum.Y) && std::isfinite(bounds.Maximum.Z) &&
								   bounds.Minimum.X <= bounds.Maximum.X &&
								   bounds.Minimum.Y <= bounds.Maximum.Y &&
								   bounds.Minimum.Z <= bounds.Maximum.Z;
				bool placed = false;
				float levelInverse = InverseSpacing / HIERARCHY_SCALE;
				for (size_t level = 1; valid && level < HIERARCHY_LEVEL_COUNT; level++) {
					if constexpr (Bounded) {
						if (!budget->Consume()) return false;
					}
					range.MinimumX = CellCoordinateOf(bounds.Minimum.X, levelInverse);
					range.MinimumY = CellCoordinateOf(bounds.Minimum.Y, levelInverse);
					range.MinimumZ = CellCoordinateOf(bounds.Minimum.Z, levelInverse);
					range.MaximumX = CellCoordinateOf(bounds.Maximum.X, levelInverse);
					range.MaximumY = CellCoordinateOf(bounds.Maximum.Y, levelInverse);
					range.MaximumZ = CellCoordinateOf(bounds.Maximum.Z, levelInverse);

					const uint64_t coarseSpanX =
						static_cast<uint64_t>(static_cast<int64_t>(range.MaximumX) - range.MinimumX + 1);
					const uint64_t coarseSpanY =
						static_cast<uint64_t>(static_cast<int64_t>(range.MaximumY) - range.MinimumY + 1);
					const uint64_t coarseSpanZ =
						static_cast<uint64_t>(static_cast<int64_t>(range.MaximumZ) - range.MinimumZ + 1);
					const bool fits =
						coarseSpanX != 0 && coarseSpanY != 0 && coarseSpanZ != 0 &&
						coarseSpanX <= MAXIMUM_CELLS_PER_PROMOTED_PROXY &&
						coarseSpanY <= MAXIMUM_CELLS_PER_PROMOTED_PROXY / coarseSpanX &&
						coarseSpanZ <= MAXIMUM_CELLS_PER_PROMOTED_PROXY / (coarseSpanX * coarseSpanY);
					if (!fits) {
						levelInverse /= HIERARCHY_SCALE;
						continue;
					}
					range.Level = static_cast<uint8_t>(level);
					const size_t promotedEntries =
						static_cast<size_t>(coarseSpanX * coarseSpanY * coarseSpanZ);
					if constexpr (Bounded) {
						if (promotedEntries > std::numeric_limits<size_t>::max() - entryCounts[level]) {
							budget->Exhausted = true;
							return false;
						}
					}
					entryCounts[level] += promotedEntries;
					proxyCounts[level]++;
					placed = true;
					break;
				}

				if (!placed) {
					Oversized.push_back(static_cast<uint32_t>(index));
					range.MaximumX = range.MinimumX - 1;
				}
			}
		}
		if constexpr (Bounded) {
			size_t generatedEntries = 0;
			for (size_t count : entryCounts) {
				if (count > std::numeric_limits<size_t>::max() - generatedEntries) {
					budget->Exhausted = true;
					return false;
				}
				generatedEntries += count;
			}
			if (generatedEntries > maximumEntries) {
				budget->Exhausted = true;
				return false;
			}
			// Histogram and fill each visit every generated entry. Reserve before either
			// starts so failure cannot leave a partially published index.
			size_t generatedBuckets = ChooseBucketCount(entryCounts[0]);
			for (size_t level = 1; level < HIERARCHY_LEVEL_COUNT; level++) {
				if (entryCounts[level] != 0) generatedBuckets += ChooseBucketCount(entryCounts[level]);
			}
			const size_t maximum = std::numeric_limits<size_t>::max();
			if (generatedEntries > maximum / 2 || generatedBuckets > maximum / 4 ||
				Proxies.size() > maximum / 3 || generatedBuckets * 4 > maximum - generatedEntries * 2 ||
				Proxies.size() * 3 > maximum - generatedEntries * 2 - generatedBuckets * 4 ||
				generatedEntries > maximum - budget->GeneratedEntries) {
				budget->Exhausted = true;
				return false;
			}
			if (!budget->Consume(generatedEntries * 2 + generatedBuckets * 4 + Proxies.size() * 3))
				return false;
			budget->GeneratedEntries += generatedEntries;
		}
		const bool hasPromotedCandidates =
			std::any_of(entryCounts.begin() + 1, entryCounts.end(), [](size_t count) { return count != 0; });
		if (!hasPromotedCandidates && Oversized.empty() && !PublishedHierarchy) {
			// Preserve the ordinary rebuild's original histogram and fill shape. A
			// grid that has never needed the hierarchy does not need its metrics or
			// retained-byte accounting on every tick.
			const size_t entryCount = entryCounts[0];
			const size_t buckets = ChooseBucketCount(entryCount);
			{
				const core::ScopedObservation histogramTimed("spatial.grid.histogram");
				BucketStart.assign(buckets + 1, 0);

				core::Metrics::Count("spatial.grid.proxies", static_cast<double>(Proxies.size()));

				if (buckets == MAXIMUM_BUCKET_COUNT && entryCount > buckets) {
					ENGINE_WARN_EVERY(
						10.0,
						"{} cell entries over the {} bucket cap; every query now scans a shared bucket",
						entryCount,
						MAXIMUM_BUCKET_COUNT
					);
				}
				ENGINE_TRACE(
					"rebuilt: {} proxies, {} cell entries, {} buckets, {} oversized",
					Proxies.size(),
					entryCount,
					buckets,
					Oversized.size()
				);

				for (const CellRange &range : Ranges) {
					ForEachCell(
						range.MinimumX,
						range.MinimumY,
						range.MinimumZ,
						range.MaximumX,
						range.MaximumY,
						range.MaximumZ,
						[&](int32_t cellX, int32_t cellY, int32_t cellZ) {
							BucketStart[(HashCell(cellX, cellY, cellZ) & (buckets - 1)) + 1]++;
						}
					);
				}
				for (size_t bucket = 0; bucket < buckets; bucket++) {
					BucketStart[bucket + 1] += BucketStart[bucket];
				}
			}

			{
				const core::ScopedObservation fillTimed("spatial.grid.fill");
				Entries.resize(entryCount);
				for (size_t index = 0; index < Ranges.size(); index++) {
					const CellRange &range = Ranges[index];
					ForEachCell(
						range.MinimumX,
						range.MinimumY,
						range.MinimumZ,
						range.MaximumX,
						range.MaximumY,
						range.MaximumZ,
						[&](int32_t cellX, int32_t cellY, int32_t cellZ) {
							const size_t bucket = HashCell(cellX, cellY, cellZ) & (buckets - 1);
							Entries[BucketStart[bucket]++] = EntryOf(range, cellX, cellY, cellZ, index);
						}
					);
				}
				for (size_t bucket = buckets; bucket > 0; bucket--) {
					BucketStart[bucket] = BucketStart[bucket - 1];
				}
				BucketStart[0] = 0;
			}

			HasHierarchy = false;
			return true;
		}

		{
			const core::ScopedObservation histogramTimed("spatial.grid.histogram");
			if (hasPromotedCandidates) {
				float levelSpacing = Spacing * HIERARCHY_SCALE;
				for (LevelStorage &storage : CoarseLevels) {
					storage.Spacing = levelSpacing;
					storage.InverseSpacing = 1.0f / levelSpacing;
					levelSpacing *= HIERARCHY_SCALE;
				}
			}
			std::array<std::vector<uint32_t> *, HIERARCHY_LEVEL_COUNT> bucketStarts{&BucketStart};
			for (size_t level = 1; level < HIERARCHY_LEVEL_COUNT; level++) {
				bucketStarts[level] = &CoarseLevels[level - 1].BucketStart;
			}
			if (!hasPromotedCandidates) {
				BucketStart.assign(ChooseBucketCount(entryCounts[0]) + 1, 0);
			} else {
				for (size_t level = 0; level < HIERARCHY_LEVEL_COUNT; level++) {
					if (entryCounts[level] == 0) {
						continue;
					}
					const size_t buckets = ChooseBucketCount(entryCounts[level]);
					bucketStarts[level]->assign(buckets + 1, 0);
					if (buckets == MAXIMUM_BUCKET_COUNT && entryCounts[level] > buckets) {
						ENGINE_WARN_EVERY(
							10.0,
							"{} cell entries over the {} bucket cap at hierarchy level {}",
							entryCounts[level],
							MAXIMUM_BUCKET_COUNT,
							level
						);
					}
				}
			}
			for (const CellRange &range : Ranges) {
				if (range.MaximumX < range.MinimumX) {
					continue;
				}
				std::vector<uint32_t> &bucketStart = *bucketStarts[range.Level];
				const size_t buckets = bucketStart.size() - 1;
				ForEachCell(
					range.MinimumX,
					range.MinimumY,
					range.MinimumZ,
					range.MaximumX,
					range.MaximumY,
					range.MaximumZ,
					[&](int32_t cellX, int32_t cellY, int32_t cellZ) {
						bucketStart[(HashCell(cellX, cellY, cellZ) & (buckets - 1)) + 1]++;
					}
				);
			}
			if (hasPromotedCandidates) {
				std::array<bool, HIERARCHY_LEVEL_COUNT> rejected{};
				for (size_t level = 1; level < HIERARCHY_LEVEL_COUNT; level++) {
					std::vector<uint32_t> &bucketStart = *bucketStarts[level];
					if (bucketStart.empty()) {
						continue;
					}
					const uint32_t maximumPopulation =
						*std::max_element(bucketStart.begin() + 1, bucketStart.end());
					if (maximumPopulation <= MAXIMUM_COARSE_BUCKET_POPULATION) {
						continue;
					}

					rejected[level] = true;
					entryCounts[level] = 0;
					proxyCounts[level] = 0;
					bucketStart.clear();
				}
				if (std::any_of(rejected.begin(), rejected.end(), [](bool value) { return value; })) {
					// Rebuild this in source order. Appending rejected ranges after the
					// prior residual list would make fallback traversal history-dependent.
					Oversized.clear();
					for (size_t index = 0; index < Ranges.size(); index++) {
						CellRange &range = Ranges[index];
						if (range.MaximumX < range.MinimumX || rejected[range.Level]) {
							range.MaximumX = range.MinimumX - 1;
							Oversized.push_back(static_cast<uint32_t>(index));
						}
					}
				}
			}
			for (std::vector<uint32_t> *bucketStart : bucketStarts) {
				if (bucketStart->empty()) {
					continue;
				}
				for (size_t bucket = 0; bucket + 1 < bucketStart->size(); bucket++) {
					(*bucketStart)[bucket + 1] += (*bucketStart)[bucket];
				}
			}
		}
		const size_t promotedProxyCount =
			std::accumulate(proxyCounts.begin() + 1, proxyCounts.end(), size_t{0});
		proxyCounts[0] = Proxies.size() - Oversized.size() - promotedProxyCount;

		core::Metrics::Count("spatial.grid.proxies", static_cast<double>(Proxies.size()));
		HasHierarchy =
			!Oversized.empty() ||
			std::any_of(proxyCounts.begin() + 1, proxyCounts.end(), [](size_t count) { return count != 0; });
		const bool publishHierarchy = HasHierarchy || PublishedHierarchy;
		const char *const proxyMetrics[] = {
			"spatial.grid.level0.proxies",
			"spatial.grid.level1.proxies",
			"spatial.grid.level2.proxies",
			"spatial.grid.level3.proxies",
			"spatial.grid.level4.proxies",
		};
		const char *const entryMetrics[] = {
			"spatial.grid.level0.entries",
			"spatial.grid.level1.entries",
			"spatial.grid.level2.entries",
			"spatial.grid.level3.entries",
			"spatial.grid.level4.entries",
		};
		if (publishHierarchy) {
			core::Metrics::SetGauge(
				"spatial.grid.hierarchy.levels",
				static_cast<double>(std::count_if(proxyCounts.begin(), proxyCounts.end(), [](size_t count) {
					return count != 0;
				}))
			);
			for (size_t level = 0; level < HIERARCHY_LEVEL_COUNT; level++) {
				core::Metrics::SetGauge(proxyMetrics[level], static_cast<double>(proxyCounts[level]));
				core::Metrics::SetGauge(entryMetrics[level], static_cast<double>(entryCounts[level]));
			}
			core::Metrics::SetGauge("spatial.grid.oversized", static_cast<double>(Oversized.size()));
		}
		PublishedHierarchy = HasHierarchy;
		if (!Oversized.empty()) {
			ENGINE_DEBUG_EVERY(
				5.0,
				"{} of {} proxies use exact residual traversal after hierarchy placement",
				Oversized.size(),
				Proxies.size()
			);
		}

		{
			const core::ScopedObservation fillTimed("spatial.grid.fill");
			std::array<std::vector<uint32_t> *, HIERARCHY_LEVEL_COUNT> bucketStarts{&BucketStart};
			std::array<std::vector<Entry> *, HIERARCHY_LEVEL_COUNT> entries{&Entries};
			for (size_t level = 1; level < HIERARCHY_LEVEL_COUNT; level++) {
				bucketStarts[level] = &CoarseLevels[level - 1].BucketStart;
				entries[level] = &CoarseLevels[level - 1].Entries;
			}
			for (size_t level = 0; level < HIERARCHY_LEVEL_COUNT; level++) {
				if (entryCounts[level] != 0) {
					entries[level]->resize(entryCounts[level]);
				}
			}
			for (size_t index = 0; index < Ranges.size(); index++) {
				const CellRange &range = Ranges[index];
				if (range.MaximumX < range.MinimumX) {
					continue;
				}
				std::vector<uint32_t> &bucketStart = *bucketStarts[range.Level];
				std::vector<Entry> &levelEntries = *entries[range.Level];
				const size_t buckets = bucketStart.size() - 1;
				ForEachCell(
					range.MinimumX,
					range.MinimumY,
					range.MinimumZ,
					range.MaximumX,
					range.MaximumY,
					range.MaximumZ,
					[&](int32_t cellX, int32_t cellY, int32_t cellZ) {
						const size_t bucket = HashCell(cellX, cellY, cellZ) & (buckets - 1);
						levelEntries[bucketStart[bucket]++] = EntryOf(range, cellX, cellY, cellZ, index);
					}
				);
			}
			for (std::vector<uint32_t> *bucketStart : bucketStarts) {
				if (bucketStart->empty()) {
					continue;
				}
				for (size_t bucket = bucketStart->size() - 1; bucket > 0; bucket--) {
					(*bucketStart)[bucket] = (*bucketStart)[bucket - 1];
				}
				(*bucketStart)[0] = 0;
			}

			ENGINE_TRACE(
				"rebuilt: {} proxies, {} base entries, {} hierarchy levels, {} residual",
				Proxies.size(),
				entryCounts[0],
				std::count_if(
					proxyCounts.begin(), proxyCounts.end(), [](size_t count) { return count != 0; }
				),
				Oversized.size()
			);
		}

		size_t retainedBytes = Proxies.capacity() * sizeof(Proxy) + Ranges.capacity() * sizeof(CellRange) +
							   BucketStart.capacity() * sizeof(uint32_t) +
							   Entries.capacity() * sizeof(Entry) + Oversized.capacity() * sizeof(uint32_t);
		for (const LevelStorage &level : CoarseLevels) {
			retainedBytes +=
				level.BucketStart.capacity() * sizeof(uint32_t) + level.Entries.capacity() * sizeof(Entry);
		}
		if (publishHierarchy) {
			core::Metrics::SetGauge(
				"spatial.grid.hierarchy.retained_bytes", static_cast<double>(retainedBytes)
			);
		}
		return true;
	}

	void HashGrid::SetCellSize(float cellSize) {
		const float resolved = cellSize > 0.0f ? cellSize : DEFAULT_CELL_SIZE;
		if (resolved == Spacing) {
			// **Nothing dropped when nothing changed.** The caller asks every
			// time the set changes and the answer is usually the same one, so a
			// version that cleared unconditionally would throw away an index
			// that was about to be rebuilt identically.
			return;
		}

		ENGINE_DEBUG("cell size {} -> {}; the index is dropped", Spacing, resolved);

		Spacing = resolved;
		InverseSpacing = 1.0f / resolved;

		// Every entry records the cell a proxy was binned into, and those
		// coordinates are a function of the spacing. Keeping them would answer
		// queries against cells that no longer exist.
		Clear();
	}

	float SuggestCellSize(std::span<const Proxy> proxies) {
		if (proxies.empty()) {
			return HashGrid::DEFAULT_CELL_SIZE;
		}

		// **The mean of the widest axis, not of the volume.** A cell has to hold
		// a proxy along whichever direction it is longest, so a long thin wall
		// is a wall-sized object for this purpose even though its volume is
		// small.
		//
		// In `double`, because the sum is over every collider in the world and a
		// float accumulator loses the small ones once the running total is large
		// - which is the case a world of debris around one baseplate produces.
		double total = 0.0;
		for (const Proxy &proxy : proxies) {
			const core::Vector3 size = proxy.Bounds.Size();
			total += static_cast<double>(std::max({size.X, size.Y, size.Z}));
		}

		const auto mean = static_cast<float>(total / static_cast<double>(proxies.size()));

		// A world of degenerate boxes, or one whose bounds are not finite. The
		// default is the honest answer rather than a number derived from a NaN.
		if (!(mean > 0.0f)) {
			ENGINE_WARN(
				"{} proxies have a mean widest axis of {}; suggesting the default cell size instead",
				proxies.size(),
				mean
			);
			return HashGrid::DEFAULT_CELL_SIZE;
		}

		// Twice the mean is the rule of thumb `DEFAULT_CELL_SIZE` records, then
		// rounded to a power of two - see the header for why the rounding is the
		// hysteresis rather than a tidiness measure.
		const float wanted =
			std::clamp(mean * 2.0f, HashGrid::MINIMUM_CELL_SIZE, HashGrid::MAXIMUM_CELL_SIZE);

		// `exp2(round(log2(x)))` rather than a loop, so a world of buildings
		// costs the same as a world of pebbles.
		const float quantised = std::exp2(std::round(std::log2(wanted)));
		return std::clamp(quantised, HashGrid::MINIMUM_CELL_SIZE, HashGrid::MAXIMUM_CELL_SIZE);
	}
}
