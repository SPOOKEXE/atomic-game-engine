#pragma once

// arch-waiver public-header: forward launcher API. `Launcher.hpp` uses these
// staged-program paths as part of its complete application contract.

// Where the programs this launcher can start actually are.
//
// `core::Paths::Sibling` finds them, in a build tree, in a shipped archive and as single
// files in one folder. There is deliberately no setting for it.
//
// A path a person configures is a path that goes stale the first time a build
// moves, and a launcher pointed at last week's client is the one bug this
// program must not have: it would start something, it would look like it
// worked, and the thing that ran would be the wrong build.
//
// **A missing program is an ordinary answer here, not a failure.** The `server`
// preset stages no client and the `cdn` preset stages neither, so a launcher
// built beside them has modes it cannot offer. It says so on the button rather
// than refusing to open.
//
// @tier L13 · client
// @since v0.18

#include <filesystem>

namespace launcher {

	// Whether that path is a file this process could run.
	//
	// @param program The path from `core::Paths::Sibling`.
	// @return `true` when it exists and is a regular file.
	bool ProgramPresent(const std::filesystem::path &program);
}
