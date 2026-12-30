#pragma once

// A server's socket that web pages can reach as well.
//
// A page has no UDP. It opens a WebSocket to the same port number over TCP and sends each datagram as
// one binary message, so everything above a `Transport` (the handshake, the encryption, the resends)
// is the same for a page as for any other client. What is lost is lateness: TCP delivers in order, so
// one lost packet holds up the ones after it.
//
// WebTransport has no such cost and is there for servers that ask for it (`PageSettings::Datagrams`): a
// page then sends each datagram as one datagram, to the UDP port everybody uses.
//
// @tier L11 · shared

#include <engine/net/Transport.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace engine::net {

	// What a server needs to answer pages over WebTransport.
	//
	// @since v0.30
	struct WebTransportSettings {
		// The server's identity seed, from which its certificate for pages follows. A page has to be
		// told the hash of that one: see `quic::PageCertificate`.
		std::array<std::byte, 32> Seed{};

		// The time, in seconds that only go forward. Sessions resend and expire by it.
		std::function<double()> Seconds;

		// The date, in seconds since 1970. Certificates live by it.
		std::function<int64_t()> UnixSeconds;
	};

	// Which pages a server answers, and how many.
	//
	// @since v0.30
	struct PageSettings {
		// The origins that may connect, such as `https://play.example.com`, or `*` for any page.
		//
		// A page is refused unless its origin is here. Without that rule any site a player visits
		// could reach a server on that player's own machine or network.
		std::vector<std::string> Origins{};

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

		// Answers pages over WebTransport too. Without it only WebSockets are taken.
		std::optional<WebTransportSettings> Datagrams = std::nullopt;
	};

	// Answers pages beside `datagrams`, on the TCP port with the same number.
	//
	// A page's endpoint is its IPv4 address in IPv6 form, `[::ffff:203.0.113.7]:51000`. The UDP socket
	// reports IPv4 ones only, so no page can take the place of a client behind the same router. One that
	// came by WebTransport is `[::ffff:0:203.0.113.7]:51000`, for the same reason.
	//
	// @param datagrams The socket everybody else uses. Its port is the one listened on. For WebTransport
	//        it has to carry `Transport::MAXIMUM_WRAPPED_BYTES`.
	// @param settings  Who may connect.
	// @param[out] error Why it failed. Optional.
	// @return Both in one, or null when `datagrams` is null, the TCP port cannot be bound, or
	//         WebTransport is asked for and cannot be served.
	// @since v0.30
	std::unique_ptr<Transport> MakePageTransport(
		std::unique_ptr<Transport> datagrams, const PageSettings &settings, std::string *error = nullptr
	);
}
