#include <engine/core/UserCache.hpp>

#include <cstdlib>

namespace engine::core {

	std::filesystem::path UserCacheFolder(std::string_view leaf) {
		// arch-waiver environment-read: the user's home folder
		const char *home = std::getenv("HOME");
		if (home == nullptr || *home == '\0') return {};
		return std::filesystem::path(home) / "Library" / "Caches" / "atomic-game-engine" / leaf;
	}
}
