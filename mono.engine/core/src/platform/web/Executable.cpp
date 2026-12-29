#include "../Executable.hpp"

namespace engine::core::platform {

	std::filesystem::path ExecutablePath() {
		// Where mono.browserclient puts the files it packs, laid out as a build stages them.
		return "/atomic/client/client";
	}

	std::string_view ProgramSuffix() {
		return {};
	}
}
