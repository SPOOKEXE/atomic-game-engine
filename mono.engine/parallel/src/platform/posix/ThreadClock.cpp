#include "../../ThreadClock.hpp"

#include <ctime>

namespace engine::parallel::platform {
	uint64_t ThreadCpuNanoseconds() {
		timespec time{};
		if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &time) != 0) return 0;
		return static_cast<uint64_t>(time.tv_sec) * 1'000'000'000u + static_cast<uint64_t>(time.tv_nsec);
	}
}
