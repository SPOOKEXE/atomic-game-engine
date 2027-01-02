#pragma once

// What the operating system calls a thread of the engine.
//
// Without one, every thread of a program has the program's name in `top`, in a debugger and on
// the dashboard's page.
//
// @tier L0 · shared

#include <string>

namespace engine::core {
	// Names the calling thread. Linux keeps the first 15 bytes. Does nothing on a platform other
	// than Linux and macOS.
	//
	// Not for the main thread, whose name on Linux is also that of the process.
	//
	// @since v0.28
	void NameThread(const std::string &name);
}
