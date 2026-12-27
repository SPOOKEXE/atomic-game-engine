#include <engine/core/OpenFiles.hpp>

namespace engine::core {

	// Handles have no such limit here.
	uint64_t RaiseOpenFileLimit() {
		return 0;
	}
}
