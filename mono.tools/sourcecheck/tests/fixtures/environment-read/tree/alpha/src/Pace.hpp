#pragma once

#include <cstdlib>

namespace alpha {
	inline bool Paced() {
		return std::getenv("ALPHA_PACE") != nullptr;
	}
}
