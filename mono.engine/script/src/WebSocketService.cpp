// `WebSocketService`: a script's one way to open a socket.
//
// ## Who decides what a script may reach
//
// **The person who runs the program, on its command line, and nobody else.** A
// place file, a script and a server a client joined are all things somebody else
// wrote, so none of them can turn this on or widen it. With no option given a
// script reaches nothing and is told so. The list is of exact `host:port` pairs
// to connect to and exact ports to listen on, and a listening port is on
// loopback unless the option names another address.
//
// **Only a server has sockets.** A game's scripts run on every player's machine,
// inside that player's network, and nobody there agreed to it. So a client, and a
// single-player run that is both, refuses whatever its host passes:
// `WebSockets::SetFactory` drops the factory.
//
// **The list is enforced where the socket is opened, not here.** This file checks
// that a URL is a URL. `game::WebSocketAccess` holds the list and is the only
// thing that calls `net`, so a mistake in this file cannot open an address the
// host did not name. It also refuses a listed name whose DNS answer is this
// machine or its network link: whoever owns a name's DNS must not be able to
// point a server at its own admin port.
//
// **`wss://` is refused and never downgraded.** The engine's TLS checks one
// pinned game server inside QUIC. It has no certificate store and cannot check a
// public server, and a `wss` that checked nothing would be a lie in the URL. Put
// a TLS proxy beside the server and connect to that.
//
// ## When a script hears about it
//
// The sockets run on other threads. What they receive waits in a bounded queue
// and reaches scripts inside `Heartbeat`, in the order it happened, beside
// RemoteEvents. Nothing else in a tick can see it.
//
// **A recording does not hold what arrived**, the same as it does not hold a
// listening server's players. So a replay opens no sockets: `Connect` and
// `Listen` refuse, exactly as they do with no option given, and a recording made
// with sockets allowed is written without the end state a replay is compared to.
//
// @tier L9 · shared

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/EnumTable.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/ScriptCall.hpp>
#include <engine/script/ServiceSurface.hpp>
#include <engine/script/WebSockets.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <string>
#include <utility>

namespace engine::script {
	namespace {
		constexpr size_t MAXIMUM_URL_BYTES = 2048;
		constexpr size_t MAXIMUM_REASON_BYTES = 123;
		constexpr size_t OPTIONS_READ_BYTES = 4096;
		constexpr uint16_t NORMAL_CLOSE = 1000;

		constexpr std::array<std::string_view, 4> STATE_NAMES{"Connecting", "Open", "Closing", "Closed"};

		[[noreturn]] void RefuseSocket(ScriptCall &call, const std::string &message) {
			call.Raise(message.c_str());
			std::abort();
		}

		// A connection belongs to the run that opened it.
		template <class T> void WriteNoSockets(core::ByteWriter &, const void *, size_t) {}

		template <class T> void ReadClosedSockets(core::ByteReader &, void *destination, size_t count) {
			std::fill_n(static_cast<T *>(destination), count, T{});
		}

		WebSocketBridge &RequireBridge(ScriptCall &call, const char *method) {
			if (call.Role().Client || !call.Role().Server)
				RefuseSocket(
					call,
					std::string(method) +
						": only a server's scripts have WebSockets, and this is a client. Use a RemoteEvent "
						"to have the server do it"
				);
			WebSocketBridge *bridge = call.Sockets().Bridge();
			if (bridge == nullptr)
				RefuseSocket(
					call,
					std::string(method) +
						": this host allows no WebSockets. The person running it allows them with "
						"--websocket-connect HOST:PORT and --websocket-listen PORT"
				);
			return *bridge;
		}

		// A whole number from `least` to `most`, or a refusal that says so.
		double
		WholeNumber(ScriptCall &call, double value, double least, double most, const std::string &what) {
			if (!(value >= least && value <= most) || std::floor(value) != value)
				RefuseSocket(
					call,
					what + " is a whole number from " + std::to_string(static_cast<int64_t>(least)) + " to " +
						std::to_string(static_cast<int64_t>(most))
				);
			return value;
		}

		// The numbers of an options table, each passed to `take`, which answers
		// whether it knows the name. An unknown one is refused: a misspelt limit
		// that did nothing would look like one that worked.
		template <class Take>
		void ReadOptions(ScriptCall &call, size_t index, const std::string &method, Take &&take) {
			if (call.IsNil(index)) return;
			ScriptValue options;
			CodecStatus why = CodecStatus::Ok;
			if (!call.ReadBoundedValue(index, options, why, OPTIONS_READ_BYTES) ||
				(options.Tag != ValueTag::Map && (options.Tag != ValueTag::Array || !options.Items.empty())))
				RefuseSocket(call, method + "'s options are a table of numbers");
			for (const auto &[name, value] : options.Entries) {
				if (value.Tag == ValueTag::Nil) continue;
				if (value.Tag != ValueTag::Number)
					RefuseSocket(call, method + "'s option '" + name + "' is not a number");
				if (!take(name, value.Number)) RefuseSocket(call, method + " has no option '" + name + "'");
			}
		}

