#pragma once

// Startup progress reported while the renderer compiles shaders and builds pipelines.

#include <cstdint>
#include <functional>
#include <string_view>

namespace engine::render {
	// Finished pipelines and the shader or pipeline being compiled. Total zero
	// denotes device setup and reading the shaders.
	struct StartupProgress {
		// Pipelines built, or refused by the device.
		size_t Completed = 0;
		// Planned pipelines, fixed once it is not zero.
		size_t Total = 0;
		// Current native operation, or of several at once the one begun first. Valid
		// only for the callback invocation.
		std::string_view ShaderName;
	};

	// Called on the Initialise owner thread. False cancels between native operations.
	using StartupProgressCallback = std::function<bool(const StartupProgress &)>;
}
