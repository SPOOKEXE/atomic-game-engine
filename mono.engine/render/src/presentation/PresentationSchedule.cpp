#include <engine/render/presentation/PresentationSchedule.hpp>

#include <algorithm>

namespace engine::render {

	void PresentationSchedule::SetRate(uint32_t framesPerSecond) {
		FramesPerSecond = framesPerSecond;
		Period = framesPerSecond == 0
					 ? Clock::duration{}
					 : std::chrono::duration_cast<Clock::duration>(
						   std::chrono::duration<double>(1.0 / static_cast<double>(framesPerSecond))
					   );
		if (framesPerSecond > 0 && Period <= Clock::duration{}) {
			Period = Clock::duration{1};
		}
		Next = {};
		Started = false;
	}

	bool PresentationSchedule::Due(TimePoint now) {
		if (FramesPerSecond == 0) {
			return true;
		}
		if (!Started) {
			Next = now;
			Started = true;
		}
		return now >= Next;
	}

	void PresentationSchedule::Consume(TimePoint now) {
		if (FramesPerSecond == 0) {
			return;
		}
		if (!Started) {
			Next = now;
			Started = true;
		}

		// From the old deadline and not from now, so a sleep that ran a little long is
		// made up for and the rate is held. A frame that took longer than the interval
		// is followed at once and the count goes on from there. Nothing here waits for a
		// display, so holding such a frame back for a later deadline would halve the rate,
		// and keeping the missed deadlines would replay them in a burst.
		Next = std::max(Next + Period, now);
	}

	PresentationSchedule::Clock::duration PresentationSchedule::Remaining(TimePoint now) const {
		if (FramesPerSecond == 0 || !Started || now >= Next) {
			return Clock::duration{};
		}
		return Next - now;
	}
}
