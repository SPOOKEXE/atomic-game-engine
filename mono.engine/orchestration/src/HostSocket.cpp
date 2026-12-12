#include "Dial.hpp"

#include <engine/core/Log.hpp>
#include <engine/orchestration/HostSocket.hpp>
#include <engine/orchestration/SealedChannel.hpp>
#include <engine/parallel/ProcessChannel.hpp>

#include <algorithm>
#include <asio/detail/socket_option.hpp>
#include <asio/io_context.hpp>
#include <asio/ip/address.hpp>
#include <asio/ip/tcp.hpp>
#include <asio/ip/v6_only.hpp>
#include <asio/socket_base.hpp>
#include <charconv>
#include <chrono>
#include <system_error>
#include <utility>

// The only file in this module that knows what asio is. It is here for a
// portable socket and for one timed connect, so a connected socket is taken
// away from it at once and everything after that is `parallel`'s.

namespace engine::orchestration {

	using asio::ip::tcp;

	namespace {
		// When a machine that lost power is given up on: three probes over
		// thirty seconds of silence, and the same thirty when something was in
		// flight. Short of this a garbage collector, a debugger or a switch
		// rebooting reads as a death.
		constexpr int KEEPALIVE_IDLE_SECONDS = 15;
		constexpr int KEEPALIVE_INTERVAL_SECONDS = 5;
		constexpr int KEEPALIVE_PROBES = 3;
		constexpr int SILENCE_SECONDS =
			KEEPALIVE_IDLE_SECONDS + KEEPALIVE_INTERVAL_SECONDS * KEEPALIVE_PROBES;

		template <int Name> using TcpOption = asio::detail::socket_option::integer<IPPROTO_TCP, Name>;

		// Small frames now, and a peer that vanished noticed.
		//
		// Best effort: a socket that refuses one of these still works, it only
		// takes longer to notice a death. The names are tested rather than the
		// platform, because which of them exist varies within one.
		void Configure(tcp::socket &socket) {
			std::error_code ignored;
			socket.set_option(tcp::no_delay(true), ignored);
			socket.set_option(asio::socket_base::keep_alive(true), ignored);
#if defined(TCP_KEEPIDLE)
			socket.set_option(TcpOption<TCP_KEEPIDLE>(KEEPALIVE_IDLE_SECONDS), ignored);
#elif defined(TCP_KEEPALIVE)
			socket.set_option(TcpOption<TCP_KEEPALIVE>(KEEPALIVE_IDLE_SECONDS), ignored);
#endif
#if defined(TCP_KEEPINTVL)
			socket.set_option(TcpOption<TCP_KEEPINTVL>(KEEPALIVE_INTERVAL_SECONDS), ignored);
#endif
#if defined(TCP_KEEPCNT)
			socket.set_option(TcpOption<TCP_KEEPCNT>(KEEPALIVE_PROBES), ignored);
#endif
			// Keepalive only probes an idle connection. One with unacknowledged
			// bytes, which a connection carrying heartbeats always has, retries
			// those for a quarter of an hour by default instead.
#if defined(TCP_USER_TIMEOUT)
			socket.set_option(TcpOption<TCP_USER_TIMEOUT>(SILENCE_SECONDS * 1000), ignored);
#elif defined(TCP_MAXRT)
			socket.set_option(TcpOption<TCP_MAXRT>(SILENCE_SECONDS), ignored);
#elif defined(TCP_RXT_CONNDROPTIME)
			socket.set_option(TcpOption<TCP_RXT_CONNDROPTIME>(SILENCE_SECONDS), ignored);
#endif
		}

		// Moves a connected socket out of asio and into a channel.
		//
		// @return The channel, or null when either side refused.
		std::unique_ptr<parallel::Channel> Adopt(tcp::socket &socket) {
			Configure(socket);
			std::error_code failure;
			const auto handle = socket.release(failure);
			if (failure) {
				return nullptr;
			}
			return parallel::AdoptSocketChannel(
				static_cast<int64_t>(handle), SealedChannel::CarrierSettings()
			);
		}

