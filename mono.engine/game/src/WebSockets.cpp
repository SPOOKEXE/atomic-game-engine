#include <engine/core/Arguments.hpp>
#include <engine/core/Flags.hpp>
#include <engine/core/Log.hpp>
#include <engine/game/WebSockets.hpp>
#include <engine/net/websocket/Client.hpp>
#include <engine/net/websocket/Server.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <map>
#include <memory>
#include <mutex>
#include <span>
#include <utility>

namespace engine::game {
	namespace {
		namespace websocket = net::websocket;
		using script::WebSocketEvent;
		using script::WebSocketHandle;
		using script::WebSocketSendResult;

		constexpr std::string_view CONNECT_FLAG = "script.websocket-connect";
		constexpr std::string_view LISTEN_FLAG = "script.websocket-listen";
		constexpr std::string_view ORIGIN_FLAG = "script.websocket-origins";

		constexpr std::array<core::FlagDescription, 3> SOCKET_FLAGS{{
			{CONNECT_FLAG,
			 core::FlagKind::List,
			 "",
			 "A HOST:PORT game scripts may open a WebSocket to, or HOST:* for any port. Repeat the key for "
			 "more. None by default"},
			{LISTEN_FLAG,
			 core::FlagKind::List,
			 "",
			 "A PORT game scripts may listen on for WebSockets, on 127.0.0.1 unless written ADDRESS:PORT. "
			 "Zero is any free port. Repeat the key for more. None by default"},
			{ORIGIN_FLAG,
			 core::FlagKind::List,
			 "",
			 "A browser origin whose pages may connect to a script's WebSocket server, or * for any. Repeat "
			 "the key for more. None by default"},
		}};

		// One command-line option and the setting it is a shorter spelling of.
		struct SocketOption {
			std::string_view Name;
			std::string_view Value;
			std::string_view Description;
			std::string_view Flag;
		};
		constexpr std::array<SocketOption, 3> SOCKET_OPTIONS{{
			{"websocket-connect",
			 "HOST:PORT",
			 "Let game scripts open a WebSocket to this host. Repeatable (default: none)",
			 CONNECT_FLAG},
			{"websocket-listen",
			 "PORT",
			 "Let game scripts listen for WebSockets on this port of 127.0.0.1, or on ADDRESS:PORT. "
			 "Repeatable (default: none)",
			 LISTEN_FLAG},
			{"websocket-origin",
			 "ORIGIN",
			 "Let web pages of this origin connect to a script's WebSocket server. Repeatable (default: "
			 "none)",
			 ORIGIN_FLAG},
		}};

		std::string LowerHost(std::string_view host) {
			std::string lowered(host);
			std::ranges::transform(lowered, lowered.begin(), [](char c) {
				return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
			});
			return lowered;
		}

		std::optional<uint16_t> ReadPort(std::string_view text) {
			uint16_t port = 0;
			const auto read = std::from_chars(text.data(), text.data() + text.size(), port);
			if (read.ec != std::errc() || read.ptr != text.data() + text.size()) return std::nullopt;
			return port;
		}

		std::string DestinationText(std::string_view host, uint16_t port) {
			const bool bracketed = host.find(':') != std::string_view::npos;
			return (bracketed ? "[" + std::string(host) + "]" : std::string(host)) + ":" +
				   (port == 0 ? "*" : std::to_string(port));
		}

		// A handle holds which of the bridge's owners has the connection, and
		// the number that owner gave it. The client is owner zero, and a
		// listener's own handle is its owner number with no connection.
		constexpr unsigned OWNER_SHIFT = 40;

		constexpr uint64_t OwnerOf(WebSocketHandle handle) {
			return handle >> OWNER_SHIFT;
		}
		constexpr websocket::ConnectionId ConnectionOf(WebSocketHandle handle) {
			return handle & ((uint64_t(1) << OWNER_SHIFT) - 1);
		}
		constexpr WebSocketHandle HandleFor(uint64_t owner, websocket::ConnectionId connection) {
			return owner << OWNER_SHIFT | connection;
		}

