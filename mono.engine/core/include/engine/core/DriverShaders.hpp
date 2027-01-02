#pragma once

// Where the graphics driver keeps the shaders it has compiled.
//
//     engine::core::KeepDriverShaders();
//
// A driver compiles every pipeline once and keeps the result on disk. NVIDIA's Linux
// driver has one such store of limited size for all programs, and wipes what goes over, so
// a few games later a world pays for its pipelines again: tens of seconds of a black
// picture instead of one. A store of our own is emptied by nobody else.
//
// @tier L0 · shared

#include <cstdint>
#include <filesystem>

namespace engine::core {

	// How large the store may become.
	inline constexpr uint64_t DRIVER_SHADER_BYTES = uint64_t(4) << 30;

	// Gives this process and its children a store under the user's cache folder. Call it
	// first in `main`: the driver reads the setting when it is loaded, and setting it is
	// not safe beside other threads. A store the user chose is left alone.
	//
	// @return The folder, or an empty path where nothing was changed.
	std::filesystem::path KeepDriverShaders();
}
