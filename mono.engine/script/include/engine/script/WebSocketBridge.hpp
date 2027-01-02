#pragma once

// The door between `WebSocketService` and the sockets themselves.
//
// `script` is below `net` and cannot name one, and a script must not be able to
// decide what it may reach. So the program that hosts the world implements this
// with its own policy behind it (`game::ScriptNetwork`) and hands a factory to
// the runtime in `RuntimeLimits`. No factory means no sockets.
//
// **The implementation runs its sockets on other threads, and nothing here
// does.** Every call comes from the thread that owns the runtime, and what
// arrived is collected by `Take`, which the runtime calls once a beat.
//
// @tier L9 · shared
// @since v0.28

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::script {

	// Names one socket or one listener of a bridge. Never reused, and zero is
	// neither.
	using WebSocketHandle = uint64_t;

	// An outbound connection a script asked for, with its URL already split.
	struct WebSocketConnect {
		// A name or a literal address, IPv6 without brackets.
		std::string Host{};
		uint16_t Port = 80;

		// `wss`. The host checks the server's certificate against `Host`.
		bool Secure = false;

		// The path and query, starting with `/`.
		std::string Target = "/";

		// Zero leaves the host's own limits. A larger value than the host's is
		// cut to it.
		//@{
		double TimeoutSeconds = 0.0;
		size_t MaximumMessageBytes = 0;
		//@}
	};

	// A listener a script asked for.
	struct WebSocketListen {
		// Zero takes a free port.
		uint16_t Port = 0;

		// Zero leaves the host's own limits, as in `WebSocketConnect`.
		//@{
		size_t MaximumClients = 0;
		size_t MaximumMessageBytes = 0;
		//@}
	};

	// What became of a message a script sent.
	enum class WebSocketSendResult : uint8_t {
		Sent,
		// Not open, or not any more.
		NotOpen,
		// Over the connection's message limit.
		TooLarge,
		// A text message that is not UTF-8.
		InvalidText,
	};

	// One thing that happened to a socket since the last `Take`.
	struct WebSocketEvent {
		enum class Kind : uint8_t {
			// A connection this side asked for is open.
			Opened,
			// `Server` accepted `Socket`.
			Accepted,
			Message,
			// `Socket` is over, or never opened. Its last event.
			Closed,
		};

		Kind What = Kind::Message;
		WebSocketHandle Socket = 0;
		WebSocketHandle Server = 0;

		// `Opened` and `Accepted`: the peer's address and the path it asked for.
		std::string Remote{};
		std::string Target{};

		// `Message`: the payload, and whether it was sent as binary.
		std::string Data{};
		bool Binary = false;

		// `Closed`: the close code and reason, whether both sides agreed on it,
		// and what went wrong when something did.
		uint16_t Code = 0;
		std::string Reason{};
		bool Clean = false;
		std::string Error{};
	};

	// One runtime's sockets. Destroying it closes them all.
	class WebSocketBridge {
	  public:
		virtual ~WebSocketBridge() = default;

		// The largest message this host lets any connection carry.
		virtual size_t MaximumMessageBytes() const = 0;

		// Starts a connection the host allows.
		//
		// @param[out] error Why not, for the script's author.
		// @return The socket, or zero.
		virtual WebSocketHandle Connect(const WebSocketConnect &request, std::string &error) = 0;

		// Opens a listener the host allows.
		//
		// @param[out] port  The port it got.
		// @param[out] error Why not, for the script's author.
		// @return The listener, or zero.
		virtual WebSocketHandle
		Listen(const WebSocketListen &request, uint16_t &port, std::string &error) = 0;

		// Queues one message.
		virtual WebSocketSendResult
		Send(WebSocketHandle socket, std::span<const std::byte> payload, bool binary) = 0;

		// Starts closing a socket. `Closed` follows.
		virtual void Close(WebSocketHandle socket, uint16_t code, std::string_view reason) = 0;

		// Stops a listener and ends its clients. `Closed` follows for each.
		virtual void CloseServer(WebSocketHandle server) = 0;

		// Appends what has happened, in order, without waiting.
		virtual void Take(std::vector<WebSocketEvent> &into) = 0;
	};

	// Makes one runtime's bridge, the first time one of its scripts asks.
	using WebSocketBridgeFactory = std::function<std::unique_ptr<WebSocketBridge>()>;
}