		// What the socket threads leave for the next heartbeat.
		class Mailbox {
		  public:
			explicit Mailbox(const WebSocketLimits &limits) : Limits(limits) {}

			// The callbacks for one owner's connections. They hold no owner, only
			// this, and so may run before the owner is stored anywhere.
			websocket::Callbacks For(uint64_t owner) {
				return {
					.Open = [this, owner](
								websocket::ConnectionId id, const websocket::OpenInfo &info
							) { return Open(owner, HandleFor(owner, id), info); },
					.Message = [this, owner](
								   websocket::ConnectionId id, std::span<const std::byte> payload, bool binary
							   ) { return Message(HandleFor(owner, id), payload, binary); },
					.Close = [this, owner](
								 websocket::ConnectionId id, const websocket::CloseInfo &info
							 ) { Close(HandleFor(owner, id), info); },
				};
			}

			// Starts an outbound connection with `dial` and counts it, or says the
			// world has too many. Held locked across `dial`, so that its end
			// cannot be reported before it is known.
			template <class Dial> WebSocketHandle AddOutbound(std::string &error, Dial &&dial) {
				const std::lock_guard lock(Guard);
				if (Waiting.size() >= Limits.MaximumConnections) {
					error = "this world already has " + std::to_string(Limits.MaximumConnections) +
							" WebSocket connections, which is all it may have";
					return 0;
				}
				const websocket::ConnectionId id = dial();
				if (id == 0) return 0;
				Waiting.emplace(HandleFor(0, id), 0);
				return HandleFor(0, id);
			}

			// Reports the clients of a listener that is gone.
			void EndOwner(uint64_t owner) {
				const std::lock_guard lock(Guard);
				const auto first = Waiting.lower_bound(HandleFor(owner, 0));
				const auto last = Waiting.lower_bound(HandleFor(owner + 1, 0));
				for (auto peer = first; peer != last; ++peer) {
					Events.push_back({
						.What = WebSocketEvent::Kind::Closed,
						.Socket = peer->first,
						.Code = websocket::close::GOING_AWAY,
						.Reason = "the server closed",
					});
				}
				Waiting.erase(first, last);
			}

			void Take(std::vector<WebSocketEvent> &into) {
				std::vector<WebSocketEvent> taken;
				{
					const std::lock_guard lock(Guard);
					taken.swap(Events);
					TotalWaiting = 0;
					for (auto &[handle, waiting] : Waiting)
						waiting = 0;
				}
				into.insert(
					into.end(), std::make_move_iterator(taken.begin()), std::make_move_iterator(taken.end())
				);
			}

		  private:
			// Whether `cost` more bytes may wait. Called locked.
			bool Admit(size_t &waiting, size_t cost) {
				if (waiting != 0 && (waiting + cost > Limits.MaximumWaitingBytes ||
									 TotalWaiting + cost > Limits.MaximumTotalWaitingBytes))
					return false;
				waiting += cost;
				TotalWaiting += cost;
				return true;
			}

			bool Open(uint64_t owner, WebSocketHandle handle, const websocket::OpenInfo &info) {
				const std::lock_guard lock(Guard);
				const bool outbound = owner == 0;
				if (!outbound) {
					// A client that comes and goes costs an event each time, so
					// the total bounds them as it bounds messages.
					if (Waiting.size() >= Limits.MaximumConnections ||
						TotalWaiting + sizeof(WebSocketEvent) > Limits.MaximumTotalWaitingBytes)
						return false;
					size_t &waiting = Waiting.emplace(handle, 0).first->second;
					(void)Admit(waiting, sizeof(WebSocketEvent));
				}
				Events.push_back({
					.What = outbound ? WebSocketEvent::Kind::Opened : WebSocketEvent::Kind::Accepted,
					.Socket = handle,
					.Server = outbound ? 0 : HandleFor(owner, 0),
					.Remote = info.Remote.Text(),
					.Target = info.Target,
				});
				return true;
			}

