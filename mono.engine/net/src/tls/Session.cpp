#include "Session.hpp"

#include "Library.hpp"
#include "TrustData.hpp"

#include <algorithm>
#include <asio/ip/address.hpp>
#include <cstdio>
#include <cstring>
#include <mbedtls/x509.h>
#include <system_error>
#include <utility>

namespace engine::net::tls {
	Session::Session(std::shared_ptr<const Trust> trust, const std::string &host)
		: Trusted(std::move(trust)) {
		mbedtls_ssl_init(&Context);
		if (Trusted == nullptr) {
			Failure = "no certificate authorities were set";
			return;
		}
		Failure = LibraryFailure();
		if (Failure.empty()) {
			Failure = Trusted->Inside().Load();
		}
		if (!Failure.empty()) {
			return;
		}

		std::error_code notAnAddress;
		const asio::ip::address address = asio::ip::make_address(host, notAnAddress);
		if (!notAnAddress) {
			if (address.is_v4()) {
				const auto bytes = address.to_v4().to_bytes();
				Address.emplace(bytes.begin(), bytes.end());
			} else {
				const auto bytes = address.to_v6().to_bytes();
				Address.emplace(bytes.begin(), bytes.end());
			}
		}
		// A trailing dot is DNS's way to write a full name and no certificate has
		// it.
		std::string name = host;
		if (name.ends_with('.')) {
			name.pop_back();
		}
		if (mbedtls_ssl_setup(&Context, &Trusted->Inside().Settings) != 0 ||
			mbedtls_ssl_set_hostname(&Context, Address ? nullptr : name.c_str()) != 0) {
			Failure = "the TLS library is out of memory";
			return;
		}
		mbedtls_ssl_set_verify(&Context, CheckMore, this);
		mbedtls_ssl_set_bio(&Context, this, SendBytes, ReceiveBytes, nullptr);
	}

	Session::~Session() {
		mbedtls_ssl_free(&Context);
	}

	int Session::SendBytes(void *self, const unsigned char *bytes, size_t count) {
		const auto view = std::as_bytes(std::span(bytes, count));
		auto &outgoing = static_cast<Session *>(self)->Outgoing;
		outgoing.insert(outgoing.end(), view.begin(), view.end());
		return static_cast<int>(count);
	}

	int Session::ReceiveBytes(void *self, unsigned char *into, size_t count) {
		Session &session = *static_cast<Session *>(self);
		const size_t bytes = std::min(count, session.Incoming.size() - session.Consumed);
		if (bytes == 0) {
			return session.Ended ? 0 : MBEDTLS_ERR_SSL_WANT_READ;
		}
		std::memcpy(into, session.Incoming.data() + session.Consumed, bytes);
		session.Consumed += bytes;
		if (session.Consumed == session.Incoming.size()) {
			session.Incoming.clear();
			session.Consumed = 0;
		}
		return static_cast<int>(bytes);
	}

	int Session::CheckMore(void *self, mbedtls_x509_crt *certificate, int depth, uint32_t *flags) {
		if (depth != 0) {
			// An authority may be trusted for some names only. The library refuses
			// that limit when it is marked critical and passes over it otherwise,
			// so here it is refused either way. This looks for its identifier.
			constexpr std::array<unsigned char, 5> LIMIT{0x06, 0x03, 0x55, 0x1D, 0x1E};
			const std::span extensions(certificate->v3_ext.p, certificate->v3_ext.len);
			if (!std::ranges::search(extensions, LIMIT).empty()) {
				*flags |= MBEDTLS_X509_BADCERT_OTHER;
			}
			return 0;
		}
		const bool isNamed = mbedtls_x509_crt_has_ext_type(certificate, MBEDTLS_X509_EXT_SUBJECT_ALT_NAME);
		const auto &wanted = static_cast<Session *>(self)->Address;
		if (!wanted) {
			// The library compares a name, and falls back on the common name.
			*flags |= isNamed ? 0 : MBEDTLS_X509_BADCERT_CN_MISMATCH;
			return 0;
		}
		// Without a host name the library checks none.
		if (isNamed) {
			for (const mbedtls_x509_sequence *name = &certificate->subject_alt_names; name != nullptr;
				 name = name->next) {
				if ((name->buf.tag & MBEDTLS_ASN1_TAG_VALUE_MASK) == MBEDTLS_X509_SAN_IP_ADDRESS &&
					std::ranges::equal(std::span(name->buf.p, name->buf.len), *wanted)) {
					return 0;
				}
			}
		}
		*flags |= MBEDTLS_X509_BADCERT_CN_MISMATCH;
		return 0;
	}

	Progress Session::Handshake() {
		if (!Failure.empty()) {
			return Progress::Failed;
		}
		int result = 0;
		do {
			result = mbedtls_ssl_handshake(&Context);
			// See `Read`: a skipped alert asks for more with the next record here.
		} while (result == MBEDTLS_ERR_SSL_WANT_READ && !Incoming.empty());
		return Judge(result);
	}

