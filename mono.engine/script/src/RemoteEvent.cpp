#include <engine/core/Bytes.hpp>
#include <engine/core/Log.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/RemoteEvent.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/ScriptCall.hpp>

#include <algorithm>
#include <deque>
#include <map>
#include <memory>
#include <string>
#include <utility>

namespace engine::script {
	namespace {
		using ecs::Entity;
		using ecs::Store;

		// Identifies this user-lane message, then the layout version and direction.
		constexpr uint32_t MAGIC = 0x52455654u;
		constexpr uint16_t VERSION = 2;
		constexpr size_t HEADER_BYTES = 15;

		// One call between its sender and its listener.
		struct RemoteCall {
			Entity Event = ecs::NULL_ENTITY;
			// The sender of a request. Null for a push.
			Entity Sender = ecs::NULL_ENTITY;
			bool ToServer = false;
			// Shared, because FireAllClients queues one payload for every player.
			std::shared_ptr<const std::vector<std::byte>> Arguments;
		};

		// The world's waiting calls. Never saved: a restored world has no links.
		struct RemoteTraffic {
			std::deque<RemoteCall> ToServer;
			// By player entity id.
			std::map<uint64_t, std::deque<RemoteCall>> ToPlayers;
			std::deque<RemoteCall> Arrived;
		};

		void WriteTransientTraffic(core::ByteWriter &, const void *, size_t) {}

		void ReadTransientTraffic(core::ByteReader &, void *destination, size_t count) {
			auto *traffic = static_cast<RemoteTraffic *>(destination);
			for (size_t index = 0; index < count; index++)
				traffic[index] = {};
		}

		RemoteTraffic &Reach(Store &store) {
			if (!store.HasResource<RemoteTraffic>()) store.SetResource(RemoteTraffic{});
			return *store.ResourceMutable<RemoteTraffic>();
		}

		bool IsRemoteEvent(const Store &store, Entity instance) {
			static const ecs::ClassId remote = ecs::Classes::Find(core::Name("RemoteEvent"));
			return store.Alive(instance) && store.IsA(instance, remote);
		}

		// Whether both ends of a link can name an instance by the same handle.
		bool Shared(const Store &store, Entity instance) {
			return store.Alive(instance) && !Store::IsPredicted(instance) &&
				   scene::ScopeOfInstance(store, instance) != scene::ServiceScope::Server;
		}

		// Turns every instance the far side could not resolve, or this side may
		// not be told about, into nil.
		void KeepShared(const Store &store, ScriptValue &value) {
			if (value.Tag == ValueTag::Instance && !Shared(store, value.Instance)) value = ScriptValue{};
			for (ScriptValue &item : value.Items)
				KeepShared(store, item);
			for (auto &[key, item] : value.Entries)
				KeepShared(store, item);
		}

		void Push(const Store &store, std::deque<RemoteCall> &queue, RemoteCall call, const char *queueName) {
			if (queue.size() >= REMOTE_EVENT_MAXIMUM_WAITING) {
				ENGINE_WARN(
					"remote events: {} holds {} calls, so the oldest to '{}' is dropped",
					queueName,
					queue.size(),
					store.GetFullName(queue.front().Event)
				);
				queue.pop_front();
			}
			queue.push_back(std::move(call));
		}

		// Reads `first` onwards as one bounded payload, or raises.
		RemoteCall ReadCall(ScriptCall &call, const char *method, size_t first, size_t maximum) {
			Store &store = call.World();
			const Entity event = call.Subject();
			const auto refuse = [&](const std::string &why) {
				call.Raise((std::string(method) + ": " + why).c_str());
			};
			if (!IsRemoteEvent(store, event)) refuse("only a RemoteEvent has this method");
			if (scene::ScopeOfInstance(store, event) == scene::ServiceScope::Server)
				refuse(
					"'" + store.GetFullName(event) +
					"' is in a server-only container, so no client can see it"
				);

			ScriptValue arguments(ValueTag::Array);
			for (size_t index = first; index < call.Arguments(); index++) {
				CodecStatus why = CodecStatus::Ok;
				if (!call.ReadRemoteValue(index, arguments.Items.emplace_back(), why))
					refuse("argument " + std::to_string(index + 1) + " is refused: " + Describe(why));
			}
			KeepShared(store, arguments);
			auto bytes = std::make_shared<std::vector<std::byte>>();
			CodecStatus status = Encode(arguments, *bytes, true);
			if (status == CodecStatus::Ok && bytes->size() > maximum) status = CodecStatus::TooLarge;
			if (status != CodecStatus::Ok)
				refuse(
					std::string("the arguments are refused: ") + Describe(status) + " (limit " +
					std::to_string(maximum) + " bytes)"
				);
			return {event, ecs::NULL_ENTITY, false, std::move(bytes)};
		}

