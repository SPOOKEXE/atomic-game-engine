#include <engine/parallel/ThreadClock.hpp>

// Windows.h defines min and max as macros without this.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace engine::parallel {
	// Counted in scheduler ticks here, so a short range reads zero or a whole one.
	uint64_t ThreadCpuNanoseconds() {
		FILETIME created{}, exited{}, kernel{}, user{};
		if (!GetThreadTimes(GetCurrentThread(), &created, &exited, &kernel, &user)) return 0;
		const auto ticks = [](const FILETIME &time) {
			return (static_cast<uint64_t>(time.dwHighDateTime) << 32) | time.dwLowDateTime;
		};
		return (ticks(kernel) + ticks(user)) * 100u;
	}
}
