#pragma once

// The certificate a server shows a web page.
//
// A browser accepts a server without a name or an authority when the page names the hash of its
// certificate. It then asks that the certificate live at most two weeks and hold a P-256 key, so the
// Ed25519 identity every other client pins cannot be used.
//
// Both the key and the certificate follow from the identity seed and the week, and nothing in them is
// random. So a server that starts again shows the same one, and a link that holds its hash stays good.
//
// It carries no trust of its own. What a page and a server say is inside this engine's own handshake,
// which proves the identity key; this certificate only lets the browser open the way to it.
//
// @tier L11 · shared

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace engine::net::quic {

	// One certificate and the key that signs for it.
	//
	// @since v0.30
	class PageCertificate {
	  public:
		// How long one certificate is the one shown. The next takes its place then.
		static constexpr int64_t PERIOD_SECONDS = 7 * 86400;

		// The certificate that `seed` shows at a moment.
		//
		// It is good from a day before its period until five days after, so a page whose clock is a
		// little wrong still accepts it. The next one is `Make(seed, unixSeconds + PERIOD_SECONDS)`.
		//
		// @param seed        The server's identity seed.
		// @param unixSeconds The time, in seconds since 1970.
		// @return The certificate, or null for a seed of the wrong size or a time outside 1970 to 9999.
		static std::shared_ptr<const PageCertificate>
		Make(std::span<const std::byte> seed, int64_t unixSeconds);

		// Wipes the key.
		~PageCertificate();

		PageCertificate(const PageCertificate &) = delete;
		PageCertificate &operator=(const PageCertificate &) = delete;

		// The certificate as X.509 DER.
		std::span<const std::byte> Bytes() const {
			return Encoded;
		}

		// The SHA-256 of `Bytes`: what a page passes as `serverCertificateHashes`.
		const std::array<std::byte, 32> &Hash() const {
			return Digested;
		}

		// When the certificate that follows is shown, in seconds since 1970.
		int64_t ShownUntil() const {
			return Until;
		}

		// Signs with ECDSA over P-256 and SHA-256.
		//
		// @return The signature as DER.
		std::vector<std::byte> Sign(std::span<const std::byte> content) const;

		// Whether `signature` is this key's over `content`.
		bool Verifies(std::span<const std::byte> content, std::span<const std::byte> signature) const;

	  private:
		PageCertificate() = default;

		std::array<std::byte, 32> Secret{};
		// The public point, uncompressed: 4, then X and Y.
		std::array<std::byte, 65> Point{};
		std::vector<std::byte> Encoded;
		std::array<std::byte, 32> Digested{};
		int64_t Until = 0;
	};
}
