#include <engine/core/ThreadName.hpp>

#include <pthread.h>

namespace engine::core {
	void NameThread(const std::string &name) {
		(void)pthread_setname_np(name.c_str());
	}
}
