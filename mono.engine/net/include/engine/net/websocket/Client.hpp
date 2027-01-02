#pragma once

// arch-waiver public-header: forward net API. WebSocket hosts construct this
// complete client contract from their transport adapter.

// Asynchronous WebSocket client: many outbound connections on one worker.
//
// `ws`, and `wss` over a `tls::Trust` that always checks the server's
// certificate.
//
// @tier L11 · shared

#include <engine/net/tls/Trust.hpp>
#include <engine/net/websocket/Connection.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>

namespace engine::net::websocket {

	// How a WebSocket client is bounded.
	//
	// @since v0.28
	struct ClientSettings {
		// Connections open, opening and closing together.
		size_t MaximumConnections = 256;

		// The bounds each connection is held to.
		ConnectionLimits Limits;

		// Whose certificates a secure connection believes. Without one, a
		// `ConnectRequest::Secure` is refused.
		std::shared_ptr<const tls::Trust> Trust;
	};

	// Where to connect.
	//
	// **A name never reaches a special address.** `localhost` and a literal
	// address are used as written. Any other host is resolved once, and an
	// answer that is loopback, link-local, multicast, unspecified or a cloud's
	// metadata service is refused: whoever controls a name's DNS must not be able
	// to point it at this machine.
	//
	// @since v0.28
	struct ConnectRequest {
		// A DNS name or a literal address, IPv6 without its brackets.
		std::string Host;

		// The TCP port. Zero is refused.
		uint16_t Port = 80;

		// Whether to speak `wss`. The certificate has to be for `Host`.
		bool Secure = false;

		// The request target. It begins with `/`.
		std::string Target = "/";

		// Replaces `ConnectionLimits::HandshakeTimeout` when above zero.
		std::chrono::milliseconds Timeout{0};

		// Replaces `ConnectionLimits::MaximumMessageBytes` when above zero.
		size_t MaximumMessageBytes = 0;
	};

	// Owns outbound connections. Destroying it closes every connection and joins
	// the worker. A name lookup in progress is waited for: the operating system
	// offers no way to abandon one.
	//
	// @since v0.28
	class Client {
	  public:
		virtual ~Client() = default;

		// Starts one connection. `Callbacks::Open` or `Callbacks::Close` says how
		// it went.
		//
		// @param request Where to connect.
		// @param[out] error Why nothing was started. Optional.
		// @return The connection, or zero when the request is malformed or
		//         `MaximumConnections` is reached.
		virtual ConnectionId Connect(const ConnectRequest &request, std::string *error = nullptr) = 0;

		// Returns the current connection count.
		virtual size_t Connections() const = 0;

		// Queues one message without blocking the caller. Safe from any thread.
		virtual SendResult
		Send(ConnectionId connection, std::span<const std::byte> payload, bool binary = false) = 0;

		// Starts the close handshake, or abandons a connection still opening.
		// Repeated calls are harmless.
		//
		// @param connection The connection.
		// @param code The code to send.
		// @param reason The reason, cut to `MAXIMUM_CLOSE_REASON_BYTES`.
		virtual void
		Close(ConnectionId connection, uint16_t code = close::NORMAL, std::string_view reason = {}) = 0;
	};

	// Starts a client with no connections.
	//
	// @param callbacks What to call on the worker thread.
	// @param settings The bounds.
	std::unique_ptr<Client> MakeClient(Callbacks callbacks, const ClientSettings &settings = {});
}
