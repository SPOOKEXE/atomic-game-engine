#pragma once

// Download verification and safe extraction.
//
// An archive is untrusted input even when it came from a release: it is
// checked against its published SHA-256 before anything is extracted, and
// extraction refuses absolute paths, `..` traversal and links, so a bad
// archive cannot write outside the component folder it was asked to fill.
//
// Zip is read with miniz; `.tar.gz` is gunzipped through miniz's raw
// deflate and read as tar blocks. Both go to disk as they are read, because a
// component unpacks to half a gigabyte. No system `tar` or `unzip` is
// invoked, which is what keeps the installer one binary on every platform.
//
// @tier L13 · client
// @since v0.29

#include <filesystem>
#include <string>

namespace installer {

	// The lowercase hex SHA-256 of a file, or empty on failure.
	bool Sha256File(const std::filesystem::path &path, std::string &hex, std::string &error);

	// Whether a file's SHA-256 matches `expected` (any case).
	bool VerifySha256(const std::filesystem::path &path, const std::string &expected, std::string &error);

	// Extract a `.zip` or `.tar.gz` archive into `dest`, refusing any
	// member that would land outside it. A file a `.tar.gz` marks as a program
	// is one afterwards.
	bool ExtractArchive(
		const std::filesystem::path &archive, const std::filesystem::path &dest, std::string &error
	);
}