			bool Message(WebSocketHandle handle, std::span<const std::byte> payload, bool binary) {
				const std::lock_guard lock(Guard);
				const auto peer = Waiting.find(handle);
				if (peer == Waiting.end()) return false;
				if (!Admit(peer->second, payload.size() + sizeof(WebSocketEvent))) return false;
				Events.push_back({
					.What = WebSocketEvent::Kind::Message,
					.Socket = handle,
					.Data = {reinterpret_cast<const char *>(payload.data()), payload.size()},
					.Binary = binary,
				});
				return true;
			}

			void Close(WebSocketHandle handle, const websocket::CloseInfo &info) {
				const std::lock_guard lock(Guard);
				// One turned away as it opened was never anybody's.
				if (Waiting.erase(handle) == 0) return;
				Events.push_back({
					.What = WebSocketEvent::Kind::Closed,
					.Socket = handle,
					.Code = info.Code,
					.Reason = info.Reason,
					.Clean = info.Clean,
					.Error = info.Error,
				});
			}

			const WebSocketLimits Limits;
			std::mutex Guard;
			std::vector<WebSocketEvent> Events;
			size_t TotalWaiting = 0;
			// Every connection there is, in the order of its handle, and the
			// bytes of it that wait in `Events`.
			std::map<WebSocketHandle, size_t> Waiting;
		};

		class SocketBridge final : public script::WebSocketBridge {
		  public:
			SocketBridge(WebSocketAccess access, const WebSocketLimits &limits)
				: Access(std::move(access)), Limits(limits), Arrivals(limits) {}

			size_t MaximumMessageBytes() const override {
				return Limits.MaximumMessageBytes;
			}

			WebSocketHandle Connect(const script::WebSocketConnect &request, std::string &error) override {
				const std::string host = LowerHost(request.Host);
				const bool allowed = std::ranges::any_of(Access.Destinations, [&](const auto &one) {
					return one.Host == host && (one.Port == 0 || one.Port == request.Port);
				});
				if (!allowed) {
					const std::string wanted = DestinationText(host, request.Port);
					error = "this host does not allow a WebSocket to " + wanted +
							". The person running it allows it with --websocket-connect " + wanted;
					return 0;
				}

				websocket::ConnectRequest dialled{
					.Host = request.Host,
					.Port = request.Port,
					.Target = request.Target,
					.Timeout = Limits.ConnectTimeout,
					.MaximumMessageBytes = Smaller(request.MaximumMessageBytes, Limits.MaximumMessageBytes),
				};
				if (request.TimeoutSeconds > 0.0)
					dialled.Timeout = std::min(
						dialled.Timeout,
						std::chrono::ceil<std::chrono::milliseconds>(
							std::chrono::duration<double>(request.TimeoutSeconds)
						)
					);
				if (Outbound == nullptr) {
					websocket::ClientSettings settings;
					settings.MaximumConnections = Limits.MaximumConnections;
					settings.Limits.HandshakeTimeout = Limits.ConnectTimeout;
					settings.Limits.MaximumMessageBytes = Limits.MaximumMessageBytes;
					Outbound = websocket::MakeClient(Arrivals.For(0), settings);
				}
				return Arrivals.AddOutbound(error, [&] { return Outbound->Connect(dialled, &error); });
			}

			WebSocketHandle
			Listen(const script::WebSocketListen &request, uint16_t &port, std::string &error) override {
				const auto allowed = std::ranges::find(Access.Listeners, request.Port, &net::Endpoint::Port);
				if (allowed == Access.Listeners.end()) {
					const std::string wanted = std::to_string(request.Port);
					error = "this host does not allow listening on port " + wanted +
							". The person running it allows it with --websocket-listen " + wanted;
					return 0;
				}
				if (Inbound.size() >= Limits.MaximumListeners) {
					error = "this world already has " + std::to_string(Limits.MaximumListeners) +
							" WebSocket servers, which is all it may have";
					return 0;
				}

				websocket::ServerSettings settings;
				settings.MaximumConnections = Smaller(request.MaximumClients, Limits.MaximumConnections);
				settings.Limits.MaximumMessageBytes =
					Smaller(request.MaximumMessageBytes, Limits.MaximumMessageBytes);
				settings.Origins = Access.Origins;
				const uint64_t owner = NextOwner++;
				auto server = websocket::Listen(*allowed, Arrivals.For(owner), settings, &error);
				if (server == nullptr) return 0;
				const net::Endpoint local = server->Local();
				ENGINE_INFO("a script listens for WebSockets on {}", local.Text());
				port = local.Port;
				Inbound.emplace(owner, std::move(server));
				return HandleFor(owner, 0);
			}

