#pragma once

// What a `Trust` holds, for the one TLS client that reads it.
//
// @tier L11 · shared

#include <engine/net/tls/Trust.hpp>

#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#include <mutex>
#include <string>

namespace engine::net::tls {

	// The chain and the client configuration over it. Read-only once `Load` has
	// returned, which is what lets several workers share it.
	struct Trust::Data {
		Data();
		~Data();

		Data(const Data &) = delete;
		Data &operator=(const Data &) = delete;

		// Reads the system's roots, the first time.
		//
		// @return Why nobody can be trusted, or an empty string.
		const std::string &Load();

		mbedtls_x509_crt Added;
		mbedtls_x509_crt Roots;
		mbedtls_ssl_config Settings;

	  private:
		std::once_flag Loaded;
		std::string Failure;
	};
}