		std::string NumericText(const asio::ip::address &address) {
			if (address.is_v6() && address.to_v6().is_v4_mapped()) {
				return asio::ip::make_address_v4(asio::ip::v4_mapped, address.to_v6()).to_string();
			}
			return address.to_string();
		}

		struct HostAndPort {
			std::string Host;
			uint16_t Port = 0;
		};

		std::optional<HostAndPort> Split(std::string_view address) {
			const size_t colon = address.rfind(':');
			if (colon == std::string_view::npos) {
				return std::nullopt;
			}
			std::string_view host = address.substr(0, colon);
			if (host.size() > 2 && host.front() == '[' && host.back() == ']') {
				host = host.substr(1, host.size() - 2);
			} else if (host.empty() || host.find_first_of(":[]") != std::string_view::npos) {
				// An unbracketed IPv6 address does not say where the port starts.
				return std::nullopt;
			}

			HostAndPort split{std::string(host), 0};
			const std::string_view port = address.substr(colon + 1);
			const char *end = port.data() + port.size();
			const auto [stopped, failure] = std::from_chars(port.data(), end, split.Port);
			if (failure != std::errc{} || stopped != end || split.Port == 0) {
				return std::nullopt;
			}
			return split;
		}

		// One connection attempt that gives up at a deadline.
		bool ConnectWithin(
			asio::io_context &context,
			tcp::socket &socket,
			const tcp::endpoint &endpoint,
			std::chrono::steady_clock::duration limit,
			std::error_code &failure
		) {
			failure = asio::error::timed_out;
			socket.async_connect(endpoint, [&failure](const std::error_code &result) { failure = result; });
			context.restart();
			context.run_for(limit);
			if (!context.stopped()) {
				// Closing cancels the attempt, and its handler holds a reference
				// to `failure`, so it has to run before this returns.
				std::error_code ignored;
				socket.close(ignored);
				context.run();
				failure = asio::error::timed_out;
			}
			return !failure;
		}
	}

	struct HostListener::Socket {
		asio::io_context Context;
		tcp::acceptor Acceptor{Context};
		uint16_t Port = 0;

		bool Listen(const tcp &protocol, uint16_t port, std::error_code &failure) {
			std::error_code ignored;
			Acceptor.close(ignored);
			Acceptor.open(protocol, failure);
			if (failure) {
				return false;
			}
			parallel::KeepFromChildren(static_cast<int64_t>(Acceptor.native_handle()));
			if (protocol == tcp::v6()) {
				// Both families on one socket. A system that refuses still
				// serves IPv6, which is better than serving nothing.
				Acceptor.set_option(asio::ip::v6_only(false), ignored);
			}
#if defined(SO_EXCLUSIVEADDRUSE)
			// Windows reads "reuse" as "take a port somebody is listening on".
			Acceptor.set_option(
				asio::detail::socket_option::boolean<SOL_SOCKET, SO_EXCLUSIVEADDRUSE>(true), ignored
			);
#else
			// A restarted driver takes its port back during TIME_WAIT.
			Acceptor.set_option(asio::socket_base::reuse_address(true), ignored);
#endif
			Acceptor.bind(tcp::endpoint(protocol, port), failure);
			if (!failure) {
				Acceptor.listen(asio::socket_base::max_listen_connections, failure);
			}
			if (!failure) {
				Acceptor.non_blocking(true, failure);
			}
			if (failure) {
				return false;
			}
			const tcp::endpoint bound = Acceptor.local_endpoint(failure);
			Port = bound.port();
			return !failure;
		}
	};

	HostListener::HostListener(std::unique_ptr<Socket> socket) : Listening(std::move(socket)) {}

	HostListener::~HostListener() = default;

