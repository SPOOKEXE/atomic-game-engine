#pragma once

#include <cstdlib>

namespace engine::bake::testing {

	// The builders run without Catch in a fuzz target, and a file they cannot
	// write is a mistake in the builder.
	inline void Need(bool holds) {
		if (!holds) std::abort();
	}
}
