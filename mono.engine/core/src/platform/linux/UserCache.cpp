#include <engine/core/UserCache.hpp>

#include <cstdlib>

namespace engine::core {

	std::filesystem::path UserCacheFolder(std::string_view leaf) {
		std::filesystem::path folder;
		// arch-waiver environment-read: the user's cache folder
		if (const char *cache = std::getenv("XDG_CACHE_HOME"); cache != nullptr && *cache != '\0')
			folder = cache;
		// arch-waiver environment-read: the user's home folder
		else if (const char *home = std::getenv("HOME"); home != nullptr && *home != '\0')
			folder = std::filesystem::path(home) / ".cache";
		else
			return {};
		return folder / "atomic-game-engine" / leaf;
	}
}
