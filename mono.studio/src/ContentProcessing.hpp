#pragma once

// The Content Processing panel: what processing each asset cost, over time.
//
// It reads this Studio's own work log, or that of an origin that shares its own
// at `/work`. Closed, or behind another tab, it reads and asks for nothing.

#include "WorkTimeline.hpp"

#include <engine/delivery/Source.hpp>
#include <engine/net/http/Client.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace studio {

	// How an origin last answered.
	enum class RemoteWorkState : uint8_t {
		// Asked, and no answer yet.
		Asking,
		Reading,
		// The source has no key in Preferences, so it was not asked.
		NoKey,
		// The location is not an address this can reach.
		BadAddress,
		Unreachable,
		// It does not share its work. An origin says the same about a route that
		// is switched off and about one it does not have.
		NotShared,
		// The key is not the origin's.
		Refused,
		// It answered something that is not a page this reads.
		Unreadable,
	};

	// One short sentence for a person, saying what to do about it.
	const char *Describe(RemoteWorkState state);

	// Asks one origin for its work, a page at a time, without ever waiting.
	class RemoteWork {
	  public:
		// How long after an answer it asks again, and how long it waits for one.
		static constexpr uint64_t INTERVAL_NANOSECONDS = 1'000'000'000;
		static constexpr uint64_t TIMEOUT_NANOSECONDS = 5'000'000'000;

		// Drives the request in flight, or starts one that is due.
		//
		// @param now This machine's `Clock::Nanoseconds`.
		void Poll(const engine::delivery::Source &source, uint64_t now, WorkHistory &history);

		RemoteWorkState State() const {
			return Answered;
		}

		// The origin's clock now: what it last said, and the time since.
		uint64_t ClockAt(uint64_t now, const WorkHistory &history) const;

	  private:
		// Ends a request and says when the next is due.
		void Settle(RemoteWorkState state, uint64_t now, uint64_t wait);

		std::unique_ptr<engine::net::http::Client> Fetcher;
		engine::net::http::FetchId Asked;
		uint64_t AskedAt = 0;
		uint64_t DueAt = 0;
		uint64_t ReadAt = 0;
		RemoteWorkState Answered = RemoteWorkState::Asking;
	};

	// What the panel keeps between frames.
	struct ContentProcessingPanel {
		// The origin that is read, by its place and key, or empty for this Studio.
		// Not by its name alone: an edited source is another source.
		std::string Reading;
		// Which of `WINDOWS`.
		size_t Window = 1;
		WorkHistory History;
		RemoteWork Remote;
		WorkPin Pin;

		// What was worked out last, and from what. A column lasts long beside a
		// frame, so most frames draw these again.
		struct Worked {
			uint64_t Revision = UINT64_MAX;
			WorkAxis Axis;
			WorkSeries Series;
		} Drawn;
		struct {
			uint64_t Revision = UINT64_MAX;
			size_t Running = 0;
			WorkMoment Moment;
			std::vector<WorkRow> Rows;
		} Shown;
	};
}
