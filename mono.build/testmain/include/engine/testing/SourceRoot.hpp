#pragma once

// Where the checkout is, for a test or benchmark that reads a checked-in file.

#include <filesystem>

namespace engine::testing {

	// The absolute path of the repository root this binary was built from.
	//
	// **A function, not a macro on every test's command line.** ccache hashes a
	// define, so `-DMONO_SOURCE_ROOT="/home/..."` on each test gave every
	// checkout its own copy of every test object. Only `SourceRoot.cpp` is
	// compiled with the path. `__FILE__` cannot replace it: objects carry
	// paths relative to the root (see `-ffile-prefix-map` in CMakeLists.txt).
	const std::filesystem::path &SourceRoot();

}
