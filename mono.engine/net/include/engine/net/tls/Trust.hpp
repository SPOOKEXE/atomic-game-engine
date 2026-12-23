#pragma once

// Whose certificates a TLS client believes.
//
// The operating system's root certificates, and any the person running the
// program added by file. **There is no way here to turn checking off**: a client
// that may skip it will, on the machine where it matters.
//
// @tier L11 · shared

#include <filesystem>
#include <memory>
#include <span>
#include <string>

namespace engine::net::tls {

	// A set of trusted certificate authorities. Shared by every client of a
	// process and safe from any thread.
	//
	// The operating system's roots are read at the first connection and not
	// before, so a program that makes none pays nothing.
	//
	// @since v0.28
	class Trust {
	  public:
		// The certificates themselves, private to this module.
		struct Data;

		~Trust();

		Trust(const Trust &) = delete;
		Trust &operator=(const Trust &) = delete;

		// Reads the added files now, so a wrong path is an error at startup.
		//
		// @param files Certificate authorities to believe as well, in PEM or DER.
		// @param[out] error Why it failed. Optional.
		// @return The set, or null when a file has no certificate or one that
		//         cannot be read.
		static std::shared_ptr<const Trust>
		Make(std::span<const std::filesystem::path> files = {}, std::string *error = nullptr);

		// What the module's TLS client reads.
		Data &Inside() const {
			return *Held;
		}

	  private:
		explicit Trust(std::unique_ptr<Data> held);

		std::unique_ptr<Data> Held;
	};
}
