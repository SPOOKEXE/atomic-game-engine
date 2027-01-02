#pragma once

#include <engine/net/Endpoint.hpp>

#include <cstdint>
#include <string>
#include <string_view>

namespace client {
	// Where to dial the destination of a teleport or portal route.
	//
	// A route with no address means the destination shares the host of the server
	// that sent it, which is the one this client already reached.
	//
	// @param connected The server the route came from.
	// @param address   The route's address: a bare numeric IP, or empty.
	// @param port      The route's port.
	// @return The endpoint, invalid when `address` is not numeric, or when a
	//         server on the internet names a machine on this player's own
	//         network. A private server may still name another private one.
	inline engine::net::Endpoint
	RouteEndpoint(const engine::net::Endpoint &connected, std::string_view address, uint16_t port) {
		engine::net::Endpoint destination = connected;
		if (!address.empty()) {
			const bool bracketed = address.find(':') != std::string_view::npos;
			const std::string text =
				bracketed ? "[" + std::string(address) + "]:0" : std::string(address) + ":0";
			destination = engine::net::Endpoint::Parse(text).value_or(engine::net::Endpoint{});
			if (connected.IsPublic() && !destination.IsPublic()) return {};
		}
		destination.Port = port;
		return destination;
	}
}