		std::vector<std::byte> Frame(Entity event, bool toServer, std::span<const std::byte> arguments) {
			core::ByteWriter writer;
			writer.WriteUInt32(MAGIC);
			writer.WriteUInt16(VERSION);
			writer.WriteUInt8(toServer ? 1 : 0);
			writer.WriteUInt64(event.Id);
			writer.WriteRaw(arguments.data(), arguments.size());
			return writer.TakeBytes();
		}

		// Sends from the front until the link refuses.
		void
		Drain(std::deque<RemoteCall> &queue, const std::function<bool(std::span<const std::byte>)> &send) {
			while (!queue.empty()) {
				const RemoteCall &call = queue.front();
				if (!send(Frame(call.Event, call.ToServer, *call.Arguments))) return;
				queue.pop_front();
			}
		}
	}

	void RegisterRemoteEventComponents() {
		ecs::Components::Register<RemoteTraffic>(
			"script.RemoteTraffic", WriteTransientTraffic, ReadTransientTraffic
		);
	}

	void FireServerMethod(ScriptCall &call) {
		if (!call.Role().Client) call.Raise("FireServer is only available on a client");
		RemoteCall request = ReadCall(call, "FireServer", 0, REMOTE_EVENT_MAXIMUM_REQUEST_BYTES);
		request.ToServer = true;
		Store &store = call.World();
		Push(store, Reach(store).ToServer, std::move(request), "the queue to the server");
	}

	void FireClientMethod(ScriptCall &call) {
		if (!call.Role().Server) call.Raise("FireClient is only available on the server");
		Store &store = call.World();
		const Entity player = call.AsInstance(0);
		if (!store.Alive(player) || !store.IsA(player, scene::PlayerClass()))
			call.Raise("FireClient needs a Player as its first argument");
		RemoteCall push = ReadCall(call, "FireClient", 1, REMOTE_EVENT_MAXIMUM_PUSH_BYTES);
		Push(store, Reach(store).ToPlayers[player.Id], std::move(push), "the queue to one player");
	}

	void FireAllClientsMethod(ScriptCall &call) {
		if (!call.Role().Server) call.Raise("FireAllClients is only available on the server");
		Store &store = call.World();
		const RemoteCall push = ReadCall(call, "FireAllClients", 0, REMOTE_EVENT_MAXIMUM_PUSH_BYTES);
		RemoteTraffic &traffic = Reach(store);
		store.EachChild(scene::PlayersOf(store), [&](Entity player) {
			if (store.IsA(player, scene::PlayerClass()))
				Push(store, traffic.ToPlayers[player.Id], push, "the queue to one player");
		});
	}

	bool EncodeRemoteEvent(Entity event, bool toServer, ScriptValue &arguments, std::vector<std::byte> &out) {
		out.clear();
		std::vector<std::byte> bytes;
		if (arguments.Tag != ValueTag::Array || Encode(arguments, bytes, true) != CodecStatus::Ok ||
			bytes.size() > (toServer ? REMOTE_EVENT_MAXIMUM_REQUEST_BYTES : REMOTE_EVENT_MAXIMUM_PUSH_BYTES))
			return false;
		out = Frame(event, toServer, bytes);
		return true;
	}

	void SubmitRemoteEvents(Store &store, const std::function<bool(std::span<const std::byte>)> &send) {
		const auto *traffic = store.Resource<RemoteTraffic>();
		if (traffic == nullptr || traffic->ToServer.empty()) return;
		Drain(Reach(store).ToServer, send);
	}

	void DeliverRemoteEvents(
		Store &store, Entity player, const std::function<bool(std::span<const std::byte>)> &send
	) {
		const auto *traffic = store.Resource<RemoteTraffic>();
		if (traffic == nullptr) return;
		const auto waiting = traffic->ToPlayers.find(player.Id);
		if (waiting == traffic->ToPlayers.end() || waiting->second.empty()) return;
		Drain(Reach(store).ToPlayers[player.Id], send);
	}

