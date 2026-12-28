#include <engine/core/DriverShaders.hpp>

#include <cstdlib>
#include <string>
#include <system_error>

namespace engine::core {

	std::filesystem::path KeepDriverShaders() {
		// The names are in the driver's README, "Specifying OpenGL Environment Variable
		// Settings", and hold for its Vulkan half too.
		constexpr const char *FOLDER = "__GL_SHADER_DISK_CACHE_PATH";
		// arch-waiver environment-read: a setting of the driver, not of the engine
		if (const char *chosen = std::getenv(FOLDER); chosen != nullptr && *chosen != '\0') return {};

		std::filesystem::path folder;
		// arch-waiver environment-read: the user's cache folder
		if (const char *cache = std::getenv("XDG_CACHE_HOME"); cache != nullptr && *cache != '\0')
			folder = cache;
		// arch-waiver environment-read: the user's home folder
		else if (const char *home = std::getenv("HOME"); home != nullptr && *home != '\0')
			folder = std::filesystem::path(home) / ".cache";
		else
			return {};
		folder = folder / "atomic-game-engine" / "driver-shaders";
		// The driver makes its own folders in this one, and not this one.
		std::error_code failure;
		std::filesystem::create_directories(folder, failure);
		if (failure) return {};
		setenv(FOLDER, folder.c_str(), 1);
		setenv("__GL_SHADER_DISK_CACHE_SIZE", std::to_string(DRIVER_SHADER_BYTES).c_str(), 0);
		return folder;
	}
}