		// Splits `ws://host:port/path?query`, or says what is wrong with it.
		const char *ReadUrl(std::string_view url, WebSocketConnect &out) {
			const size_t separator = url.find("://");
			if (separator == std::string_view::npos) return "a WebSocket URL starts with ws://";
			std::string scheme(url.substr(0, separator));
			std::ranges::transform(scheme, scheme.begin(), [](char c) {
				return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
			});
			if (scheme == "wss")
				return "wss:// is not supported: this engine cannot verify a server's certificate, and does "
					   "not connect without doing so. Use ws:// to a TLS proxy the host trusts";
			if (scheme != "ws") return "a WebSocket URL starts with ws://";

			std::string_view rest = url.substr(separator + 3);
			const size_t authorityEnd = std::min(rest.find_first_of("/?#"), rest.size());
			std::string_view authority = rest.substr(0, authorityEnd);
			rest.remove_prefix(authorityEnd);
			if (rest.find('#') != std::string_view::npos) return "a WebSocket URL has no #fragment";
			if (authority.find('@') != std::string_view::npos)
				return "a WebSocket URL has no user name or password";

			std::string_view port;
			if (authority.starts_with('[')) {
				const size_t close = authority.find(']');
				if (close == std::string_view::npos) return "the URL's address has no closing ]";
				out.Host = authority.substr(1, close - 1);
				if (out.Host.find(':') == std::string::npos) return "only an IPv6 address goes in [ ]";
				port = authority.substr(close + 1);
				if (!port.empty() && port.front() != ':') return "the URL's port does not follow its address";
			} else {
				const size_t colon = std::min(authority.find(':'), authority.size());
				out.Host = authority.substr(0, colon);
				port = authority.substr(colon);
			}
			if (out.Host.empty()) return "the URL names no host";
			if (!port.empty()) {
				port.remove_prefix(1);
				uint16_t number = 0;
				const auto read = std::from_chars(port.data(), port.data() + port.size(), number);
				if (read.ec != std::errc() || read.ptr != port.data() + port.size() || number == 0)
					return "the URL's port is not a number from 1 to 65535";
				out.Port = number;
			}
			out.Target = rest.starts_with('/') ? std::string(rest) : "/" + std::string(rest);
			return nullptr;
		}

		// `WebSocketService:Connect(url, options?)` -> WebSocket
		void Connect(ScriptCall &call) {
			const std::string url = call.AsBoundedString(0, MAXIMUM_URL_BYTES);
			WebSocketConnect request;
			if (const char *wrong = ReadUrl(url, request); wrong != nullptr)
				RefuseSocket(call, std::string("WebSocketService:Connect: ") + wrong);
			ReadOptions(call, 1, "WebSocketService:Connect", [&](std::string_view name, double value) {
				if (name == "ConnectTimeout") {
					if (!(value > 0.0 && value <= 3600.0))
						call.Raise("ConnectTimeout is in seconds, above 0 and at most 3600");
					request.TimeoutSeconds = value;
				} else if (name == "MaximumMessageBytes") {
					request.MaximumMessageBytes =
						static_cast<size_t>(WholeNumber(call, value, 1, 1 << 30, "MaximumMessageBytes"));
				} else {
					return false;
				}
				return true;
			});

			WebSocketBridge &bridge = RequireBridge(call, "WebSocketService:Connect");
			std::string error;
			const WebSocketHandle handle = bridge.Connect(request, error);
			if (handle == 0) RefuseSocket(call, "WebSocketService:Connect: " + error);
			const ecs::Entity socket = call.Sockets().AddSocket(
				call.World(), call.Source(), handle, {.State = WebSocketState::Connecting, .Url = url}
			);
			if (socket == ecs::NULL_ENTITY) call.Raise("could not create a WebSocket in this world");
			call.ReturnInstance(socket);
		}

