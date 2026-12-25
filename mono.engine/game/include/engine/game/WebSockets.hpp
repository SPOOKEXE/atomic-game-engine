#pragma once

// Which WebSockets a program lets its scripts open, and the sockets behind
// `WebSocketService`.
//
// `ScriptNetwork.hpp` says who sets the list. It is checked here, where the socket
// is opened.
//
// @tier L12 · shared
// @since v0.28

#include <engine/game/Destination.hpp>
#include <engine/net/Endpoint.hpp>
#include <engine/net/tls/Trust.hpp>
#include <engine/script/WebSocketBridge.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace engine::game {

	// What one runtime's sockets are held to. Nothing but a program sets these; a
	// script may ask for less.
	//
	// @since v0.28
	struct WebSocketLimits {
		// Outbound connections and the clients of every listener together.
		size_t MaximumConnections = 256;

		size_t MaximumListeners = 4;

		// Largest message either way. A larger one from a peer closes it.
		size_t MaximumMessageBytes = 1024u * 1024u;

		// Bytes that have arrived and wait for the next heartbeat, from one
		// connection and from all of them. A connection past the first is closed
		// with 1013. Past the second, only one with nothing waiting is heard, so
		// a flood costs whoever sends it.
		//@{
		size_t MaximumWaitingBytes = 4u * 1024u * 1024u;
		size_t MaximumTotalWaitingBytes = 16u * 1024u * 1024u;
		//@}

		// How long an outbound connection has to open, name lookup included.
		std::chrono::milliseconds ConnectTimeout{10000};
	};

	// What the person running this program allows. Empty allows nothing.
	//
	// @since v0.28
	struct WebSocketAccess {
		// Where a script may connect, under `ws` or `wss`.
		std::vector<Destination> Destinations;

		// Where a script may listen. It names a port and gets this address with
		// it. Port zero lets it ask for any free port.
		std::vector<net::Endpoint> Listeners;

		// Browser origins whose pages may connect to a listener, or `*`. A peer
		// that names no origin is not a browser and needs none.
		std::vector<std::string> Origins;

		// Whether scripts get no sockets at all.
		bool IsEmpty() const {
			return Destinations.empty() && Listeners.empty();
		}

		// Adds one entry as a person writes it.
		//
		// @param text `HOST`, `HOST:PORT` or `HOST:*`, with IPv6 as `[::1]:80`.
		// @param[out] error What is wrong with it.
		// @return Whether it was added.
		bool AddDestination(std::string_view text, std::string &error);

		// @param text `PORT`, which is on 127.0.0.1, or `ADDRESS:PORT`.
		// @copydoc AddDestination
		bool AddListener(std::string_view text, std::string &error);

		// @param text `https://example.com`, `null` or `*`.
		// @copydoc AddDestination
		bool AddOrigin(std::string_view text, std::string &error);
	};

	// What to put in `script::RuntimeLimits::WebSockets`: a maker of real sockets
	// held to `access`, or nothing when `access` is empty.
	//
	// @param access What is allowed.
	// @param limits What each runtime is held to.
	// @param trust  Whose certificates `wss` believes. Without it `wss` is refused.
	// @since v0.28
	script::WebSocketBridgeFactory MakeWebSocketFactory(
		const WebSocketAccess &access,
		const WebSocketLimits &limits = {},
		std::shared_ptr<const net::tls::Trust> trust = nullptr
	);
}
