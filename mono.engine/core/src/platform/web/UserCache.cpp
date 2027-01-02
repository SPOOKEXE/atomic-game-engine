#include <engine/core/UserCache.hpp>

namespace engine::core {

	// The page's files are in memory and end with it.
	std::filesystem::path UserCacheFolder(std::string_view leaf) {
		return std::filesystem::path("/tmp/atomic-game-engine") / leaf;
	}
}
