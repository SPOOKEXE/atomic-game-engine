#include "../Pages.hpp"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

namespace engine::core::pages {

	std::byte *Keep(size_t bytes) {
		return static_cast<std::byte *>(VirtualAlloc(nullptr, bytes, MEM_RESERVE, PAGE_NOACCESS));
	}

	bool Fill(std::byte *at, size_t bytes) {
		return VirtualAlloc(at, bytes, MEM_COMMIT, PAGE_READWRITE) != nullptr;
	}

	void Release(std::byte *first, size_t) {
		VirtualFree(first, 0, MEM_RELEASE);
	}
}
