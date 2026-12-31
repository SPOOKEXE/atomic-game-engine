#include "../Pages.hpp"

#include <sys/mman.h>

namespace engine::core::pages {

	std::byte *Keep(size_t bytes) {
		int flags = MAP_PRIVATE | MAP_ANONYMOUS;
#if defined(MAP_NORESERVE)
		flags |= MAP_NORESERVE;
#endif
		void *const first = mmap(nullptr, bytes, PROT_NONE, flags, -1, 0);
		return first == MAP_FAILED ? nullptr : static_cast<std::byte *>(first);
	}

	bool Fill(std::byte *at, size_t bytes) {
		return mprotect(at, bytes, PROT_READ | PROT_WRITE) == 0;
	}

	void Release(std::byte *first, size_t bytes) {
		munmap(first, bytes);
	}
}
