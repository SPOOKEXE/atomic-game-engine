#pragma once

// The HTTP upgrade both ends of a WebSocket start with, and no socket in the
// file.
//
// @tier L11 · shared

#include <engine/net/http/Message.hpp>
#include <engine/net/websocket/Connection.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::net::websocket {

	// The `Sec-WebSocket-Key` for sixteen random bytes.
	std::string MakeKey(const std::array<std::byte, 16> &random);

	// The `Sec-WebSocket-Accept` that answers a key.
	std::string AcceptKey(std::string_view key);

	// Whether a host is a DNS name or a literal address, and so safe to write
	// into a request.
	bool IsHost(std::string_view host);

	// Whether a request target is one: `/` first, then visible ASCII, no `#`.
	bool IsTarget(std::string_view target);

	// Whether a name's DNS answer may be used. False for loopback, unspecified,
	// link-local, multicast and broadcast addresses, IPv4 ones mapped into IPv6
	// included.
	bool IsOrdinaryAddress(const Endpoint &address);

	// How a handshake message was judged.
	struct HandshakeResult {
		enum class Kind : uint8_t { NeedMore, Accepted, Refused };

		Kind What = Kind::NeedMore;

		// Bytes of the input that were the handshake. Frames may follow it.
		size_t Consumed = 0;

		// Why it was refused, for a person.
		std::string Error;

		// What a server writes back, whether it accepted or refused.
		std::string Reply;

		// What an accepted request said about the peer. `Remote` is not set.
		OpenInfo Info;
	};

	// Judges a client's upgrade request.
	//
	// @param input What has arrived so far.
	// @param maximumBytes The largest handshake.
	// @param origins The browser origins to admit, or `*`.
	HandshakeResult ReadUpgradeRequest(
		std::span<const std::byte> input, size_t maximumBytes, std::span<const std::string> origins
	);

	// Writes a client's upgrade request.
	std::string
	WriteUpgradeRequest(std::string_view host, uint16_t port, std::string_view target, std::string_view key);

	// Judges a server's answer to the request that carried `key`.
	HandshakeResult
	ReadUpgradeResponse(std::span<const std::byte> input, size_t maximumBytes, std::string_view key);
}
