#pragma once

#include <cstddef>

// Addresses that get their memory later.
//
// @tier L0 · shared

namespace engine::core::pages {

	// Keeps `bytes` of addresses, or null where the system has no such thing or refuses.
	std::byte *Keep(size_t bytes);

	// Puts memory behind part of them. False when there is none.
	bool Fill(std::byte *at, size_t bytes);

	void Release(std::byte *first, size_t bytes);
}
