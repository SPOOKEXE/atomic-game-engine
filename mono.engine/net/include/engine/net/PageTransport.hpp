#pragma once

// A server's socket that web pages can reach as well.
//
// A page has no UDP. It opens a WebSocket to the same port number over TCP and sends each datagram as
// one binary message, so everything above a `Transport` (the handshake, the encryption, the resends)
// is the same for a page as for any other client. What is lost is lateness: TCP delivers in order, so
// one lost packet holds up the ones after it.
//
// @tier L11 · shared

#include <engine/net/Transport.hpp>

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

namespace engine::net {

	// Which pages a server answers, and how many.
	//
	// @since v0.30
	struct PageSettings {
		// The origins that may connect, such as `https://play.example.com`, or `*` for any page.
		//
		// A page is refused unless its origin is here. Without that rule any site a player visits
		// could reach a server on that player's own machine or network.
		std::vector<std::string> Origins;

		// The most pages connected or connecting at once.
		size_t MaximumPages = 256;

		// How much may wait to be sent to one page before a datagram for it is refused as `Full`.
		//
		// Small on purpose. What waits here is late by the time it arrives, and the sender's
		// congestion control has to see that soon.
		size_t MaximumQueuedBytes = 128u * 1024u;

		// How much may wait to be received from all pages together. A datagram past it is lost, as one
		// is when a socket's buffer is full.
		size_t MaximumReceivedBytes = 1024u * 1024u;
	};

	// Answers pages beside `datagrams`, on the TCP port with the same number.
	//
	// A page's endpoint is its IPv4 address in IPv6 form, `[::ffff:203.0.113.7]:51000`. The UDP socket
	// reports IPv4 ones only, so no page can take the place of a client behind the same router.
	//
	// @param datagrams The socket everybody else uses. Its port is the one listened on.
	// @param settings  Who may connect.
	// @param[out] error Why it failed. Optional.
	// @return Both in one, or null when `datagrams` is null or the TCP port cannot be bound.
	// @since v0.30
	std::unique_ptr<Transport> MakePageTransport(
		std::unique_ptr<Transport> datagrams, const PageSettings &settings, std::string *error = nullptr
	);
}
