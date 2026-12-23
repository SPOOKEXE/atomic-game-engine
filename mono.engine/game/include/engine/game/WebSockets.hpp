#pragma once

// Which WebSockets a program lets its scripts open, and the sockets behind
// `WebSocketService`.
//
// **Everything here is off until the person who runs the program allows it**, on
// the command line or in the settings file they start it with. A game file, a
// script and a server a client joined can neither read nor widen the list. The
// list is checked here, where the socket is opened.
//
// @tier L12 · shared
// @since v0.28

#include <engine/net/Endpoint.hpp>
#include <engine/script/WebSocketBridge.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace engine::core {
	class Arguments;
}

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
		// A host a script may connect to, as the script must write it. Letter
		// case does not matter; `localhost` and `127.0.0.1` are two hosts.
		struct Destination {
			std::string Host;
			// Zero is any port.
			uint16_t Port = 0;
		};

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
		// @param text `HOST:PORT` or `HOST:*`, with IPv6 as `[::1]:80`.
		// @param[out] error What is wrong with it.
		// @return Whether it was added.
		bool AddDestination(std::string_view text, std::string &error);

		// @param text `PORT`, which is on 127.0.0.1, or `ADDRESS:PORT`.
		// @copydoc AddDestination
		bool AddListener(std::string_view text, std::string &error);

		// @param text `https://example.com`, `null` or `*`.
		// @copydoc AddDestination
		bool AddOrigin(std::string_view text, std::string &error);

		// The options that give another program exactly this access, for a
		// server's host processes.
		std::vector<std::string> CommandLine() const;

		// What the settings and the command line allow, said once in the log when
		// it is anything.
		//
		// @param[out] error Which entry is wrong.
		// @return The access, or nothing when an entry cannot be read.
		static std::optional<WebSocketAccess> FromFlags(std::string &error);
	};

	// Declares `script.websocket-connect`, `script.websocket-listen` and
	// `script.websocket-origins`, and the options `--websocket-connect`,
	// `--websocket-listen` and `--websocket-origin` that set them. Call it before
	// `Arguments::Parse`.
	//
	// @param arguments The program's options.
	// @return Whether the settings were declared.
	// @since v0.28
	bool DeclareWebSocketOptions(core::Arguments &arguments);

	// Moves the options into the settings. Call it between `Arguments::Parse` and
	// `core::Config::Apply`, which freezes the settings.
	//
	// @param arguments The parsed options.
	// @since v0.28
	void ApplyWebSocketOptions(const core::Arguments &arguments);

	// What to put in `script::RuntimeLimits::WebSockets`: a maker of real sockets
	// held to `access`, or nothing when `access` is empty.
	//
	// @param access What is allowed.
	// @param limits What each runtime is held to.
	// @since v0.28
	script::WebSocketBridgeFactory
	MakeWebSocketFactory(const WebSocketAccess &access, const WebSocketLimits &limits = {});
}
