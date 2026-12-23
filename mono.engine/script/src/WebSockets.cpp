#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/script/WebSockets.hpp>

#include <utility>

namespace engine::script {
	namespace {
		// 1001, going away: the script or the instance behind a socket is gone.
		constexpr uint16_t GOING_AWAY = 1001;

		// 1013, try again later: this world cannot hold the client.
		constexpr uint16_t TRY_AGAIN_LATER = 1013;

		ScriptValue TextValue(std::string text) {
			ScriptValue value(ValueTag::String);
			value.Text = std::move(text);
			return value;
		}

		ScriptValue TruthValue(bool truth) {
			ScriptValue value(truth ? ValueTag::True : ValueTag::False);
			value.Boolean = truth;
			return value;
		}

		ScriptValue NumberValue(double number) {
			ScriptValue value(ValueTag::Number);
			value.Number = number;
			return value;
		}

		ecs::Entity MakeSocketInstance(ecs::Store &store, std::string_view className, bool local) {
			const ecs::ClassId made = ecs::Classes::Find(core::Name(className));
			const ecs::Entity instance = local ? store.CreatePredictedInstance(made, className)
											   : store.CreateInstance(made, className);
			if (instance == ecs::NULL_ENTITY) return instance;
			if (local) store.Set(instance, ecs::ClientLocal{});
			// A copy would show a connection it does not have.
			store.Set(instance, ecs::NotArchivable{});
			return instance;
		}

		void ShowState(ecs::Store &store, ecs::Entity instance, WebSocketState state) {
			if (const WebSocket *held = store.Get<WebSocket>(instance); held != nullptr) {
				WebSocket shown = *held;
				shown.State = state;
				store.Set(instance, std::move(shown));
			}
		}
	}

	void WebSockets::SetFactory(WebSocketBridgeFactory factory) {
		Factory = std::move(factory);
	}

	WebSocketBridge *WebSockets::Bridge() {
		if (Sockets == nullptr && Factory) Sockets = Factory();
		return Sockets.get();
	}

	ecs::Entity
	WebSockets::AddSocket(ecs::Store &store, const Owner &owner, WebSocketHandle handle, WebSocket shown) {
		const ecs::Entity instance = MakeSocketInstance(store, "WebSocket", owner.Local);
		if (instance == ecs::NULL_ENTITY) {
			Sockets->Close(handle, TRY_AGAIN_LATER, "the world is full");
			return instance;
		}
		store.Set(instance, std::move(shown));
		Records.emplace(handle, Record{.Instance = instance, .Belongs = owner});
		ByInstance.emplace(instance, handle);
		return instance;
	}

	ecs::Entity
	WebSockets::AddServer(ecs::Store &store, const Owner &owner, WebSocketHandle handle, uint16_t port) {
		const ecs::Entity instance = MakeSocketInstance(store, "WebSocketServer", owner.Local);
		if (instance == ecs::NULL_ENTITY) {
			Sockets->CloseServer(handle);
			return instance;
		}
		store.Set(instance, WebSocketServer{port});
		Records.emplace(handle, Record{.Instance = instance, .Belongs = owner, .Server = true});
		ByInstance.emplace(instance, handle);
		return instance;
	}

	WebSocketHandle WebSockets::Find(ecs::Entity instance) const {
		const auto found = ByInstance.find(instance);
		return found == ByInstance.end() ? 0 : found->second;
	}

	void WebSockets::Forget(WebSocketHandle handle) {
		const auto found = Records.find(handle);
		if (found == Records.end()) return;
		Finished.push_back(found->second.Instance);
		ByInstance.erase(found->second.Instance);
		Records.erase(found);
	}

	void WebSockets::CloseRecord(
		ecs::Store &store, WebSocketHandle handle, Record &record, uint16_t code, std::string_view reason
	) {
		if (record.Asked) return;
		record.Asked = true;
		if (record.Server) {
			if (store.Has<WebSocketServer>(record.Instance)) store.Set(record.Instance, WebSocketServer{});
			Sockets->CloseServer(handle);
		} else {
			ShowState(store, record.Instance, WebSocketState::Closing);
			Sockets->Close(handle, code, reason);
		}
	}

	void WebSockets::Close(ecs::Store &store, ecs::Entity instance, uint16_t code, std::string_view reason) {
		const auto found = Records.find(Find(instance));
		if (found == Records.end()) return;
		CloseRecord(store, found->first, found->second, code, reason);
		// A listener has no `Closed` to wait for.
		if (found->second.Server) Forget(found->first);
	}

