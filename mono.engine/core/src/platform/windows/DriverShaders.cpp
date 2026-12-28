#include <engine/core/DriverShaders.hpp>

namespace engine::core {

	// No driver of this system takes such a setting from a program.
	std::filesystem::path KeepDriverShaders() {
		return {};
	}
}