	Progress Session::Read(std::span<std::byte> into, size_t &bytes) {
		bytes = 0;
		if (!Failure.empty()) {
			return Progress::Failed;
		}
		while (true) {
			const int result =
				mbedtls_ssl_read(&Context, reinterpret_cast<unsigned char *>(into.data()), into.size());
			if (result > 0) {
				bytes = static_cast<size_t>(result);
				return Progress::Done;
			}
			// The library also asks for more after an alert it skipped, with the
			// next record already here.
			if (result == MBEDTLS_ERR_SSL_WANT_READ && !Incoming.empty()) {
				continue;
			}
			return Judge(result == 0 ? MBEDTLS_ERR_SSL_CONN_EOF : result);
		}
	}

	Progress Session::Write(std::span<const std::byte> bytes) {
		if (!Failure.empty()) {
			return Progress::Failed;
		}
		while (!bytes.empty()) {
			const int result = mbedtls_ssl_write(
				&Context, reinterpret_cast<const unsigned char *>(bytes.data()), bytes.size()
			);
			if (result <= 0) {
				return Judge(result == 0 ? MBEDTLS_ERR_SSL_INTERNAL_ERROR : result);
			}
			bytes = bytes.subspan(static_cast<size_t>(result));
		}
		return Progress::Done;
	}

	void Session::SayGoodbye() {
		if (Failure.empty()) {
			mbedtls_ssl_close_notify(&Context);
		}
	}

	void Session::Feed(std::span<const std::byte> bytes) {
		Incoming.insert(Incoming.end(), bytes.begin(), bytes.end());
	}

	void Session::FeedEnd() {
		Ended = true;
	}

	std::vector<std::byte> Session::TakeOutput() {
		return std::exchange(Outgoing, {});
	}

	Progress Session::Judge(int result) {
		switch (result) {
		case 0:
			return Progress::Done;
		case MBEDTLS_ERR_SSL_WANT_READ:
			return Progress::NeedInput;
		case MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY:
			if (mbedtls_ssl_is_handshake_over(&Context)) {
				return Progress::Closed;
			}
			break;
		case MBEDTLS_ERR_SSL_CONN_EOF:
			if (mbedtls_ssl_is_handshake_over(&Context)) {
				return Progress::Cut;
			}
			break;
		default:
			break;
		}
		Failure = Explain(result);
		return Progress::Failed;
	}

	std::string Session::Explain(int result) const {
		// Which rule a certificate broke, the one a person can act on first.
		constexpr std::array<std::pair<uint32_t, const char *>, 8> RULES{{
			{MBEDTLS_X509_BADCERT_MISSING, "the server sent no certificate"},
			{MBEDTLS_X509_BADCERT_EXPIRED, "the server's certificate has expired"},
			{MBEDTLS_X509_BADCERT_FUTURE, "the server's certificate is not valid yet"},
			{MBEDTLS_X509_BADCERT_CN_MISMATCH, "the server's certificate is for another host"},
			{MBEDTLS_X509_BADCERT_BAD_MD | MBEDTLS_X509_BADCERT_BAD_PK | MBEDTLS_X509_BADCERT_BAD_KEY,
			 "the server's certificate uses a signature or key that is too weak"},
			{MBEDTLS_X509_BADCERT_KEY_USAGE | MBEDTLS_X509_BADCERT_EXT_KEY_USAGE,
			 "the server's certificate is not one for a server"},
			{MBEDTLS_X509_BADCERT_OTHER,
			 "the server's certificate is from an authority limited to some names, which is not supported"},
			{MBEDTLS_X509_BADCERT_NOT_TRUSTED,
			 "the server's certificate is not signed by an authority this machine trusts"},
		}};
		const uint32_t broken = mbedtls_ssl_get_verify_result(&Context);
		if (broken != 0 && broken != UINT32_MAX) {
			for (const auto &[flags, text] : RULES) {
				if ((broken & flags) != 0) {
					return text;
				}
			}
			return "the server's certificate is not valid";
		}
		switch (result) {
		case MBEDTLS_ERR_SSL_INVALID_RECORD:
		case MBEDTLS_ERR_SSL_UNEXPECTED_RECORD:
			return "the server does not speak TLS here, or broke its rules";
		case MBEDTLS_ERR_SSL_INVALID_MAC:
			return "what the server sent was changed on the way";
		case MBEDTLS_ERR_SSL_CONN_EOF:
		case MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY:
			return "the server hung up during the TLS handshake";
		case MBEDTLS_ERR_SSL_FATAL_ALERT_MESSAGE:
			return "the server refused the TLS connection";
		case MBEDTLS_ERR_SSL_BAD_PROTOCOL_VERSION:
			return "the server offers neither TLS 1.2 nor 1.3";
		default:
			break;
		}
		std::array<char, 24> code{};
		std::snprintf(code.data(), code.size(), "-0x%04X", static_cast<unsigned>(-result));
		return "the TLS connection failed (" + std::string(code.data()) + ")";
	}
}
