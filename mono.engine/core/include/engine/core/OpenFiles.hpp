#pragma once

// How many files this process may have open at once.
//
//     engine::core::RaiseOpenFileLimit();
//
// Files, sockets and pipes count, and so do things a driver opens on its own: NVIDIA's
// Linux driver keeps one for every fence, and PipeWire several for every stream. A shell
// often starts a program with 1024, though the system would allow it far more.
//
// @tier L0 · shared

#include <cstdint>

namespace engine::core {

	// Asks for as many files as the system lets this process have, up to a number no
	// program here comes near. Call it first in `main`, before a library opens any.
	//
	// A child process gets the same limit.
	//
	// @return How many are allowed now, or 0 where the platform sets no such limit.
	uint64_t RaiseOpenFileLimit();
}
