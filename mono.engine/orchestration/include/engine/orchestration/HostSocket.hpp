#pragma once

// The TCP sockets between a driver and the hosts on other machines.
//
// One end listens, the other dials, and what comes out of either is a
// `parallel::Channel`: the framing, the buffering and the refusal to block are
// that module's, over a socket this one connected.
//
// **Nothing here knows who it is talking to.** A channel from this file has
// reached an address and proved nothing. `SealedChannel` goes on top before a
// byte of it means anything, and `HostGate` and `JoinDriver` are the two places
// that do so.
//
// TCP rather than `net`'s own transport, because a host is a handful of
// long-lived connections carrying megabytes that must all arrive in order.
//
// @tier L12 · server

#include <engine/parallel/Channel.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace engine::orchestration {

	// A connection somebody made to this process.
	//
	// @since v0.27
	struct AcceptedSocket {
		// The connection, sized to carry sealed frames. Nothing about the peer
		// has been checked.
		std::unique_ptr<parallel::Channel> Channel;

		// The peer's numeric IP with no port. An IPv4 peer reads as IPv4 even
		// when it arrived on a dual-stack socket.
		std::string Address;
	};

	// A listening TCP port for hosts to dial.
	//
	// @since v0.27
	class HostListener {
	  public:
		// The most connections one `Accept` takes when the caller does not say.
		static constexpr size_t DEFAULT_ACCEPTS = 16;

		// Listens on every interface, IPv6 and IPv4 where the machine has both.
		//
		// @param port The port, or zero for one the operating system picks.
		// @return The listener, or null when the port could not be taken. The
		//         reason is logged.
		static std::unique_ptr<HostListener> Bind(uint16_t port);

		// Stops listening. Connections already accepted are not affected.
		~HostListener();

		// A port has one owner.
		HostListener(const HostListener &) = delete;

		// A port has one owner.
		HostListener &operator=(const HostListener &) = delete;

		// The port being listened on, which for an ephemeral bind is the one
		// that was picked.
		uint16_t Port() const;

		// Takes the connections that are waiting. Never blocks.
		//
		// @param most How many to take. The rest stay queued in the operating
		//             system for the next call.
		// @return The connections, or none.
		std::vector<AcceptedSocket> Accept(size_t most = DEFAULT_ACCEPTS);

	  private:
		struct Socket;
		explicit HostListener(std::unique_ptr<Socket> socket);
		std::unique_ptr<Socket> Listening;
	};

	// Connects to a listener on another machine. Blocks for up to the timeout.
	//
	// @param address        `host:port`, where the host is a name, an IPv4
	//                       address or an IPv6 address in brackets.
	// @param timeoutSeconds How long the connection may take, over every
	//                       address the name resolves to.
	// @param[out] error     Why there is no channel. Untouched on success.
	// @return The connection, or null.
	// @warning Resolving a name is the operating system's blocking call and can
	//          outlast the timeout when a DNS server does not answer. A numeric
	//          address never resolves.
	// @since v0.27
	std::unique_ptr<parallel::Channel>
	DialHost(std::string_view address, double timeoutSeconds, std::string &error);
}
