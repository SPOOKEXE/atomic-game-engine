#include <engine/core/ThreadName.hpp>

#include <cstddef>
#include <pthread.h>

namespace engine::core {
	void NameThread(const std::string &name) {
		// The system refuses a longer name instead of cutting it.
		constexpr size_t LONGEST = 15;
		(void)pthread_setname_np(pthread_self(), name.substr(0, LONGEST).c_str());
	}
}
