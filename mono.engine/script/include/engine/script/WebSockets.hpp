#pragma once

// `WebSocketService` and the two instances it hands out.
//
//     local sockets = game:GetService("WebSocketService")
//     local server = sockets:Listen(8765)
//     server.ClientConnected:Connect(function(client)
//         client.MessageReceived:Connect(function(data, binary)
//             client:Send(data, binary)
//         end)
//     end)
//
//     local socket = sockets:Connect("ws://127.0.0.1:8765/")
//     socket.Opened:Connect(function() socket:Send("hello") end)
//
// `WebSocketService.cpp` says what a script may reach and who decides.
//
// @tier L9 · shared
// @since v0.28

#include <engine/core/Name.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/StoreFwd.hpp>
#include <engine/script/Codec.hpp>
#include <engine/script/Signals.hpp>
#include <engine/script/WebSocketBridge.hpp>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace engine::script {
	struct HostRole;
	struct InstanceMethod;

	// `Enum.WebSocketState`, in its order.
	enum class WebSocketState : uint8_t { Connecting, Open, Closing, Closed };

	// What a `WebSocket` instance shows. The connection itself is the runtime's,
	// so a row read back from a snapshot is a closed one.
	struct WebSocket {
		WebSocketState State = WebSocketState::Closed;

		// The URL it was opened with, or the path a client asked a server for.
		std::string Url{};

		// The peer's address and port. Empty until it is open.
		std::string RemoteAddress{};
	};

	// What a `WebSocketServer` instance shows.
	struct WebSocketServer {
		// The port it listens on, or zero once it is closed.
		uint16_t Port = 0;
	};

	// Closed sockets whose instances stay readable. Past this the oldest is
	// destroyed, or a long-lived server would keep one for every visitor.
	inline constexpr size_t MAXIMUM_CLOSED_WEBSOCKETS = 256;

	// One signal to fire for one socket.
	struct WebSocketDelivery {
		SignalKind Kind = SignalKind::WebSocketOpened;
		ecs::Entity Subject;
		std::vector<ScriptValue> Arguments;
	};

	// One runtime's sockets, by the instances that stand for them.
	//
	// Both VMs own one and pump it alike. In `Heartbeat`:
	//
	//     sockets.Begin(store);
	//     while (sockets.Next(store, delivery)) fire(delivery);
	//     for (entity : sockets.TakeRetired(store)) forget and destroy it
	class WebSockets {
	  public:
		// Sets what makes the bridge. Empty when the host allows no sockets, and
		// dropped unless `role` is a server and nothing else: a player's machine
		// opens no socket for a game, whatever its host passes.
		void SetFactory(WebSocketBridgeFactory factory, const HostRole &role);

		// The bridge, made on first use, or null when the host allows none.
		WebSocketBridge *Bridge();

		// Makes the instance for a socket or a listener the bridge just opened.
		// Closes it and returns null when the world cannot hold another. It closes
		// too when `source`, the script that asked, stops.
		//@{
		ecs::Entity AddSocket(ecs::Store &store, ecs::Entity source, WebSocketHandle handle, WebSocket shown);
		ecs::Entity AddServer(ecs::Store &store, ecs::Entity source, WebSocketHandle handle, uint16_t port);
		//@}

		// The bridge's name for an instance, or zero once it is closed.
		WebSocketHandle Find(ecs::Entity instance) const;

		// Closes a socket or a listener. Nothing happens to one already closing.
		void Close(ecs::Store &store, ecs::Entity instance, uint16_t code, std::string_view reason);

		// Closes everything whose script `stopped` answers for.
		void CloseOwned(ecs::Store &store, const std::function<bool(ecs::Entity)> &stopped);

		// Closes what a script destroyed, then collects what arrived.
		void Begin(ecs::Store &store);

		// Applies the next event and says what to fire for it.
		//
		// @return `false` when there are no more this beat.
		bool Next(ecs::Store &store, WebSocketDelivery &out);

		// Instances past `MAXIMUM_CLOSED_WEBSOCKETS`, oldest first, for the VM
		// to drop the connections of and destroy.
		std::vector<ecs::Entity> TakeRetired(const ecs::Store &store);

	  private:
		struct Record {
			ecs::Entity Instance;
			ecs::Entity Source;
			bool Server = false;
			// Whether a script closed it. Nothing but `Closed` follows.
			bool Asked = false;
		};

		void CloseRecord(
			ecs::Store &store, WebSocketHandle handle, Record &record, uint16_t code, std::string_view reason
		);
		void Forget(WebSocketHandle handle);

		WebSocketBridgeFactory Factory;
		std::unique_ptr<WebSocketBridge> Sockets;
		// Ordered, so that whatever walks it does so the same way every time.
		std::map<WebSocketHandle, Record> Records;
		std::unordered_map<ecs::Entity, WebSocketHandle> ByInstance;
		std::deque<WebSocketEvent> Arrived;
		std::vector<WebSocketEvent> Taken;
		// The `Closed` that follows an `Error` for the same event.
		std::optional<WebSocketDelivery> After;
		std::deque<ecs::Entity> Finished;
	};

	// The signal a member name means on a `WebSocket` or a `WebSocketServer`, or
	// nothing. `Error` and `Closed` are ordinary words, so the instance decides.
	std::optional<SignalKind>
	WebSocketSignalNamed(const ecs::Store &store, ecs::Entity instance, std::string_view name);

	// Whether `WebSocketSignalNamed` may answer for this name on some instance.
	bool IsWebSocketSignalName(std::string_view name);

	// Registers the two components.
	void RegisterWebSocketComponents();

	// Registers `WebSocket`, `WebSocketServer` and `Enum.WebSocketState`.
	void RegisterWebSocketClasses();

	// The methods of both classes, which both VMs install.
	std::span<const InstanceMethod> WebSocketInstanceMethods();
}