			WebSocketSendResult
			Send(WebSocketHandle socket, std::span<const std::byte> payload, bool binary) override {
				switch (Post(socket, payload, binary)) {
				case websocket::SendResult::Sent:
					return WebSocketSendResult::Sent;
				case websocket::SendResult::NotOpen:
				case websocket::SendResult::QueueFull:
					return WebSocketSendResult::NotOpen;
				case websocket::SendResult::TooLarge:
					return WebSocketSendResult::TooLarge;
				case websocket::SendResult::InvalidText:
					return WebSocketSendResult::InvalidText;
				}
				return WebSocketSendResult::NotOpen;
			}

			void Close(WebSocketHandle socket, uint16_t code, std::string_view reason) override {
				if (OwnerOf(socket) == 0) {
					if (Outbound != nullptr) Outbound->Close(ConnectionOf(socket), code, reason);
				} else if (const auto found = Inbound.find(OwnerOf(socket)); found != Inbound.end()) {
					found->second->Close(ConnectionOf(socket), code, reason);
				}
			}

			void CloseServer(WebSocketHandle server) override {
				// Joins its thread, so nothing of it can arrive after this.
				if (Inbound.erase(OwnerOf(server)) != 0) Arrivals.EndOwner(OwnerOf(server));
			}

			void Take(std::vector<WebSocketEvent> &into) override {
				Arrivals.Take(into);
			}

		  private:
			// What a script asked for, or the host's limit if that is less or it
			// asked for nothing.
			static size_t Smaller(size_t asked, size_t limit) {
				return asked == 0 ? limit : std::min(asked, limit);
			}

			websocket::SendResult
			Post(WebSocketHandle socket, std::span<const std::byte> payload, bool binary) {
				if (OwnerOf(socket) == 0)
					return Outbound == nullptr ? websocket::SendResult::NotOpen
											   : Outbound->Send(ConnectionOf(socket), payload, binary);
				const auto found = Inbound.find(OwnerOf(socket));
				return found == Inbound.end() ? websocket::SendResult::NotOpen
											  : found->second->Send(ConnectionOf(socket), payload, binary);
			}

			const WebSocketAccess Access;
			const WebSocketLimits Limits;
			// Before the owners, whose threads write to it until they are joined.
			Mailbox Arrivals;
			std::unique_ptr<websocket::Client> Outbound;
			std::map<uint64_t, std::unique_ptr<websocket::Server>> Inbound;
			uint64_t NextOwner = 1;
		};
	}

	bool WebSocketAccess::AddDestination(std::string_view text, std::string &error) {
		const size_t colon = text.rfind(':');
		std::string_view host = text.substr(0, std::min(colon, text.size()));
		const std::string_view port = colon == std::string_view::npos ? "" : text.substr(colon + 1);
		const bool bracketed = host.size() > 2 && host.front() == '[' && host.back() == ']';
		if (bracketed) host = host.substr(1, host.size() - 2);

		const std::optional<uint16_t> number = port == "*" ? 0 : ReadPort(port);
		// A `*` host is refused with the rest: any host is every machine on this
		// network, which nobody means by it.
		if (host.empty() || host.find_first_of("/*@[] \t") != std::string_view::npos ||
			(host.find(':') != std::string_view::npos) != bracketed || !number ||
			(*number == 0 && port != "*")) {
			error = "'" + std::string(text) +
					"' is not a place scripts may connect to: write HOST:PORT, or HOST:* for any port, "
					"without ws:// and with an IPv6 address in [ ]";
			return false;
		}
		Destinations.push_back({LowerHost(host), *number});
		return true;
	}

