#pragma once

// What the WebSocket client and the WebSocket server have in common: how a
// connection is named, bounded, opened, sent to and closed.
//
// @tier L11 · shared

#include <engine/net/Endpoint.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>

namespace engine::net::websocket {

	// Stable identity for one connection. Zero is never issued.
	using ConnectionId = uint64_t;

	// The close codes this module sends or reports itself. A peer may send any
	// code RFC 6455 allows on the wire, so a reported code is a plain number.
	//
	// @since v0.28
	namespace close {
		inline constexpr uint16_t NORMAL = 1000;
		inline constexpr uint16_t GOING_AWAY = 1001;
		inline constexpr uint16_t PROTOCOL_ERROR = 1002;
		// Never sent: the peer closed without giving a code.
		inline constexpr uint16_t NO_STATUS = 1005;
		// Never sent: the connection ended without a close frame.
		inline constexpr uint16_t ABNORMAL = 1006;
		inline constexpr uint16_t INVALID_TEXT = 1007;
		inline constexpr uint16_t TOO_LARGE = 1009;
		inline constexpr uint16_t TRY_AGAIN_LATER = 1013;
	}

	// The longest reason a close frame has room for, in bytes.
	inline constexpr size_t MAXIMUM_CLOSE_REASON_BYTES = 123;

	// Whether an application may send this close code: 1000, or 3000 to 4999.
	// The other codes belong to the protocol.
	//
	// @param code The close code.
	// @return Whether `Close` accepts it from application code.
	// @since v0.28
	bool IsApplicationCloseCode(uint16_t code);

	// The bounds every connection is held to, in both roles.
	//
	// @since v0.28
	struct ConnectionLimits {
		// Largest whole message in either direction, after reassembly. A larger
		// one from a peer closes the connection with 1009.
		size_t MaximumMessageBytes = 1024u * 1024u;

		// Largest header block a handshake may send.
		size_t MaximumHandshakeBytes = 16u * 1024u;

		// Bytes waiting to be written to one peer. A send past this is refused,
		// and the connection is closed: the peer has stopped reading.
		size_t MaximumQueuedBytes = 4u * 1024u * 1024u;

		// Whether such a send is only refused and the connection kept. For a sender whose messages
		// may be lost, which tries again later or not at all.
		bool RefuseWhenFull = false;

		// Bytes waiting to be written to every peer together. Past this, only a
		// peer with nothing waiting is sent to, so slow peers cost themselves.
		size_t MaximumTotalQueuedBytes = 32u * 1024u * 1024u;

		// How long a peer has to finish the handshake, name lookup and TCP
		// connect included for a client.
		std::chrono::milliseconds HandshakeTimeout{5000};

		// How long a closing connection waits for the peer's half.
		std::chrono::milliseconds CloseTimeout{2000};

		// How long a silent peer goes before it is pinged. One more silent
		// period ends the connection. Zero never pings.
		std::chrono::milliseconds KeepAlive{30000};
	};

	// Who a connection turned out to be, given with `Callbacks::Open`.
	//
	// @since v0.28
	struct OpenInfo {
		// The peer's address.
		Endpoint Remote;

		// The request target, `/chat?room=1`.
		std::string Target;

		// The browser origin the peer named, empty when it named none.
		std::string Origin;
	};

	// How a connection ended.
	//
	// @since v0.28
	struct CloseInfo {
		// The peer's close code, or the one this side closed with when the peer
		// gave none.
		uint16_t Code = close::ABNORMAL;

		// The reason that came with `Code`.
		std::string Reason;

		// Whether both sides exchanged close frames.
		bool Clean = false;

		// Why it failed, empty for an ordinary close. This is text for a person.
		std::string Error;
	};

	// Events for every connection of one client or server.
	//
	// **All of them run on the owner's worker thread**, in the order the events
	// happened, and none runs after the owner is destroyed. Copy what is needed
	// and hand it over: nothing inside a tick may read what they write.
	struct Callbacks {
		// The handshake finished. Returning false turns the connection away with
		// 1013, and `Close` follows.
		std::function<bool(ConnectionId, const OpenInfo &)> Open;

		// A whole message arrived. The bytes are valid during the call only,
		// and are valid UTF-8 when `binary` is false. Returning false says there
		// is no room for it, and ends the connection the same way.
		std::function<bool(ConnectionId, std::span<const std::byte>, bool binary)> Message;

		// The connection is over. Called once for each connection that opened,
		// and once for each client connection that never did.
		std::function<void(ConnectionId, const CloseInfo &)> Close;
	};

	// What became of a `Send`.
	//
	// @since v0.28
	enum class SendResult : uint8_t {
		// Queued for the peer.
		Sent,

		// There is no such connection, or it is not open yet or any more.
		NotOpen,

		// The message is over `MaximumMessageBytes`. Nothing was sent.
		TooLarge,

		// A text message is not valid UTF-8. Nothing was sent.
		InvalidText,

		// The peer reads too slowly. The connection is closing.
		QueueFull,
	};
}
