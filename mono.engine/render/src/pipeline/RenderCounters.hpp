#pragma once

// Where pass code reports stage work.
//
// `Count` adds to the `core::Metrics` counter of the same name and, while a
// frame is being recorded for the `render` hook family, to that frame's counts.
// The counts are found through a thread-local pointer, so a worker thread or a
// call outside a frame reports to `Metrics` only.

#include <engine/core/Metrics.hpp>
#include <engine/render/pipeline/PipelineRecords.hpp>

#include <array>
#include <cstdint>

namespace engine::render {

	// Work counted since some point, all boundaries together.
	struct RenderCounts {
		std::array<uint64_t, RENDER_COUNTER_COUNT> Values{};
		uint64_t UploadedBytes = 0;
		uint64_t DownloadedBytes = 0;

		uint64_t operator[](RenderCounter counter) const {
			return Values[static_cast<size_t>(counter)];
		}
	};

	// Copies the counters a record's boundary owns into it.
	//
	// @param levels Whether the levels among them were measured too.
	// @return Whether any of them is not zero.
	bool CopyCounts(const RenderCounts &from, RenderStageRecord &record, bool levels);

	namespace detail {
		inline constinit thread_local RenderCounts *ActiveCounts = nullptr;
	}

	// Sends this thread's counts to `counts` until it is destroyed.
	class CountScope {
	  public:
		explicit CountScope(RenderCounts *counts) : Previous(detail::ActiveCounts) {
			detail::ActiveCounts = counts;
		}
		~CountScope() {
			detail::ActiveCounts = Previous;
		}
		CountScope(const CountScope &) = delete;
		CountScope &operator=(const CountScope &) = delete;

	  private:
		RenderCounts *Previous;
	};

	// Reports an amount of stage work.
	inline void Count(RenderCounter counter, uint64_t amount) {
		core::Metrics::Count(Describe(counter), static_cast<double>(amount));
		if (RenderCounts *const counts = detail::ActiveCounts)
			counts->Values[static_cast<size_t>(counter)] += amount;
	}
}
