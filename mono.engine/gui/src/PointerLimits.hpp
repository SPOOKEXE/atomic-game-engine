#pragma once

#include <cstddef>

// Bounds on what sampling or capturing a displayed GUI frame may keep.
namespace engine::gui {
	namespace detail {
		inline constexpr size_t MAX_POINTER_ENTRY_TEXT_BYTES = 65536;
	}
	inline constexpr size_t MAX_POINTER_HITS = 4096;
	inline constexpr size_t MAX_POINTER_KEY_BYTES = 65536;
}
