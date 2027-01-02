#pragma once

// Finding the address of an outbound TCP connection, and refusing the ones a
// script's request must not reach through a name.
//
// @tier L11 · shared

#include <engine/net/Endpoint.hpp>

#include <asio/ip/tcp.hpp>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace engine::net {

	// The address of a TCP endpoint as the module's own value.
	Endpoint FromTcp(const asio::ip::tcp::endpoint &endpoint);

	// The TCP endpoint for one of the module's own.
	asio::ip::tcp::endpoint ToTcp(const Endpoint &endpoint);

	// Whether a host is a DNS name or a literal address, and so safe to write
	// into a request.
	bool IsHost(std::string_view host);

	// Whether a request target is one: `/` first, then visible ASCII, no `#`.
	bool IsTarget(std::string_view target);

	// The `Host` field of a request: brackets for IPv6, and the port when it is
	// not the scheme's own.
	std::string WriteAuthority(std::string_view host, uint16_t port, uint16_t defaultPort);

	// Whether a name's DNS answer may be used. False for loopback, unspecified,
	// link-local, multicast and broadcast addresses and for the metadata services
	// of cloud providers, whichever way IPv6 writes them.
	bool IsOrdinaryAddress(const Endpoint &address);

	// Whether an address is one of this machine's own on some network, or an IPv6
	// form that carries one. What listens on every address answers there as it
	// does on loopback.
	bool IsOwnAddress(const Endpoint &address);

	// Finds where a host is.
	//
	// `localhost` and a literal address are used as written. Any other host is
	// resolved once and only the answers are given that `IsOrdinaryAddress` accepts
	// and `IsOwnAddress` does not. A second lookup could get
	// a different answer, so connect to these and look up nothing again. `done` runs
	// on the resolver's executor or inside this call.
	//
	// @param done Gets why it failed, or an empty string and the endpoints.
	void FindEndpoints(
		asio::ip::tcp::resolver &resolver,
		const std::string &host,
		uint16_t port,
		std::function<void(std::string, std::vector<asio::ip::tcp::endpoint>)> done
	);
}
