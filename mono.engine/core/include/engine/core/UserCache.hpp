#pragma once

// Where a program keeps what it can make again.
//
// @tier L0 · shared

#include <filesystem>
#include <string_view>

namespace engine::core {

	// The engine's own folder of that name under the user's cache folder. It is not made here.
	//
	// It holds nothing a person made, so anybody may empty it at any time. No content and no
	// script can write there.
	//
	// @param leaf The folder's name, such as "driver-shaders".
	// @return The folder, or an empty path where the system names no such place.
	std::filesystem::path UserCacheFolder(std::string_view leaf);
}
