#include "../Pages.hpp"

namespace engine::core::pages {

	// The memory of a page is one block that has no holes.
	std::byte *Keep(size_t) {
		return nullptr;
	}

	bool Fill(std::byte *, size_t) {
		return false;
	}

	void Release(std::byte *, size_t) {}
}