	bool WebSocketAccess::AddListener(std::string_view text, std::string &error) {
		const std::optional<uint16_t> port = ReadPort(text);
		const std::optional<net::Endpoint> local =
			port ? net::Endpoint::LoopbackIPv4(*port) : net::Endpoint::Parse(text);
		if (!local) {
			error = "'" + std::string(text) +
					"' is not a place scripts may listen: write PORT, or ADDRESS:PORT with the address in "
					"numbers";
			return false;
		}
		// A script names only the port, so two addresses for one would leave it
		// to chance which it got.
		if (std::ranges::find(Listeners, local->Port, &net::Endpoint::Port) != Listeners.end()) {
			error = "port " + std::to_string(local->Port) + " is allowed to scripts' WebSockets twice";
			return false;
		}
		Listeners.push_back(*local);
		return true;
	}

	bool WebSocketAccess::AddOrigin(std::string_view text, std::string &error) {
		const size_t scheme = text.find("://");
		const bool whole = scheme != std::string_view::npos && scheme != 0 && scheme + 3 < text.size() &&
						   text.find_first_of("/ \t*", scheme + 3) == std::string_view::npos;
		if (text != "*" && text != "null" && !whole) {
			error = "'" + std::string(text) +
					"' is not a browser origin: write it as https://example.com, with the port if it has "
					"one and no path, or * for any";
			return false;
		}
		Origins.emplace_back(text);
		return true;
	}

	std::vector<std::string> WebSocketAccess::CommandLine() const {
		// An empty list is said too, so that the other program's own environment
		// cannot add what this one does not allow.
		std::vector<std::string> line;
		if (Destinations.empty()) line.emplace_back("--websocket-connect=");
		for (const Destination &one : Destinations)
			line.push_back("--websocket-connect=" + DestinationText(one.Host, one.Port));
		if (Listeners.empty()) line.emplace_back("--websocket-listen=");
		for (const net::Endpoint &one : Listeners)
			line.push_back("--websocket-listen=" + one.Text());
		if (Origins.empty()) line.emplace_back("--websocket-origin=");
		for (const std::string &one : Origins)
			line.push_back("--websocket-origin=" + one);
		return line;
	}

	std::optional<WebSocketAccess> WebSocketAccess::FromFlags(std::string &error) {
		WebSocketAccess access;
		// A program that declared none of them allows nothing.
		if (!core::Flags::Has(CONNECT_FLAG)) return access;
		using Add = bool (WebSocketAccess::*)(std::string_view, std::string &);
		for (const auto &[flag, add] : std::array<std::pair<std::string_view, Add>, 3>{{
				 {CONNECT_FLAG, &WebSocketAccess::AddDestination},
				 {LISTEN_FLAG, &WebSocketAccess::AddListener},
				 {ORIGIN_FLAG, &WebSocketAccess::AddOrigin},
			 }}) {
			const core::Flag given(flag);
			for (const std::string &item : given.Items()) {
				if (!(access.*add)(item, error)) {
					error = std::string(flag) + ": " + error;
					return std::nullopt;
				}
			}
		}
		for (const Destination &one : access.Destinations)
			ENGINE_INFO("scripts may open WebSockets to {}", DestinationText(one.Host, one.Port));
		for (const net::Endpoint &one : access.Listeners)
			ENGINE_INFO("scripts may listen for WebSockets on {}", one.Text());
		return access;
	}

	bool DeclareWebSocketOptions(core::Arguments &arguments) {
		for (const SocketOption &option : SOCKET_OPTIONS)
			arguments.Value(option.Name, option.Value, option.Description);
		return core::Flags::Declare(SOCKET_FLAGS);
	}

	void ApplyWebSocketOptions(const core::Arguments &arguments) {
		for (const SocketOption &option : SOCKET_OPTIONS)
			for (const std::string_view given : arguments.GetAll(option.Name))
				(void)core::Flags::Set(option.Flag, given, core::FlagSource::CommandLine);
	}

	script::WebSocketBridgeFactory
	MakeWebSocketFactory(const WebSocketAccess &access, const WebSocketLimits &limits) {
		if (access.IsEmpty()) return {};
		return [access, limits] { return std::make_unique<SocketBridge>(access, limits); };
	}
}
