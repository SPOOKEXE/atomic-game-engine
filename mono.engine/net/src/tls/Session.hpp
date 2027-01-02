#pragma once

// One client's TLS connection, and no socket in the file: bytes from the peer go
// in, bytes for the peer come out.
//
// @tier L11 · shared

#include <engine/net/tls/Trust.hpp>

#include <cstddef>
#include <mbedtls/ssl.h>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace engine::net::tls {

	// What a step of a session came to.
	enum class Progress : uint8_t {
		// The step is finished.
		Done,

		// Nothing more can be done until `Feed` or `FeedEnd`.
		NeedInput,

		// The peer said it has sent everything. Only this proves an answer that
		// ends with its connection is whole.
		Closed,

		// The connection ended without that word, as it does when somebody cuts
		// it.
		Cut,

		// `Error` says why. The session is over.
		Failed,
	};

	// The client's half of TLS 1.2 or 1.3.
	//
	// The certificate chain, the validity dates and the host are always checked,
	// and the host is named to the server when it is a name. A certificate is for
	// its alternative names alone, as RFC 9525 has it, and not for its common name.
	class Session {
	  public:
		// @param trust Whose certificates to believe. Its roots are read here,
		//              the first time.
		// @param host The name or literal address the certificate must be for.
		Session(std::shared_ptr<const Trust> trust, const std::string &host);
		~Session();

		Session(const Session &) = delete;
		Session &operator=(const Session &) = delete;

		// Goes on with the handshake.
		Progress Handshake();

		// Decrypts what has arrived.
		//
		// @param into Where to put it.
		// @param[out] bytes How much there was, above zero when `Done`.
		Progress Read(std::span<std::byte> into, size_t &bytes);

		// Encrypts bytes for the peer. All of them, whatever the peer does.
		Progress Write(std::span<const std::byte> bytes);

		// Tells the peer that nothing more follows.
		void SayGoodbye();

		// Takes bytes from the peer, or the end of them.
		//@{
		void Feed(std::span<const std::byte> bytes);
		void FeedEnd();
		//@}

		// What has to be sent to the peer, alerts included.
		std::vector<std::byte> TakeOutput();

		size_t WaitingOutput() const {
			return Outgoing.size();
		}

		const std::string &Error() const {
			return Failure;
		}

	  private:
		static int SendBytes(void *self, const unsigned char *bytes, size_t count);
		static int ReceiveBytes(void *self, unsigned char *into, size_t count);
		// Adds to `flags` what the library leaves out of its own check.
		static int CheckMore(void *self, mbedtls_x509_crt *certificate, int depth, uint32_t *flags);

		Progress Judge(int result);
		std::string Explain(int result) const;

		std::shared_ptr<const Trust> Trusted;
		mbedtls_ssl_context Context;
		// The host's bytes when it is a literal address, which TLS has no field
		// to ask for.
		std::optional<std::vector<unsigned char>> Address;
		std::string Failure;
		std::vector<std::byte> Incoming;
		size_t Consumed = 0;
		bool Ended = false;
		std::vector<std::byte> Outgoing;
	};
}