	void WebSockets::CloseOwned(ecs::Store &store, const std::function<bool(ecs::Entity)> &stopped) {
		std::vector<WebSocketHandle> servers;
		for (auto &[handle, record] : Records) {
			if (!stopped(record.Belongs.Source)) continue;
			CloseRecord(store, handle, record, GOING_AWAY, "the script stopped");
			if (record.Server) servers.push_back(handle);
		}
		for (const WebSocketHandle server : servers)
			Forget(server);
	}

	void WebSockets::Begin(ecs::Store &store) {
		if (Sockets == nullptr) return;
		std::vector<WebSocketHandle> destroyed;
		for (auto &[handle, record] : Records) {
			// By component rather than by being alive: a restored world may have
			// put another instance under the same id.
			if (record.Server ? store.Has<WebSocketServer>(record.Instance)
							  : store.Has<WebSocket>(record.Instance))
				continue;
			CloseRecord(store, handle, record, GOING_AWAY, "the socket was destroyed");
			destroyed.push_back(handle);
		}
		for (const WebSocketHandle handle : destroyed) {
			ByInstance.erase(Records.at(handle).Instance);
			Records.erase(handle);
		}

		Taken.clear();
		Sockets->Take(Taken);
		for (WebSocketEvent &event : Taken)
			Arrived.push_back(std::move(event));
	}

	bool WebSockets::Next(ecs::Store &store, WebSocketDelivery &out) {
		if (After) {
			out = std::move(*After);
			After.reset();
			return true;
		}
		while (!Arrived.empty()) {
			WebSocketEvent event = std::move(Arrived.front());
			Arrived.pop_front();

			if (event.What == WebSocketEvent::Kind::Accepted) {
				const auto server = Records.find(event.Server);
				if (server == Records.end() || !store.Has<WebSocketServer>(server->second.Instance)) {
					Sockets->Close(event.Socket, GOING_AWAY, "the server closed");
					continue;
				}
				const ecs::Entity listener = server->second.Instance;
				const ecs::Entity peer = AddSocket(
					store,
					server->second.Belongs,
					event.Socket,
					{.State = WebSocketState::Open,
					 .Url = std::move(event.Target),
					 .RemoteAddress = std::move(event.Remote)}
				);
				if (peer == ecs::NULL_ENTITY) continue;
				ScriptValue client(ValueTag::Instance);
				client.Instance = peer;
				out = {SignalKind::WebSocketClientConnected, listener, {std::move(client)}};
				return true;
			}

			const auto found = Records.find(event.Socket);
			if (found == Records.end()) continue;
			const Record &record = found->second;
			const ecs::Entity socket = record.Instance;
			const bool shown = store.Has<WebSocket>(socket);

			switch (event.What) {
			case WebSocketEvent::Kind::Accepted:
				break;
			case WebSocketEvent::Kind::Opened: {
				if (!shown || record.Asked) break;
				WebSocket now = *store.Get<WebSocket>(socket);
				now.State = WebSocketState::Open;
				now.RemoteAddress = std::move(event.Remote);
				store.Set(socket, std::move(now));
				out = {SignalKind::WebSocketOpened, socket, {}};
				return true;
			}
			case WebSocketEvent::Kind::Message: {
				if (!shown || record.Asked) break;
				ScriptValue data(event.Binary ? ValueTag::Buffer : ValueTag::String);
				data.Text = std::move(event.Data);
				out = {
					SignalKind::WebSocketMessageReceived, socket, {std::move(data), TruthValue(event.Binary)}
				};
				return true;
			}
			case WebSocketEvent::Kind::Closed: {
				// Whatever went wrong after a script closed it is not news.
				const bool failed = !record.Asked && !event.Error.empty();
				Forget(event.Socket);
				if (!shown) break;
				ShowState(store, socket, WebSocketState::Closed);
				WebSocketDelivery closed{
					SignalKind::WebSocketClosed,
					socket,
					{NumberValue(event.Code), TextValue(std::move(event.Reason)), TruthValue(event.Clean)}
				};
				if (failed) {
					After = std::move(closed);
					out = {SignalKind::WebSocketError, socket, {TextValue(std::move(event.Error))}};
				} else {
					out = std::move(closed);
				}
				return true;
			}
			}
		}
		return false;
	}

	std::vector<ecs::Entity> WebSockets::TakeRetired(const ecs::Store &store) {
		std::vector<ecs::Entity> retired;
		while (Finished.size() > MAXIMUM_CLOSED_WEBSOCKETS) {
			const ecs::Entity oldest = Finished.front();
			Finished.pop_front();
			if (store.Has<WebSocket>(oldest) || store.Has<WebSocketServer>(oldest)) retired.push_back(oldest);
		}
		return retired;
	}
}
