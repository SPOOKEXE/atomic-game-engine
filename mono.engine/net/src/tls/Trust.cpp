#include "Library.hpp"
#include "Roots.hpp"
#include "TrustData.hpp"

#include <engine/core/Log.hpp>

#include <array>
#include <utility>

namespace engine::net::tls {
	Trust::Data::Data() {
		mbedtls_x509_crt_init(&Added);
		mbedtls_x509_crt_init(&Roots);
		mbedtls_ssl_config_init(&Settings);
	}

	Trust::Data::~Data() {
		mbedtls_ssl_config_free(&Settings);
		mbedtls_x509_crt_free(&Roots);
		mbedtls_x509_crt_free(&Added);
	}

	const std::string &Trust::Data::Load() {
		std::call_once(Loaded, [this] {
			Failure = AddSystemRoots(Roots);
			for (const mbedtls_x509_crt *added = &Added; added != nullptr && added->raw.p != nullptr;
				 added = added->next) {
				if (mbedtls_x509_crt_parse_der(&Roots, added->raw.p, added->raw.len) == 0 &&
					!Failure.empty()) {
					ENGINE_WARN("{}, so only the added authorities are trusted", Failure);
					Failure.clear();
				}
			}
			if (!Failure.empty()) {
				return;
			}

			// The library refuses TLS below 1.2 in any case. Said here so that it
			// stays true when the library changes.
			static constexpr std::array<const char *, 2> PROTOCOLS{"http/1.1", nullptr};
			if (mbedtls_ssl_config_defaults(
					&Settings, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT
				) != 0 ||
				mbedtls_ssl_conf_alpn_protocols(&Settings, PROTOCOLS.data()) != 0) {
				Failure = "the TLS library refused its settings";
				return;
			}
			mbedtls_ssl_conf_min_tls_version(&Settings, MBEDTLS_SSL_VERSION_TLS1_2);
			mbedtls_ssl_conf_authmode(&Settings, MBEDTLS_SSL_VERIFY_REQUIRED);
			mbedtls_ssl_conf_ca_chain(&Settings, &Roots, nullptr);
		});
		return Failure;
	}

	Trust::Trust(std::unique_ptr<Data> held) : Held(std::move(held)) {}

	Trust::~Trust() = default;

	std::shared_ptr<const Trust>
	Trust::Make(std::span<const std::filesystem::path> files, std::string *error) {
		std::string failure = LibraryFailure();
		auto data = std::make_unique<Data>();
		for (const std::filesystem::path &file : files) {
			if (failure.empty()) {
				failure = AddFile(data->Added, file, true);
			}
		}
		if (!failure.empty()) {
			if (error != nullptr) {
				*error = std::move(failure);
			}
			return nullptr;
		}
		return std::shared_ptr<const Trust>(new Trust(std::move(data)));
	}
}