	std::unique_ptr<HostListener> HostListener::Bind(uint16_t port) {
		auto socket = std::make_unique<Socket>();
		std::error_code failure;
		// IPv4 alone where the machine has no IPv6. A port that is taken fails
		// both, and the second reason is the one worth reading.
		if (!socket->Listen(tcp::v6(), port, failure) && !socket->Listen(tcp::v4(), port, failure)) {
			ENGINE_ERROR("could not listen for hosts on port {}: {}", port, failure.message());
			return nullptr;
		}
		return std::unique_ptr<HostListener>(new HostListener(std::move(socket)));
	}

	uint16_t HostListener::Port() const {
		return Listening->Port;
	}

	std::vector<AcceptedSocket> HostListener::Accept(size_t most) {
		std::vector<AcceptedSocket> accepted;
		for (size_t attempt = 0; attempt < most; ++attempt) {
			tcp::socket socket(Listening->Context);
			tcp::endpoint peer;
			std::error_code failure;
			Listening->Acceptor.accept(socket, peer, failure);
			if (failure == asio::error::would_block || failure == asio::error::try_again) {
				break;
			}
			if (failure) {
				// One connection that died while it waited, or no descriptor to
				// give it. Neither is a reason to stop listening.
				ENGINE_WARN_EVERY(1.0, "could not accept a host: {}", failure.message());
				continue;
			}
			if (auto channel = Adopt(socket)) {
				accepted.push_back({std::move(channel), NumericText(peer.address())});
			}
		}
		return accepted;
	}

	std::chrono::steady_clock::time_point DeadlineAfter(double timeoutSeconds) {
		constexpr double MAXIMUM_SECONDS = 3600.0;
		const double seconds = timeoutSeconds > 0.0 ? std::min(timeoutSeconds, MAXIMUM_SECONDS) : 0.0;
		return std::chrono::steady_clock::now() +
			   std::chrono::duration_cast<std::chrono::steady_clock::duration>(
				   std::chrono::duration<double>(seconds)
			   );
	}

	std::optional<AcceptedSocket>
	Dial(std::string_view address, std::chrono::steady_clock::time_point deadline, std::string &error) {
		const std::optional<HostAndPort> target = Split(address);
		if (!target) {
			error = "'" + std::string(address) + "' is not host:port";
			return std::nullopt;
		}

		asio::io_context context;
		std::error_code failure;
		std::vector<tcp::endpoint> endpoints;
		const asio::ip::address numeric = asio::ip::make_address(target->Host, failure);
		if (!failure) {
			endpoints.emplace_back(numeric, target->Port);
		} else {
			tcp::resolver resolver(context);
			const auto found = resolver.resolve(
				target->Host, std::to_string(target->Port), tcp::resolver::numeric_service, failure
			);
			for (const auto &entry : found) {
				endpoints.push_back(entry.endpoint());
			}
			if (endpoints.empty()) {
				error = "could not resolve '" + target->Host + "': " + failure.message();
				return std::nullopt;
			}
		}

		failure = asio::error::timed_out;
		for (size_t index = 0; index < endpoints.size(); ++index) {
			const auto remaining = deadline - std::chrono::steady_clock::now();
			if (remaining <= std::chrono::steady_clock::duration::zero()) {
				break;
			}
			// An even share of what is left, so an address that swallows
			// packets does not spend the time of the one that answers.
			const auto share = remaining / static_cast<int64_t>(endpoints.size() - index);
			tcp::socket socket(context);
			if (!ConnectWithin(context, socket, endpoints[index], share, failure)) {
				continue;
			}
			AcceptedSocket dialled{Adopt(socket), NumericText(endpoints[index].address())};
			if (dialled.Channel != nullptr) {
				return dialled;
			}
			failure = asio::error::not_connected;
		}
		error = "could not connect to '" + std::string(address) + "': " + failure.message();
		return std::nullopt;
	}

	std::unique_ptr<parallel::Channel>
	DialHost(std::string_view address, double timeoutSeconds, std::string &error) {
		std::optional<AcceptedSocket> dialled = Dial(address, DeadlineAfter(timeoutSeconds), error);
		return dialled ? std::move(dialled->Channel) : nullptr;
	}
}
