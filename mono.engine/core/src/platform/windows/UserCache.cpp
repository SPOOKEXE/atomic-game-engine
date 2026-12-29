#include <engine/core/UserCache.hpp>

#include <cstdlib>

namespace engine::core {

	std::filesystem::path UserCacheFolder(std::string_view leaf) {
		// arch-waiver environment-read: the user's own data on this machine
		const wchar_t *local = _wgetenv(L"LOCALAPPDATA");
		if (local == nullptr || *local == L'\0') return {};
		return std::filesystem::path(local) / "atomic-game-engine" / "cache" / leaf;
	}
}
