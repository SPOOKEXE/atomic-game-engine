#pragma once

// mbedTLS made ready for this process: its locks and its cryptography.
//
// @tier L11 · shared

#include <string>

namespace engine::net::tls {

	// Starts the library, once for the process. Safe from any thread, and
	// called before anything else here touches mbedTLS.
	//
	// @return Why it could not start, or an empty string.
	const std::string &LibraryFailure();
}
