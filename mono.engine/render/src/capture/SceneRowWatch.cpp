#include "capture/SceneRowWatch.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/parallel/Jobs.hpp>

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <type_traits>

namespace engine::render {
	namespace {
		constexpr size_t RANGE_ROWS = 1024;
		constexpr size_t PARALLEL_RANGES = 4;

		// Where a row is and how big: the head of it that a moving thing changes.
		constexpr size_t PLACE_BYTES = sizeof(core::CFrame) + sizeof(core::Vector3);
		static_assert(std::is_trivially_copyable_v<scene::DrawInstance>);
		static_assert(offsetof(scene::DrawInstance, Frame) == 0);
		static_assert(offsetof(scene::DrawInstance, HalfExtent) == sizeof(core::CFrame));
		static_assert(offsetof(scene::DrawInstance, Tint) == PLACE_BYTES);
	}

	void SceneRowWatch::Forget() {
		Ready = false;
		PromisedRows = nullptr;
		PromisedRevision = 0;
		Resting = 0;
	}

	const SceneRowWatch::Changes &
	SceneRowWatch::Observe(std::span<const scene::DrawInstance> rows, uint64_t revision) {
		ENGINE_PROFILE_CAT("watch scene rows", core::ProfileCategory::Render);
		Result = {};
		ChangedRows.clear();
		if (rows.size() > MAXIMUM_ROWS) {
			Forget();
			Last = {};
			return Result;
		}
		if (Resting > 0) {
			// Nothing is kept meanwhile, so the frame after the rest can only be a new start.
			--Resting;
			Ready = false;
			return Result;
		}

		const bool comparable = Ready && Last.size() == rows.size();
		const bool promised =
			comparable && revision != 0 && revision == PromisedRevision && rows.data() == PromisedRows;
		PromisedRows = rows.data();
		PromisedRevision = revision;
		if (promised) {
			Result.Known = true;
			return Result;
		}

		Last.resize(rows.size());
		const size_t ranges = (rows.size() + RANGE_ROWS - 1) / RANGE_ROWS;
		if (Ranges.size() < ranges) Ranges.resize(ranges);
		const scene::DrawInstance *const now = rows.data();
		scene::DrawInstance *const before = Last.data();
		parallel::Jobs::For(
			ranges,
			1,
			[&](size_t firstRange, size_t endRange) {
				for (size_t at = firstRange; at < endRange; at++) {
					Range &range = Ranges[at];
					range.Changed.clear();
					range.PlacedOnly = true;
					const size_t begin = at * RANGE_ROWS;
					const size_t end = std::min(rows.size(), begin + RANGE_ROWS);
					if (!comparable) {
						std::memcpy(before + begin, now + begin, (end - begin) * sizeof(scene::DrawInstance));
						continue;
					}
					for (size_t index = begin; index < end; index++) {
						const auto *const old = reinterpret_cast<const std::byte *>(before + index);
						const auto *const fresh = reinterpret_cast<const std::byte *>(now + index);
						if (std::memcmp(old, fresh, sizeof(scene::DrawInstance)) == 0) continue;
						range.PlacedOnly = range.PlacedOnly && std::memcmp(
																   old + PLACE_BYTES,
																   fresh + PLACE_BYTES,
																   sizeof(scene::DrawInstance) - PLACE_BYTES
															   ) == 0;
						before[index] = now[index];
						range.Changed.push_back(static_cast<uint32_t>(index));
					}
				}
			},
			PARALLEL_RANGES
		);
		Ready = true;
		if (!comparable) return Result;

		for (size_t at = 0; at < ranges; at++) {
			const Range &range = Ranges[at];
			ChangedRows.insert(ChangedRows.end(), range.Changed.begin(), range.Changed.end());
			Result.PlacedOnly = Result.PlacedOnly && range.PlacedOnly;
		}
		Result.Known = true;
		Result.Rows = ChangedRows;
		if (ChangedRows.size() * BUSY_SHARE > rows.size() && rows.size() >= RANGE_ROWS) {
			Resting = REST_FRAMES;
			Ready = false;
		}
		return Result;
	}
}
