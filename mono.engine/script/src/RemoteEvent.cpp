#include "ShardCalls.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/Log.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/streaming/ShardGhosts.hpp>
#include <engine/script/RemoteEvent.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/ScriptCall.hpp>
#include <engine/script/ShardRemotes.hpp>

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
		constexpr uint16_t VERSION = 3;
		constexpr size_t HEADER_BYTES = 24;

		// One call between its sender and its listener.
		struct RemoteCall {
			RemoteCallKind Kind = RemoteCallKind::Fire;
			// Names a question to the end that asked it. Zero for a fire.
			uint64_t Question = 0;
			Entity Event = ecs::NULL_ENTITY;
			// The sender of a request. Null for a push.
			Entity Sender = ecs::NULL_ENTITY;
			bool ToServer = false;
			// Shared, because FireAllClients queues one payload for every player.
			std::shared_ptr<const std::vector<std::byte>> Arguments = nullptr;
		};

		// A question this end asked and has no answer to yet.
		struct OpenQuestion {
			Entity Function = ecs::NULL_ENTITY;
			// The player asked, or null for the authority.
			Entity Peer = ecs::NULL_ENTITY;
			// It left a full queue unsent, so no answer can come.
			bool Dropped = false;
		};

		// The world's waiting calls. Never saved: a restored world has no links.
		struct RemoteTraffic {
			std::deque<RemoteCall> ToServer;
			// By player entity id.
			std::map<uint64_t, std::deque<RemoteCall>> ToPlayers;
			// The same from the shard a player left, for `JoinEarlyPushes`.
			std::map<uint64_t, std::deque<RemoteCall>> Early;
			std::deque<RemoteCall> Arrived;
			// By question id, in the order they were asked.
			std::map<uint64_t, OpenQuestion> Open;
			uint64_t LastQuestion = 0;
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

		// Whether an instance is of the class a kind of call goes through.
		bool Carries(const Store &store, Entity instance, RemoteCallKind kind) {
			static const ecs::ClassId event = ecs::Classes::Find(core::Name("RemoteEvent"));
			static const ecs::ClassId function = ecs::Classes::Find(core::Name("RemoteFunction"));
			return store.Alive(instance) &&
				   store.IsA(instance, kind == RemoteCallKind::Fire ? event : function);
		}

		// A failed question's one value.
		std::shared_ptr<const std::vector<std::byte>> Reason(std::string why) {
			ScriptValue values(ValueTag::Array);
			values.Items.emplace_back(ValueTag::String).Text = std::move(why);
			auto bytes = std::make_shared<std::vector<std::byte>>();
			Encode(values, *bytes, true);
			return bytes;
		}

		// Whether both ends of a link can name an instance by the same handle.
		bool Shared(const Store &store, Entity instance) {
			return store.Alive(instance) && !Store::IsPredicted(instance) &&
				   scene::ScopeOfInstance(store, instance) != scene::ServiceScope::Server;
		}

		// Whether a player's client may name an instance. A handle is a guessable
		// number, so one this player was never sent, such as an event in another
		// player's PlayerGui or below a server Script, is refused here and not
		// trusted to be unknown. Current only after `scene::SyncReplicate`.
		bool NameableBy(const Store &store, Entity player, Entity instance) {
			if (!Shared(store, instance) || !scene::VisibleToClients(store, instance)) return false;
			const Entity owner = scene::PrivatePlayerOwning(store, instance);
			return owner == ecs::NULL_ENTITY || owner == player;
		}

		// Turns every instance the far side could not resolve, or this side may
		// not be told about, into nil. `from` is the player whose client sent the
		// value, or null for a value this side made or was sent by the authority.
		void KeepShared(const Store &store, ScriptValue &value, Entity from = ecs::NULL_ENTITY) {
			if (value.Tag == ValueTag::Instance &&
				!(from == ecs::NULL_ENTITY ? Shared(store, value.Instance)
										   : NameableBy(store, from, value.Instance)))
				value = ScriptValue{};
			for (ScriptValue &item : value.Items)
				KeepShared(store, item, from);
			for (auto &[key, item] : value.Entries)
				KeepShared(store, item, from);
		}

		// Tells whoever asked that a question leaves a queue unanswered.
		void Refuse(Store &store, const RemoteCall &call, bool arrived) {
			if (call.Kind != RemoteCallKind::Ask) return;
			if (!arrived) {
				RemoteTraffic &traffic = Reach(store);
				if (const auto open = traffic.Open.find(call.Question); open != traffic.Open.end())
					open->second.Dropped = true;
				return;
			}
			ScriptValue why(ValueTag::Array);
			why.Items.emplace_back(ValueTag::String).Text = "too many calls were waiting";
			const RemoteEventArrival question{
				call.Kind, call.Question, call.Event, call.Sender, call.ToServer
			};
			AnswerRemoteFunction(store, question, false, why);
		}

		void Push(Store &store, std::deque<RemoteCall> &queue, RemoteCall call, const char *queueName) {
			if (queue.size() >= REMOTE_EVENT_MAXIMUM_WAITING) {
				// Throttled: how often this happens is up to whoever fills the queue.
				ENGINE_WARN_EVERY(
					1.0,
					"remote events: {} holds {} calls, so the oldest to '{}' is dropped",
					queueName,
					queue.size(),
					store.GetFullName(queue.front().Event)
				);
				const RemoteCall dropped = std::move(queue.front());
				queue.pop_front();
				Refuse(store, dropped, &queue == &Reach(store).Arrived);
			}
			queue.push_back(std::move(call));
		}

		// Reads `first` onwards as one bounded payload, or raises.
		RemoteCall ReadCall(
			ScriptCall &call,
			const char *method,
			size_t first,
			size_t maximum,
			RemoteCallKind kind = RemoteCallKind::Fire
		) {
			Store &store = call.World();
			const Entity event = call.Subject();
			const auto refuse = [&](const std::string &why) {
				call.Raise((std::string(method) + ": " + why).c_str());
			};
			if (!Carries(store, event, kind))
				refuse(
					kind == RemoteCallKind::Fire ? "only a RemoteEvent has this method"
												 : "only a RemoteFunction has this method"
				);
			if (scene::ScopeOfInstance(store, event) == scene::ServiceScope::Server)
				refuse(
					"'" + store.GetFullName(event) +
					"' is in a server-only container, so no client can see it"
				);

			ScriptValue arguments(ValueTag::Array);
			for (size_t index = first; index < call.Arguments(); index++) {
				CodecStatus why = CodecStatus::Ok;
				if (!call.ReadRemoteValue(index, arguments.Items.emplace_back(), why))
					refuse("argument " + std::to_string(index + 1) + " is refused: " + call.Refused(why));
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
			return {kind, 0, event, ecs::NULL_ENTITY, false, std::move(bytes)};
		}

		std::vector<std::byte> Frame(const RemoteCall &call, std::span<const std::byte> arguments) {
			core::ByteWriter writer;
			writer.WriteUInt32(MAGIC);
			writer.WriteUInt16(VERSION);
			writer.WriteUInt8(call.ToServer ? 1 : 0);
			writer.WriteUInt8(static_cast<uint8_t>(call.Kind));
			writer.WriteUInt64(call.Event.Id);
			writer.WriteUInt64(call.Question);
			writer.WriteRaw(arguments.data(), arguments.size());
			return writer.TakeBytes();
		}

		// Sends from the front until the link refuses.
		void
		Drain(std::deque<RemoteCall> &queue, const std::function<bool(std::span<const std::byte>)> &send) {
			while (!queue.empty()) {
				const RemoteCall &call = queue.front();
				if (!send(Frame(call, *call.Arguments))) return;
				queue.pop_front();
			}
		}

		// Suspends the caller on a new question and queues it.
		void Ask(ScriptCall &call, RemoteCall question, Entity peer) {
			RemoteTraffic &traffic = Reach(call.World());
			if (traffic.Open.size() >= REMOTE_FUNCTION_MAXIMUM_OPEN)
				call.Raise("too many RemoteFunction calls are waiting for an answer");
			// Shards ask the same players, so no two of them use one number.
			traffic.LastQuestion =
				std::max(traffic.LastQuestion, static_cast<uint64_t>(call.World().HandleBlock()) << 32);
			question.Question = ++traffic.LastQuestion;
			// Raises where the caller cannot wait, so nothing is sent for it.
			call.AwaitAnswer(question.Question);
			traffic.Open.emplace(question.Question, OpenQuestion{question.Event, peer});
			if (peer == ecs::NULL_ENTITY)
				Push(call.World(), traffic.ToServer, std::move(question), "the queue to the server");
			else
				Push(
					call.World(), traffic.ToPlayers[peer.Id], std::move(question), "the queue to one player"
				);
		}

		// Matches an answer to the question it names. False drops it: nobody asked,
		// another peer was asked, or it came through another function.
		bool Settle(RemoteTraffic &traffic, const RemoteCall &answer) {
			const auto open = traffic.Open.find(answer.Question);
			if (open == traffic.Open.end() || open->second.Function != answer.Event ||
				open->second.Peer != answer.Sender)
				return false;
			traffic.Open.erase(open);
			return true;
		}

		// Ends the questions whose answer can no longer come.
		void FailLostQuestions(const Store &store, std::vector<RemoteEventArrival> &taken) {
			const auto *traffic = store.Resource<RemoteTraffic>();
			if (traffic == nullptr || traffic->Open.empty()) return;
			const auto lost = [&](const OpenQuestion &open) {
				return open.Dropped || !store.Alive(open.Function) ||
					   (open.Peer != ecs::NULL_ENTITY && !store.Alive(open.Peer));
			};
			for (const auto &[question, open] : traffic->Open) {
				if (!lost(open)) continue;
				RemoteEventArrival failure{RemoteCallKind::Failure, question, open.Function, open.Peer};
				failure.Arguments = ScriptValue(ValueTag::Array);
				failure.Arguments.Items.emplace_back(ValueTag::String).Text =
					open.Dropped				 ? "too many calls were waiting"
					: store.Alive(open.Function) ? "the player left before answering"
												 : "the RemoteFunction was destroyed before it answered";
				taken.push_back(std::move(failure));
			}
		}
	}

	void RegisterRemoteEventComponents() {
		ecs::Components::Register<RemoteTraffic>(
			"script.RemoteTraffic", WriteTransientTraffic, ReadTransientTraffic
		);
		RegisterShardRemoteComponents();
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

	void InvokeServerMethod(ScriptCall &call) {
		if (!call.Role().Client) call.Raise("InvokeServer is only available on a client");
		RemoteCall question =
			ReadCall(call, "InvokeServer", 0, REMOTE_EVENT_MAXIMUM_REQUEST_BYTES, RemoteCallKind::Ask);
		question.ToServer = true;
		Ask(call, std::move(question), ecs::NULL_ENTITY);
	}

	void InvokeClientMethod(ScriptCall &call) {
		if (!call.Role().Server) call.Raise("InvokeClient is only available on the server");
		const Entity player = call.AsInstance(0);
		if (!call.World().Alive(player) || !call.World().IsA(player, scene::PlayerClass()))
			call.Raise("InvokeClient needs a Player as its first argument");
		Ask(call,
			ReadCall(call, "InvokeClient", 1, REMOTE_EVENT_MAXIMUM_PUSH_BYTES, RemoteCallKind::Ask),
			player);
	}

	void AnswerRemoteFunction(
		Store &store, const RemoteEventArrival &question, bool answered, ScriptValue &values
	) {
		RemoteCall answer{answered ? RemoteCallKind::Answer : RemoteCallKind::Failure, question.Question};
		answer.Event = question.Event;
		answer.ToServer = !question.ToServer;
		const size_t maximum =
			answer.ToServer ? REMOTE_EVENT_MAXIMUM_REQUEST_BYTES : REMOTE_EVENT_MAXIMUM_PUSH_BYTES;
		KeepShared(store, values);
		auto bytes = std::make_shared<std::vector<std::byte>>();
		CodecStatus status = Encode(values, *bytes, true);
		if (status == CodecStatus::Ok && bytes->size() > maximum) status = CodecStatus::TooLarge;
		if (status == CodecStatus::Ok) {
			answer.Arguments = std::move(bytes);
		} else {
			answer.Kind = RemoteCallKind::Failure;
			answer.Arguments = Reason(
				std::string("the answer is refused: ") + Describe(status) + " (limit " +
				std::to_string(maximum) + " bytes)"
			);
		}
		RemoteTraffic &traffic = Reach(store);
		if (answer.ToServer)
			Push(store, traffic.ToServer, std::move(answer), "the queue to the server");
		else if (question.Sender == ecs::NULL_ENTITY || store.Alive(question.Sender))
			Push(store, traffic.ToPlayers[question.Sender.Id], std::move(answer), "the queue to one player");
	}

	void ForgetRemoteQuestion(Store &store, uint64_t question) {
		const auto *traffic = store.Resource<RemoteTraffic>();
		if (traffic != nullptr && traffic->Open.contains(question)) Reach(store).Open.erase(question);
	}

	bool EncodeRemoteEvent(Entity event, bool toServer, ScriptValue &arguments, std::vector<std::byte> &out) {
		out.clear();
		std::vector<std::byte> bytes;
		if (arguments.Tag != ValueTag::Array || Encode(arguments, bytes, true) != CodecStatus::Ok ||
			bytes.size() > (toServer ? REMOTE_EVENT_MAXIMUM_REQUEST_BYTES : REMOTE_EVENT_MAXIMUM_PUSH_BYTES))
			return false;
		out = Frame({.Event = event, .ToServer = toServer}, bytes);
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
		if (AwaitsLastShard(store, player)) return;
		Drain(Reach(store).ToPlayers[player.Id], send);
	}

	namespace {
		// @param passes Whether the other shards of a split world have to hear a request.
		bool Accept(Store &store, std::span<const std::byte> message, Entity sender, bool passes) {
			core::ByteReader reader(message);
			const uint32_t magic = reader.ReadUInt32();
			const uint16_t version = reader.ReadUInt16();
			const uint8_t toServer = reader.ReadUInt8();
			const uint8_t kindByte = reader.ReadUInt8();
			const Entity event(reader.ReadUInt64());
			const uint64_t question = reader.ReadUInt64();
			if (reader.Failed() || magic != MAGIC || version != VERSION ||
				kindByte > static_cast<uint8_t>(RemoteCallKind::Failure))
				return false;
			const auto kind = static_cast<RemoteCallKind>(kindByte);
			if ((kind == RemoteCallKind::Fire) != (question == 0)) return false;

			const bool fromPlayer = sender != ecs::NULL_ENTITY;
			const size_t maximum =
				fromPlayer ? REMOTE_EVENT_MAXIMUM_REQUEST_BYTES : REMOTE_EVENT_MAXIMUM_PUSH_BYTES;
			const std::span<const std::byte> arguments = message.subspan(HEADER_BYTES);
			if (toServer != (fromPlayer ? 1 : 0) || arguments.size() > maximum) return false;
			if (fromPlayer) {
				// An authority already has every event it will ever be asked for.
				if (!store.Alive(sender) || !store.IsA(sender, scene::PlayerClass()) ||
					!Carries(store, event, kind))
					return false;
				// Something made since the last publish has no row to read yet. A tree
				// that has not changed since costs a few compares.
				scene::SyncReplicate(store);
				if (!NameableBy(store, sender, event)) return false;
			}
			RemoteCall call{kind, question, event, sender, fromPlayer, nullptr};
			// An answer is taken only for a question this end asked that peer, so a
			// client cannot fill the queue with them.
			if ((kind == RemoteCallKind::Answer || kind == RemoteCallKind::Failure) &&
				!Settle(Reach(store), call))
				// Another shard may have asked it.
				return fromPlayer && passes && PassRequestOn(store, message, sender);
			const bool answers = kind == RemoteCallKind::Answer || kind == RemoteCallKind::Failure;
			if (fromPlayer && passes && !answers) (void)PassRequestOn(store, message, sender);

			std::deque<RemoteCall> &arrived = Reach(store).Arrived;
			if (fromPlayer) {
				const auto held = [&](const RemoteCall &waiting) { return waiting.Sender == sender; };
				// One client filling the queue costs that client its own oldest call.
				if (static_cast<size_t>(std::ranges::count_if(arrived, held)) >=
					REMOTE_EVENT_MAXIMUM_WAITING_PER_SENDER) {
					const auto oldest = std::ranges::find_if(arrived, held);
					const RemoteCall dropped = std::move(*oldest);
					arrived.erase(oldest);
					Refuse(store, dropped, true);
				}
			}
			call.Arguments = std::make_shared<std::vector<std::byte>>(arguments.begin(), arguments.end());
			Push(store, arrived, std::move(call), "the arrival queue");
			return true;
		}
	}

	bool AcceptRemoteEvent(Store &store, std::span<const std::byte> message, Entity sender) {
		return Accept(store, message, sender, true);
	}

	bool AcceptShardRequest(Store &store, std::span<const std::byte> message, Entity sender) {
		return sender != ecs::NULL_ENTITY && Accept(store, message, sender, false);
	}

	bool AcceptShardPush(Store &store, std::span<const std::byte> message, Entity player, bool early) {
		core::ByteReader reader(message);
		const uint32_t magic = reader.ReadUInt32();
		const uint16_t version = reader.ReadUInt16();
		const uint8_t toServer = reader.ReadUInt8();
		const uint8_t kind = reader.ReadUInt8();
		const Entity event(reader.ReadUInt64());
		const uint64_t question = reader.ReadUInt64();
		if (reader.Failed() || magic != MAGIC || version != VERSION || toServer != 0 ||
			kind > static_cast<uint8_t>(RemoteCallKind::Failure) ||
			(kind == static_cast<uint8_t>(RemoteCallKind::Fire)) != (question == 0) ||
			message.size() - HEADER_BYTES > REMOTE_EVENT_MAXIMUM_PUSH_BYTES || !store.Alive(player) ||
			!store.IsA(player, scene::PlayerClass()))
			return false;
		const auto arguments = message.subspan(HEADER_BYTES);
		RemoteCall push{static_cast<RemoteCallKind>(kind), question, event};
		push.Arguments = std::make_shared<std::vector<std::byte>>(arguments.begin(), arguments.end());
		RemoteTraffic &traffic = Reach(store);
		Push(
			store,
			(early ? traffic.Early : traffic.ToPlayers)[player.Id],
			std::move(push),
			"the queue to one player"
		);
		return true;
	}

	void JoinEarlyPushes(Store &store, Entity player) {
		const auto *held = store.Resource<RemoteTraffic>();
		if (held == nullptr || !held->Early.contains(player.Id)) return;
		RemoteTraffic &traffic = Reach(store);
		std::deque<RemoteCall> all = std::move(traffic.Early[player.Id]);
		traffic.Early.erase(player.Id);
		std::deque<RemoteCall> &later = traffic.ToPlayers[player.Id];
		// Put behind them one by one, so the limit holds for both together.
		for (RemoteCall &call : std::exchange(later, {}))
			Push(store, all, std::move(call), "the queue to one player");
		later = std::move(all);
	}

	void TakeFarPushes(
		Store &store,
		const std::function<bool(Entity)> &stays,
		const std::function<void(Entity, std::vector<std::byte>)> &body
	) {
		const auto *traffic = store.Resource<RemoteTraffic>();
		if (traffic == nullptr) return;
		std::vector<uint64_t> far;
		for (const auto &[player, calls] : traffic->ToPlayers)
			if (!calls.empty() && scene::IsGhost(store, Entity{player}) && !stays(Entity{player}))
				far.push_back(player);
		for (const uint64_t player : far) {
			for (const RemoteCall &call : std::exchange(Reach(store).ToPlayers[player], {}))
				body(Entity{player}, Frame(call, *call.Arguments));
		}
	}

	std::vector<RemoteEventArrival>
	TakeRemoteEvents(Store &store, const HostRole &role, const std::function<bool(Entity, bool)> &connected) {
		std::vector<RemoteEventArrival> taken;
		const auto *waiting = store.Resource<RemoteTraffic>();
		if (waiting == nullptr) return taken;
		FailLostQuestions(store, taken);
		for (const RemoteEventArrival &failure : taken)
			Reach(store).Open.erase(failure.Question);

		if (role.Server && !(waiting->ToPlayers.empty() && waiting->Early.empty())) {
			// A queue goes with its player.
			const auto left = [&](const auto &entry) {
				const Entity player(entry.first);
				return player != ecs::NULL_ENTITY && !store.Alive(player);
			};
			std::erase_if(Reach(store).ToPlayers, left);
			std::erase_if(Reach(store).Early, left);
		}
		if (role.Server && role.Client) {
			RemoteTraffic &traffic = Reach(store);
			const auto *local = store.Resource<scene::LocalPlayer>();
			const Entity viewer = local != nullptr && store.Alive(local->Instance) &&
										  store.IsA(local->Instance, scene::PlayerClass())
									  ? local->Instance
									  : ecs::NULL_ENTITY;
			const auto cross = [&](RemoteCall &call, Entity sender) {
				call.Sender = sender;
				const bool asks = call.Kind == RemoteCallKind::Fire || call.Kind == RemoteCallKind::Ask;
				if (asks || Settle(traffic, call))
					Push(store, traffic.Arrived, std::move(call), "the arrival queue");
			};
			for (RemoteCall &call : traffic.ToServer)
				cross(call, viewer);
			traffic.ToServer.clear();
			if (const auto pushes = traffic.ToPlayers.find(viewer.Id); pushes != traffic.ToPlayers.end())
				for (RemoteCall &call : pushes->second)
					cross(call, ecs::NULL_ENTITY);
			// No link leads to any other player from here.
			for (const auto &[player, calls] : traffic.ToPlayers)
				if (player != viewer.Id)
					for (const RemoteCall &call : calls)
						Refuse(store, call, false);
			traffic.ToPlayers.clear();
		}
		if (waiting->Arrived.empty()) return taken;

		// What a sender may name is read below, and a world played without a
		// publish has nobody else to bring it current.
		if (role.Server) scene::SyncReplicate(store);
		std::deque<RemoteCall> &arrived = Reach(store).Arrived;
		std::deque<RemoteCall> held;
		for (RemoteCall &call : arrived) {
			const bool asks = call.Kind == RemoteCallKind::Fire || call.Kind == RemoteCallKind::Ask;
			// A caller who left is not a player a handler can be given.
			if (asks && call.Sender != ecs::NULL_ENTITY && !store.Alive(call.Sender)) continue;
			if (asks && !Carries(store, call.Event, call.Kind)) {
				// The authority destroyed it; a client may still be about to receive it.
				if (!call.ToServer) held.push_back(std::move(call));
				continue;
			}
			if (asks && !connected(call.Event, call.ToServer)) {
				if (call.ToServer && IsKeptElsewhere(store)) continue;
				held.push_back(std::move(call));
				continue;
			}
			RemoteEventArrival arrival{call.Kind, call.Question, call.Event, call.Sender, call.ToServer, {}};
			if (Decode(*call.Arguments, arrival.Arguments, true) != CodecStatus::Ok ||
				arrival.Arguments.Tag != ValueTag::Array) {
				ENGINE_WARN_EVERY(
					1.0, "remote events: malformed arguments for '{}'", store.GetFullName(call.Event)
				);
				if (call.Kind == RemoteCallKind::Fire) continue;
				// Whoever waits hears about it rather than waiting for good.
				ScriptValue why(ValueTag::Array);
				why.Items.emplace_back(ValueTag::String).Text = "the values could not be read";
				if (call.Kind == RemoteCallKind::Ask) {
					AnswerRemoteFunction(store, arrival, false, why);
					continue;
				}
				arrival.Kind = RemoteCallKind::Failure;
				arrival.Arguments = std::move(why);
			}
			KeepShared(store, arrival.Arguments, call.Sender);
			taken.push_back(std::move(arrival));
		}
		arrived = std::move(held);
		return taken;
	}
}
