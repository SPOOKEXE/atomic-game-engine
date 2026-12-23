#include "Roots.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <fstream>
#include <iterator>
#include <memory>
#include <string_view>
#include <system_error>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
// clang-format off
#include <windows.h>
#include <wincrypt.h>
// clang-format on
#elif defined(__APPLE__)
#include <Security/Security.h>
#include <TargetConditionals.h>
#endif

namespace engine::net::tls {
	namespace {
		// A bundle is a few hundred kilobytes. More is the wrong file.
		constexpr uintmax_t MAXIMUM_FILE_BYTES = 16u * 1024u * 1024u;

#if defined(_WIN32) || defined(__APPLE__)
		bool IsEmpty(const mbedtls_x509_crt &chain) {
			return chain.raw.p == nullptr;
		}
#endif
	}

	std::string AddFile(mbedtls_x509_crt &chain, const std::filesystem::path &file, bool strict) {
		std::error_code failure;
		if (!std::filesystem::is_regular_file(file, failure)) {
			return "'" + file.string() + "' is not a file";
		}
		const uintmax_t size = std::filesystem::file_size(file, failure);
		if (failure || size > MAXIMUM_FILE_BYTES) {
			return "'" + file.string() + "' cannot be read, or is too large for a certificate";
		}
		std::ifstream input(file, std::ios::binary);
		std::vector<unsigned char> bytes{std::istreambuf_iterator<char>(input), {}};
		if (!input) {
			return "'" + file.string() + "' cannot be read";
		}
		// PEM is read as text and has to end in a zero that counts.
		constexpr std::string_view PEM = "-----BEGIN CERTIFICATE-----";
		if (std::search(bytes.begin(), bytes.end(), PEM.begin(), PEM.end()) != bytes.end()) {
			bytes.push_back(0);
		}
		const int result = mbedtls_x509_crt_parse(&chain, bytes.data(), bytes.size());
		if (result < 0 || (strict && result > 0)) {
			return "'" + file.string() + "' has no certificate, or one that cannot be read";
		}
		return {};
	}

	std::string AddRootsFrom(
		mbedtls_x509_crt &chain,
		std::span<const std::filesystem::path> bundles,
		std::span<const std::filesystem::path> directories
	) {
		for (const std::filesystem::path &bundle : bundles) {
			if (AddFile(chain, bundle, false).empty()) {
				return {};
			}
		}
		for (const std::filesystem::path &directory : directories) {
			std::error_code failure;
			bool found = false;
			for (std::filesystem::directory_iterator entry(directory, failure), end; !failure && entry != end;
				 entry.increment(failure)) {
				found = AddFile(chain, entry->path(), false).empty() || found;
			}
			if (found) {
				return {};
			}
		}
		return "this machine has no root certificates where they are usually kept";
	}

#if defined(_WIN32)
	namespace {
		struct CloseStore {
			void operator()(void *store) const {
				CertCloseStore(store, 0);
			}
		};
		using Store = std::unique_ptr<void, CloseStore>;

		// Whether Windows lets this root vouch for a server.
		bool IsForServers(PCCERT_CONTEXT certificate) {
			DWORD size = 0;
			if (!CertGetEnhancedKeyUsage(certificate, 0, nullptr, &size)) {
				return false;
			}
			// The buffer holds a structure with pointers into itself.
			std::vector<std::max_align_t> buffer(size / sizeof(std::max_align_t) + 1);
			auto *usage = reinterpret_cast<CERT_ENHKEY_USAGE *>(buffer.data());
			if (!CertGetEnhancedKeyUsage(certificate, 0, usage, &size)) {
				return false;
			}
			if (usage->cUsageIdentifier == 0) {
				// This code says every use is fine. Any other says none is.
				return GetLastError() == static_cast<DWORD>(CRYPT_E_NOT_FOUND);
			}
			for (DWORD index = 0; index < usage->cUsageIdentifier; index++) {
				if (std::string_view(usage->rgpszUsageIdentifier[index]) == szOID_PKIX_KP_SERVER_AUTH) {
					return true;
				}
			}
			return false;
		}
	}

	std::string AddSystemRoots(mbedtls_x509_crt &chain) {
		const Store roots(CertOpenSystemStoreW(0, L"ROOT"));
		if (roots == nullptr) {
			return "the Windows root certificate store could not be opened";
		}
		const Store refused(CertOpenSystemStoreW(0, L"Disallowed"));
		PCCERT_CONTEXT certificate = nullptr;
		// Each call frees the certificate it is given.
		while ((certificate = CertEnumCertificatesInStore(roots.get(), certificate)) != nullptr) {
			if ((certificate->dwCertEncodingType & X509_ASN_ENCODING) == 0 || !IsForServers(certificate)) {
				continue;
			}
			if (refused != nullptr) {
				const PCCERT_CONTEXT same = CertFindCertificateInStore(
					refused.get(), X509_ASN_ENCODING, 0, CERT_FIND_EXISTING, certificate, nullptr
				);
				if (same != nullptr) {
					CertFreeCertificateContext(same);
					continue;
				}
			}
			mbedtls_x509_crt_parse_der(&chain, certificate->pbCertEncoded, certificate->cbCertEncoded);
		}
		return IsEmpty(chain) ? "the Windows root certificate store has no usable certificate" : "";
	}
#elif defined(__APPLE__) && TARGET_OS_OSX
	std::string AddSystemRoots(mbedtls_x509_crt &chain) {
		CFArrayRef anchors = nullptr;
		if (SecTrustCopyAnchorCertificates(&anchors) != errSecSuccess || anchors == nullptr) {
			return "macOS did not give its root certificates";
		}
		for (CFIndex index = 0; index < CFArrayGetCount(anchors); index++) {
			auto *certificate =
				static_cast<SecCertificateRef>(const_cast<void *>(CFArrayGetValueAtIndex(anchors, index)));
			const CFDataRef der = SecCertificateCopyData(certificate);
			if (der != nullptr) {
				mbedtls_x509_crt_parse_der(
					&chain, CFDataGetBytePtr(der), static_cast<size_t>(CFDataGetLength(der))
				);
				CFRelease(der);
			}
		}
		CFRelease(anchors);
		return IsEmpty(chain) ? "macOS gave no usable root certificate" : "";
	}
#else
	std::string AddSystemRoots(mbedtls_x509_crt &chain) {
		// Debian and Arch, Fedora, openSUSE, RHEL's extracted store, then Alpine
		// and the BSDs.
		static const std::array<std::filesystem::path, 5> BUNDLES{
			"/etc/ssl/certs/ca-certificates.crt",
			"/etc/pki/tls/certs/ca-bundle.crt",
			"/etc/ssl/ca-bundle.pem",
			"/etc/pki/ca-trust/extracted/pem/tls-ca-bundle.pem",
			"/etc/ssl/cert.pem",
		};
		static const std::array<std::filesystem::path, 2> DIRECTORIES{
			"/etc/ssl/certs",
			"/etc/pki/tls/certs",
		};
		return AddRootsFrom(chain, BUNDLES, DIRECTORIES);
	}
#endif
}