		// `WebSocketService:Listen(port, options?)` -> WebSocketServer
		void Listen(ScriptCall &call) {
			WebSocketListen request;
			request.Port = static_cast<uint16_t>(
				WholeNumber(call, call.AsNumber(0), 0, 65535, "WebSocketService:Listen: a port")
			);
			ReadOptions(call, 1, "WebSocketService:Listen", [&](std::string_view name, double value) {
				if (name == "MaximumClients")
					request.MaximumClients =
						static_cast<size_t>(WholeNumber(call, value, 1, 1 << 30, "MaximumClients"));
				else if (name == "MaximumMessageBytes")
					request.MaximumMessageBytes =
						static_cast<size_t>(WholeNumber(call, value, 1, 1 << 30, "MaximumMessageBytes"));
				else
					return false;
				return true;
			});

			WebSocketBridge &bridge = RequireBridge(call, "WebSocketService:Listen");
			std::string error;
			uint16_t port = 0;
			const WebSocketHandle handle = bridge.Listen(request, port, error);
			if (handle == 0) RefuseSocket(call, "WebSocketService:Listen: " + error);
			const ecs::Entity server = call.Sockets().AddServer(call.World(), call.Source(), handle, port);
			if (server == ecs::NULL_ENTITY) call.Raise("could not create a WebSocketServer in this world");
			call.ReturnInstance(server);
		}

		// `socket:Send(data, binary?)` -> whether it was queued. Text is sent as
		// text and a buffer as binary, unless `binary` says otherwise.
		void Send(ScriptCall &call) {
			if (!call.World().Has<WebSocket>(call.Subject())) call.Raise("Send needs a WebSocket");
			WebSocketBridge *bridge = call.Sockets().Bridge();
			const size_t limit = bridge == nullptr ? 0 : bridge->MaximumMessageBytes();
			const bool text = call.IsString(0);
			const bool binary = call.OptionalBoolean(1, !text);
			const WebSocketHandle handle = call.Sockets().Find(call.Subject());

			// Read even when the socket is closed, so that a wrong argument is told
			// to its author the first time and not once the peer has gone.
			std::string words;
			std::vector<std::byte> bytes;
			const size_t readable = limit == 0 ? CODEC_MAX_BYTES : limit;
			if (text)
				words = call.AsBoundedString(0, readable);
			else
				bytes = call.AsBytes(0, readable);
			if (bridge == nullptr || handle == 0) {
				call.ReturnBoolean(false);
				return;
			}
			switch (bridge->Send(handle, text ? std::as_bytes(std::span(words)) : std::span(bytes), binary)) {
			case WebSocketSendResult::Sent:
				call.ReturnBoolean(true);
				return;
			case WebSocketSendResult::NotOpen:
				call.ReturnBoolean(false);
				return;
			case WebSocketSendResult::TooLarge:
				RefuseSocket(call, "Send: the message is over this connection's MaximumMessageBytes");
			case WebSocketSendResult::InvalidText:
				RefuseSocket(call, "Send: a text message must be UTF-8. Pass true to send it as binary");
			}
		}

		// `socket:Close(code?, reason?)` and `server:Close()`.
		void Close(ScriptCall &call) {
			const ecs::Store &store = call.World();
			if (store.Has<WebSocketServer>(call.Subject())) {
				call.Sockets().Close(call.World(), call.Subject(), NORMAL_CLOSE, {});
				return;
			}
			if (!store.Has<WebSocket>(call.Subject()))
				call.Raise("Close needs a WebSocket or a WebSocketServer");
			const double code = call.IsNil(0) ? NORMAL_CLOSE : call.AsNumber(0);
			if (code != NORMAL_CLOSE && !(code >= 3000 && code <= 4999 && std::floor(code) == code))
				call.Raise("a close code is 1000, or 3000 to 4999. The others belong to the protocol");
			const std::string reason =
				call.IsNil(1) ? std::string() : call.AsBoundedString(1, MAXIMUM_REASON_BYTES);
			call.Sockets().Close(call.World(), call.Subject(), static_cast<uint16_t>(code), reason);
		}

		constexpr std::array<ServiceMethod, 2> SERVICE_METHODS{{
			{"Connect", Connect},
			{"Listen", Listen},
		}};

		// One row each for two classes, so the class is checked inside.
		constexpr std::array<InstanceMethod, 2> INSTANCE_METHODS{{
			{"Send", Send},
			{"Close", Close},
		}};

		struct SignalRow {
			std::string_view Name;
			SignalKind Kind;
			bool Server;
		};
		constexpr std::array<SignalRow, 5> SIGNALS{{
			{"ClientConnected", SignalKind::WebSocketClientConnected, true},
			{"Closed", SignalKind::WebSocketClosed, false},
			{"Error", SignalKind::WebSocketError, false},
			{"MessageReceived", SignalKind::WebSocketMessageReceived, false},
			{"Opened", SignalKind::WebSocketOpened, false},
		}};

