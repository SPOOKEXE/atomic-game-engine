#pragma once

// The operating system's root certificates.
//
// @tier L11 · shared

#include <filesystem>
#include <mbedtls/x509_crt.h>
#include <span>
#include <string>

namespace engine::net::tls {

	// Adds the machine's root certificates to a chain.
	//
	// One root this build cannot read is skipped: a machine has a hundred, and
	// an odd one must not cost the others.
	//
	// @return Why there are none, or an empty string.
	std::string AddSystemRoots(mbedtls_x509_crt &chain);

	// The first bundle with a certificate in it, or everything in the first
	// directory that has one. This is how a Linux machine keeps its roots.
	std::string AddRootsFrom(
		mbedtls_x509_crt &chain,
		std::span<const std::filesystem::path> bundles,
		std::span<const std::filesystem::path> directories
	);

	// Adds every certificate of a PEM or DER file.
	//
	// @param strict Whether one unreadable certificate fails the file.
	// @return Why it failed, or an empty string.
	std::string AddFile(mbedtls_x509_crt &chain, const std::filesystem::path &file, bool strict);
}
