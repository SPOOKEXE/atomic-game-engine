#include "presentation/FramePace.hpp"

#include "RenderSettings.hpp"

#include <engine/core/Config.hpp>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <thread>

namespace engine::render {
	namespace {
		constexpr int64_t MOST_RATE = 100'000;
		// The longest a frame is followed by nothing.
		constexpr std::chrono::milliseconds LONGEST_REST{50};

		// What every paced renderer of the process drew, told when it ends.
		struct PaceTally {
			uint32_t Rate = 0;
			std::atomic<uint64_t> Frames{0}, Rested{0};
			std::atomic<double> Longest{0.0};
			~PaceTally() {
				if (Frames == 0) return;
				std::fprintf(
					stderr,
					"frame pace: %llu frames at up to %u a second, %.1f s of rest, longest on the device "
					"%.2f ms\n",
					static_cast<unsigned long long>(Frames.load()),
					Rate,
					double(Rested.load()) / 1e9,
					Longest.load()
				);
			}
		};
		PaceTally &Tally() {
			static PaceTally tally;
			return tally;
		}
	}

	FramePace::FramePace() {
		const int64_t asked = core::Config::Read(settings::FRAME_RATE).Integer;
		if (asked < 0) return;
		const uint32_t rate = uint32_t(std::min(asked, MOST_RATE));
		NoPace = rate == 0;
		Schedule.SetRate(rate);
		if (rate > 0) Tally().Rate = rate;
	}

	bool FramePace::Long(Duration waited) const {
		return Active() && waited * Schedule.Rate() > std::chrono::seconds(1);
	}

	void FramePace::Rest(Duration waited) {
		if (!Active()) return;
		using Clock = PresentationSchedule::Clock;
		const Clock::time_point from = Clock::now();
		Duration rest = Schedule.Remaining(from);
		if (Long(waited)) rest = std::max(rest, std::min<Duration>(waited / 4, LONGEST_REST));
		if (rest > Duration{}) std::this_thread::sleep_for(rest);
		const Clock::time_point now = Clock::now();
		if (Schedule.Due(now)) Schedule.Consume(now);
		++Tally().Frames;
		Tally().Rested += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(now - from).count());
	}

	void FramePace::Took(double milliseconds) const {
		if (!Active()) return;
		std::atomic<double> &longest = Tally().Longest;
		for (double held = longest;
			 milliseconds > held && !longest.compare_exchange_weak(held, milliseconds);) {}
	}
}
