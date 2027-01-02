#include <engine/core/OpenFiles.hpp>

#include <algorithm>
#include <sys/resource.h>

namespace engine::core {

	uint64_t RaiseOpenFileLimit() {
		rlimit limit{};
		if (getrlimit(RLIMIT_NOFILE, &limit) != 0) return 0;
		// Some programs walk every number up to the limit when they start, and a child
		// inherits it, so it stays far below what a container may allow. The second one is
		// the most macOS accepts, where the hard limit reads as none at all.
		for (const rlim_t wanted : {rlim_t{65536}, rlim_t{10240}}) {
			rlimit raised = limit;
			raised.rlim_cur = std::min(wanted, limit.rlim_max);
			if (raised.rlim_cur <= limit.rlim_cur) break;
			if (setrlimit(RLIMIT_NOFILE, &raised) == 0) return raised.rlim_cur;
		}
		return limit.rlim_cur;
	}
}
