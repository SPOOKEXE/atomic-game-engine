#include "resources/IndexResidency.hpp"

#include <engine/parallel/Jobs.hpp>

#include <algorithm>
#include <cstring>

namespace engine::render {

	namespace {
		// Calls `differ(first, count)` for each run of indices in a range that are not the same.
		template <class Differ>
		void CompareIndices(
			const uint32_t *now, const uint32_t *before, size_t begin, size_t end, const Differ &differ
		) {
			// What stands is passed by the block.
			constexpr size_t BLOCK = 128;
			for (size_t index = begin; index < end;) {
				if (index + BLOCK <= end &&
					std::memcmp(now + index, before + index, BLOCK * sizeof(uint32_t)) == 0) {
					index += BLOCK;
					continue;
				}
				while (index < end && now[index] == before[index])
					index++;
				const size_t first = index;
				while (index < end && now[index] != before[index])
					index++;
				if (index > first) differ(static_cast<uint32_t>(first), static_cast<uint32_t>(index - first));
			}
		}
	}

	void IndexResidency::Plan(
		uint32_t version,
		std::span<const uint32_t> indices,
		bool bufferReplaced,
		size_t standing,
		uint64_t stamp
	) {
		PendingVersion = version % VERSIONS;
		Pending = indices;
		PendingStanding = standing;
		PendingStamp = stamp;
		Ranges.clear();
		Dirty = 0;

		const VersionState &state = States[PendingVersion];
		if (bufferReplaced || !state.Initialised) {
			AddRange(0, static_cast<uint32_t>(indices.size()));
			return;
		}

		const size_t common = std::min(indices.size(), state.Indices.size());
		const size_t kept =
			stamp != 0 && stamp == state.Stamp && standing == state.Standing ? std::min(standing, common) : 0;
		constexpr size_t COMPARE_GRAIN = 8192;
		// One thread passes this many in some tens of microseconds, which is what waking
		// others for them costs.
		constexpr size_t PARALLEL_MINIMUM = 65'536;
		const uint32_t *const now = indices.data();
		const uint32_t *const before = state.Indices.data();
		if (common - kept < PARALLEL_MINIMUM) {
			CompareIndices(now, before, kept, common, [this](uint32_t first, uint32_t count) {
				AddRange(first, count);
			});
		} else {
			const size_t chunkCount = (common - kept + COMPARE_GRAIN - 1) / COMPARE_GRAIN;
			if (Chunks.size() < chunkCount) Chunks.resize(chunkCount);
			parallel::Jobs::For(
				chunkCount,
				1,
				[&](size_t firstChunk, size_t lastChunk) {
					for (size_t chunk = firstChunk; chunk < lastChunk; chunk++) {
						const size_t begin = kept + chunk * COMPARE_GRAIN;
						std::vector<InstanceUploadRange> &ranges = Chunks[chunk].Ranges;
						ranges.clear();
						CompareIndices(
							now,
							before,
							begin,
							std::min(begin + COMPARE_GRAIN, common),
							[&ranges](uint32_t first, uint32_t count) { ranges.push_back({first, count}); }
						);
					}
				},
				2
			);
			for (const RangeScratch &chunk : std::span(Chunks).first(chunkCount))
				for (const InstanceUploadRange &range : chunk.Ranges)
					AddRange(range.First, range.Count);
		}
		if (indices.size() > common) {
			AddRange(static_cast<uint32_t>(common), static_cast<uint32_t>(indices.size() - common));
		}
	}

	void IndexResidency::Acknowledge() {
		VersionState &state = States[PendingVersion];
		if (state.Indices.size() < Pending.size()) {
			state.Indices.resize(Pending.size());
		}
		for (const InstanceUploadRange &range : Ranges) {
			std::copy_n(Pending.begin() + range.First, range.Count, state.Indices.begin() + range.First);
		}
		state.Indices.resize(Pending.size());
		state.Initialised = true;
		state.Standing = PendingStanding;
		state.Stamp = PendingStamp;
		Ranges.clear();
		Dirty = 0;
		Pending = {};
	}

	void IndexResidency::AddRange(uint32_t first, uint32_t count) {
		if (count == 0) {
			return;
		}
		if (!Ranges.empty() && Ranges.back().First + Ranges.back().Count == first) {
			Ranges.back().Count += count;
		} else {
			Ranges.push_back({first, count});
		}
		Dirty += count;
	}
}