		constexpr ecs::PropertyDoc SOCKET_PROPERTY_DOCS[] = {
			{"State", "Read-only: Connecting, Open, Closing or Closed."},
			{"Url", "Read-only: the URL it connects to, or the path a client asked a server for."},
			{"RemoteAddress", "Read-only: the peer's address and port, empty until the socket is open."},
		};
		constexpr ecs::PropertyDoc SERVER_PROPERTY_DOCS[] = {
			{"Port", "Read-only: the port it listens on, or 0 once closed."},
		};

		// A property a script reads off `Component` and nobody writes.
		template <class Component, class Value, class Read>
		ecs::PropertyDescriptor ReadOnly(std::string_view name, ecs::PropertyType type, Read) {
			ecs::PropertyDescriptor property;
			property.Name = core::Name(name);
			property.Type = type;
			property.Size = sizeof(Value);
			property.Kind = ecs::PropertyKind::Computed;
			property.Writable = false;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Component>()});
			property.Writes = &ecs::ComponentSet::Intern({});
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) {
				const Component *held = store.Get<Component>(instance);
				if (held == nullptr) return false;
				*static_cast<Value *>(out) = Read{}(*held);
				return true;
			};
			property.Set = [](ecs::Store &, ecs::Entity, const void *) { return false; };
			return property;
		}

		ecs::ClassId RegisterSocketClass(
			std::string_view name,
			ecs::ComponentId component,
			std::span<const ecs::PropertyDescriptor> properties,
			std::span<const ecs::PropertyDoc> docs
		) {
			const ecs::ClassId id = ecs::Classes::Register(
				name, ecs::Classes::Find(core::Name("Instance")), std::array{component}
			);
			ecs::Classes::SetCreatable(id, false);
			ecs::Classes::SetStudioVisible(id, false);
			for (const ecs::PropertyDescriptor &property : properties) {
				ecs::Classes::Computed(id, property);
				(void)ecs::Classes::SetPropertiesTag(id, property.Name.Text(), core::Name("Data"));
			}
			ecs::Classes::Document(id, docs);
			return id;
		}
	}

	void RegisterWebSocketComponents() {
		ecs::Components::Register<WebSocket>(
			"script.WebSocket", WriteNoSockets<WebSocket>, ReadClosedSockets<WebSocket>
		);
		ecs::Components::Register<WebSocketServer>(
			"script.WebSocketServer", WriteNoSockets<WebSocketServer>, ReadClosedSockets<WebSocketServer>
		);
	}

	void RegisterWebSocketClasses() {
		ecs::EnumTable::Register("WebSocketState", STATE_NAMES);

		auto state = ReadOnly<WebSocket, core::Name>(
			"State", ecs::PropertyType::Enum, decltype([](const WebSocket &socket) {
				return ecs::EnumTable::MemberAt(
					core::Name("WebSocketState"), static_cast<size_t>(socket.State)
				);
			}){}
		);
		state.EnumName = core::Name("WebSocketState");
		RegisterSocketClass(
			"WebSocket",
			ecs::Components::Of<WebSocket>(),
			std::array{
				state,
				ReadOnly<WebSocket, std::string>(
					"Url", ecs::PropertyType::String, decltype([](const WebSocket &socket) {
						return socket.Url;
					}){}
				),
				ReadOnly<WebSocket, std::string>(
					"RemoteAddress", ecs::PropertyType::String, decltype([](const WebSocket &socket) {
						return socket.RemoteAddress;
					}){}
				),
			},
			SOCKET_PROPERTY_DOCS
		);
		RegisterSocketClass(
			"WebSocketServer",
			ecs::Components::Of<WebSocketServer>(),
			std::array{ReadOnly<WebSocketServer, int32_t>(
				"Port", ecs::PropertyType::Int32, decltype([](const WebSocketServer &server) {
					return static_cast<int32_t>(server.Port);
				}){}
			)},
			SERVER_PROPERTY_DOCS
		);
	}

	bool IsWebSocketSignalName(std::string_view name) {
		return std::ranges::find(SIGNALS, name, &SignalRow::Name) != SIGNALS.end();
	}

	std::optional<SignalKind>
	WebSocketSignalNamed(const ecs::Store &store, ecs::Entity instance, std::string_view name) {
		const auto found = std::ranges::find(SIGNALS, name, &SignalRow::Name);
		if (found == SIGNALS.end()) return std::nullopt;
		const bool has =
			found->Server ? store.Has<WebSocketServer>(instance) : store.Has<WebSocket>(instance);
		return has ? std::optional(found->Kind) : std::nullopt;
	}

	std::span<const InstanceMethod> WebSocketInstanceMethods() {
		return INSTANCE_METHODS;
	}

	const ServiceSurface &WebSocketServiceSurface() {
		static const ServiceSurface SURFACE{"WebSocketService", SERVICE_METHODS, {}, {}, {}};
		return SURFACE;
	}
}
