#pragma once

#include <cstdlib>

namespace alpha {
	inline const char *Home() {
		// arch-waiver environment-read: the user's home folder
		return std::getenv("HOME");
	}
}