	bool AcceptRemoteEvent(Store &store, std::span<const std::byte> message, Entity sender) {
		core::ByteReader reader(message);
		const uint32_t magic = reader.ReadUInt32();
		const uint16_t version = reader.ReadUInt16();
		const uint8_t toServer = reader.ReadUInt8();
		const Entity event(reader.ReadUInt64());
		if (reader.Failed() || magic != MAGIC || version != VERSION) return false;

		const bool fromPlayer = sender != ecs::NULL_ENTITY;
		const size_t maximum =
			fromPlayer ? REMOTE_EVENT_MAXIMUM_REQUEST_BYTES : REMOTE_EVENT_MAXIMUM_PUSH_BYTES;
		const std::span<const std::byte> arguments = message.subspan(HEADER_BYTES);
		if (toServer != (fromPlayer ? 1 : 0) || arguments.size() > maximum) return false;
		if (fromPlayer) {
			// An authority already has every event it will ever be asked for.
			if (!store.Alive(sender) || !store.IsA(sender, scene::PlayerClass()) ||
				!IsRemoteEvent(store, event) || !Shared(store, event))
				return false;
		}

		std::deque<RemoteCall> &arrived = Reach(store).Arrived;
		if (fromPlayer) {
			const auto held = [&](const RemoteCall &call) { return call.Sender == sender; };
			// One client filling the queue costs that client its own oldest call.
			if (static_cast<size_t>(std::ranges::count_if(arrived, held)) >=
				REMOTE_EVENT_MAXIMUM_WAITING_PER_SENDER)
				arrived.erase(std::ranges::find_if(arrived, held));
		}
		RemoteCall call{event, sender, fromPlayer, nullptr};
		call.Arguments = std::make_shared<std::vector<std::byte>>(arguments.begin(), arguments.end());
		Push(store, arrived, std::move(call), "the arrival queue");
		return true;
	}

	std::vector<RemoteEventArrival>
	TakeRemoteEvents(Store &store, const HostRole &role, const std::function<bool(Entity, bool)> &connected) {
		std::vector<RemoteEventArrival> taken;
		const auto *waiting = store.Resource<RemoteTraffic>();
		if (waiting == nullptr) return taken;

		if (role.Server && !waiting->ToPlayers.empty()) {
			// A queue goes with its player.
			std::erase_if(Reach(store).ToPlayers, [&](const auto &entry) {
				return !store.Alive(Entity(entry.first));
			});
		}
		if (role.Server && role.Client) {
			RemoteTraffic &traffic = Reach(store);
			const auto *local = store.Resource<scene::LocalPlayer>();
			const Entity viewer = local != nullptr && store.Alive(local->Instance) &&
										  store.IsA(local->Instance, scene::PlayerClass())
									  ? local->Instance
									  : ecs::NULL_ENTITY;
			for (RemoteCall &call : traffic.ToServer) {
				call.Sender = viewer;
				Push(store, traffic.Arrived, std::move(call), "the arrival queue");
			}
			traffic.ToServer.clear();
			if (const auto pushes = traffic.ToPlayers.find(viewer.Id); pushes != traffic.ToPlayers.end())
				for (RemoteCall &call : pushes->second)
					Push(store, traffic.Arrived, std::move(call), "the arrival queue");
			traffic.ToPlayers.clear();
		}
		if (waiting->Arrived.empty()) return taken;

		std::deque<RemoteCall> &arrived = Reach(store).Arrived;
		std::deque<RemoteCall> held;
		for (RemoteCall &call : arrived) {
			// A caller who left is not a player a handler can be given.
			if (call.Sender != ecs::NULL_ENTITY && !store.Alive(call.Sender)) continue;
			if (!IsRemoteEvent(store, call.Event)) {
				// The authority destroyed it; a client may still be about to receive it.
				if (!call.ToServer) held.push_back(std::move(call));
				continue;
			}
			if (!connected(call.Event, call.ToServer)) {
				held.push_back(std::move(call));
				continue;
			}
			RemoteEventArrival arrival{call.Event, call.Sender, call.ToServer, {}};
			if (Decode(*call.Arguments, arrival.Arguments, true) != CodecStatus::Ok ||
				arrival.Arguments.Tag != ValueTag::Array) {
				ENGINE_WARN("remote events: malformed arguments for '{}'", store.GetFullName(call.Event));
				continue;
			}
			KeepShared(store, arrival.Arguments);
			taken.push_back(std::move(arrival));
		}
		arrived = std::move(held);
		return taken;
	}
}
