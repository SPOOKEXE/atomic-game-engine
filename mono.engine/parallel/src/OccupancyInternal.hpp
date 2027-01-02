#pragma once

// What `Jobs` reports to the occupancy count. See `engine/parallel/Occupancy.hpp`.

#include <engine/core/Clock.hpp>
#include <engine/parallel/ThreadClock.hpp>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>

namespace engine::parallel::occupancy {
	extern std::atomic<bool> Tracking;

	inline bool On() {
		return Tracking.load(std::memory_order_relaxed);
	}

	// What one thread did in one dispatch.
	struct Share {
		uint64_t Busy = 0;
		uint64_t Stolen = 0;
		uint64_t LastEnd = 0;
		uint64_t LastStolen = 0;

		// Adds a range that ran between two clock readings.
		void Add(uint64_t started, uint64_t ended, uint64_t cpu) {
			const uint64_t wall = ended - started;
			LastStolen = wall > cpu ? wall - cpu : 0;
			LastEnd = ended;
			Busy += wall;
			Stolen += LastStolen;
		}
	};

	// One dispatch, filled by every thread in it before its last range retires.
	class Reading {
	  public:
		void Reset() {
			Total = {};
			Longest = 0;
			Participants = 0;
		}
		void Add(const Share &share);
		// Files the dispatch under its call site, on the thread that made it.
		void File(const std::function<void(size_t, size_t)> &body, uint64_t wall, uint64_t join);

	  private:
		std::mutex Guard;
		Share Total;
		uint64_t Longest = 0;
		uint32_t Participants = 0;
	};

	void FileInline(const std::function<void(size_t, size_t)> &body, uint64_t nanoseconds);
}
