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

		std::optional<uint16_t> ReadPort(std::string_view text) {
			uint16_t port = 0;
			const auto read = std::from_chars(text.data(), text.data() + text.size(), port);
			if (read.ec != std::errc() || read.ptr != text.data() + text.size()) return std::nullopt;
			return port;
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
					// A client that comes and goes costs two events each time, with
					// the path and the reason it chose, so the total bounds them as
					// it bounds messages.
					const size_t cost = 2 * sizeof(WebSocketEvent) + info.Target.size() +
										websocket::MAXIMUM_CLOSE_REASON_BYTES;
					if (Waiting.size() >= Limits.MaximumConnections ||
						TotalWaiting + cost > Limits.MaximumTotalWaitingBytes)
						return false;
					size_t &waiting = Waiting.emplace(handle, 0).first->second;
					(void)Admit(waiting, cost);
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
			SocketBridge(
				WebSocketAccess access,
				const WebSocketLimits &limits,
				std::shared_ptr<const net::tls::Trust> trust
			)
				: Access(std::move(access)), Limits(limits), Trust(std::move(trust)), Arrivals(limits) {}

			size_t MaximumMessageBytes() const override {
				return Limits.MaximumMessageBytes;
			}

			WebSocketHandle Connect(const script::WebSocketConnect &request, std::string &error) override {
				const Destination wanted{request.Host, request.Port};
				if (!Allows(Access.Destinations, wanted)) {
					error = "this host does not allow a WebSocket to " + wanted.Text() +
							". The person running it allows it with --websocket-connect " + wanted.Text();
					return 0;
				}

				websocket::ConnectRequest dialled{
					.Host = request.Host,
					.Port = request.Port,
					.Secure = request.Secure,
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
					settings.Trust = Trust;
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
			const std::shared_ptr<const net::tls::Trust> Trust;
			// Before the owners, whose threads write to it until they are joined.
			Mailbox Arrivals;
			std::unique_ptr<websocket::Client> Outbound;
			std::map<uint64_t, std::unique_ptr<websocket::Server>> Inbound;
			uint64_t NextOwner = 1;
		};
	}

	bool WebSocketAccess::AddDestination(std::string_view text, std::string &error) {
		return game::AddDestination(Destinations, text, error);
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

	script::WebSocketBridgeFactory MakeWebSocketFactory(
		const WebSocketAccess &access,
		const WebSocketLimits &limits,
		std::shared_ptr<const net::tls::Trust> trust
	) {
		if (access.IsEmpty()) return {};
		return [access, limits, trust = std::move(trust)] {
			return std::make_unique<SocketBridge>(access, limits, trust);
		};
	}
}
