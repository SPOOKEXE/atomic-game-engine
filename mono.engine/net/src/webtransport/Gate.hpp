#pragma once

// A UDP socket that web pages reach through WebTransport, on the same port as everybody else.
//
// A session is a tunnel: each datagram of this engine's own connection travels whole inside one
// datagram of the page's. So a page proves who it is, pins the server's key and orders its messages
// exactly as a desktop client does, and nothing above a `Transport` knows the difference. A lost packet
// costs a page what it costs a client: that packet.
//
// The two kinds of caller are told apart before anything is decrypted. A client of this engine opens
// with a connection id of eight bytes and a browser with another length, mostly none; after that a
// packet names a connection this gate holds, or it is not for this gate.
//
// @tier L11 · shared

#include <engine/net/PageTransport.hpp>
#include <engine/net/Transport.hpp>

#include <memory>

namespace engine::net::webtransport {

	// Whether `endpoint` is a page behind a gate rather than an address on the network.
	//
	// Such a page is written `[::ffff:0:203.0.113.7]:51000`, which no UDP socket of this module and no
	// page on a WebSocket reports.
	bool IsBehindGate(const Endpoint &endpoint);

	// Wraps `datagrams`, which has to carry `Transport::MAXIMUM_WRAPPED_BYTES`.
	//
	// @param datagrams The socket everybody uses.
	// @param settings  Who may connect. `Datagrams` has to be set.
	// @return Both in one, or null when the operating system gives no entropy, a clock is missing, or
	//         no certificate can be made.
	std::unique_ptr<Transport> MakeGate(std::unique_ptr<Transport> datagrams, const PageSettings &settings);
}
