#pragma once

// arch-waiver public-header: forward net API. WebSocket hosts construct this
// complete server contract from their transport adapter.

// Asynchronous WebSocket server for userland tools and content services.
//
// The implementation owns its Asio context and invokes handlers from its
// worker thread. The public surface contains values and callbacks only, so the
// vendor transport remains private to net.
//
// @tier L11 · shared

#include <engine/net/Endpoint.hpp>
#include <engine/net/websocket/Connection.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::net::websocket {

	// How a WebSocket listener is bounded and whom it answers.
	struct ServerSettings {
		// The maximum number of handshaken and handshaking peers together. A
		// peer past it is dropped at accept.
		size_t MaximumConnections = 10000;

		// The bounds each peer is held to.
		ConnectionLimits Limits;

		// Browser origins that may connect, `https://example.com`, or `*` for
		// any. A request naming another origin gets a 403. A peer that names
		// none is not a browser and is let through: without this rule any web
		// page could drive a listener on the visitor's own machine.
		std::vector<std::string> Origins;
	};

	// Owns a running asynchronous WebSocket listener. Destroying it closes every
	// connection and joins the worker.
	class Server {
	  public:
		virtual ~Server() = default;

		// Returns the bound local endpoint.
		virtual Endpoint Local() const = 0;

		// Returns the current peer count.
		virtual size_t Connections() const = 0;

		// Queues one message without blocking the caller. Safe from any thread.
		virtual SendResult
		Send(ConnectionId connection, std::span<const std::byte> payload, bool binary = false) = 0;

		// Starts the close handshake with a peer. Repeated calls are harmless.
		//
		// @param connection The peer.
		// @param code The code to send.
		// @param reason The reason, cut to `MAXIMUM_CLOSE_REASON_BYTES`.
		virtual void
		Close(ConnectionId connection, uint16_t code = close::NORMAL, std::string_view reason = {}) = 0;
	};

	// Starts a listener.
	//
	// @param local The address and port to bind. Port zero takes a free one.
	// @param callbacks What to call on the worker thread.
	// @param settings The bounds and the admitted origins.
	// @param[out] error Why it failed. Optional.
	// @return The listener, or null when the address cannot be bound.
	std::unique_ptr<Server> Listen(
		const Endpoint &local,
		Callbacks callbacks,
		const ServerSettings &settings = {},
		std::string *error = nullptr
	);
}
