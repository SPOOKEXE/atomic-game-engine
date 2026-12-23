#include "ShardCalls.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Chat.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/streaming/ShardBirths.hpp>
#include <engine/scene/streaming/ShardGhosts.hpp>
#include <engine/scene/streaming/ShardPassenger.hpp>
#include <engine/scene/streaming/WorldShard.hpp>
#include <engine/script/RemoteEvent.hpp>
#include <engine/script/ShardRemotes.hpp>
#include <engine/script/TextChatService.hpp>
#include <engine/world/TickExchange.hpp>

#include <algorithm>
#include <deque>
#include <map>
#include <optional>
#include <string>
#include <utility>

namespace engine::script {
	namespace {
		using ecs::Entity;
		namespace limits = shard_remote_limits;

		constexpr std::string_view CHANNEL = "script.remotes";
		constexpr uint8_t CALLS_VERSION = 4;
		constexpr uint32_t EVERY_SHARD = 0xFFFF'FFFFu;
		// The header of a user-lane envelope and the most one may carry.
		constexpr size_t MESSAGE_BYTES = REMOTE_EVENT_MAXIMUM_PUSH_BYTES + 64;
		constexpr size_t CALL_BYTES = 1 + 4 + 4 + 8 + 4;
		// Ticks between two looks at who is not in every channel yet.
		constexpr uint64_t JOIN_INTERVAL = 30;
		// Ticks the home shard waits to hear that a player is in the shard that speaks for them.
		constexpr uint64_t DOUBT_TICKS = 4;
		// And it remembers where one was who has left.
		constexpr uint64_t STAY_TICKS = 60;

		// Ticks a player who crossed is not sent anything when the shard they left is silent.
		constexpr uint64_t AWAIT_TICKS = 60;

		// `Passed` says that a shard has passed on all it had for a player who left it.
		enum class CallKind : uint8_t { Remote, ChatSend, ChatDelivery, Character, Passed };

		struct ShardCall {
			uint64_t Sequence = 0;
			uint32_t Origin = 0;
			// The shard that has the player, or `EVERY_SHARD` for what a player says.
			uint32_t Target = EVERY_SHARD;
			Entity Player;
			std::vector<std::byte> Message;
			CallKind Kind = CallKind::Remote;
			// Tells a player no. Known only where it is made.
			bool Refuses = false;

			// Whether a player or a script outside the home shard says it, and it is no
			// answer to one.
			bool IsSaid() const {
				return Kind == CallKind::ChatSend || (Kind == CallKind::Remote && Target == EVERY_SHARD);
			}
		};

		struct Outgoing {
			std::deque<ShardCall> Calls;
			uint64_t Last = 0;
		};
		struct Heard {
			// The handle block of the run that spoke. No two runs have the same.
			uint32_t Run = 0;
			uint64_t Sequence = 0;
			// Who the next call is from, while nobody knows them to be in that shard.
			Entity Doubted;
			uint64_t DoubtedAt = 0;
		};
		// The shard a player is in, and the one before.
		struct Stay {
			uint32_t Now = 0;
			uint32_t Before = 0;
			uint64_t Seen = 0;
		};

		// Which shard a player came from, and since when that is awaited.
		struct Awaited {
			uint32_t From = 0;
			uint64_t Since = 0;
		};
		// Which shard a player went to, and when.
		struct Departed {
			uint32_t To = 0;
			uint64_t Since = 0;
		};

		// Resource, by shard.
		struct ShardCalls {
			std::map<uint32_t, Outgoing> Out;
			std::map<uint32_t, Heard> In;
			// By player.
			std::map<uint64_t, Stay> Stays;
			// Players who came here, until the shard they left says `Passed`.
			std::map<uint64_t, Awaited> Arrived;
			// Players who left, until this shard has said `Passed`.
			std::map<uint64_t, Departed> Left;
		};

		ShardCalls &Reach(ecs::Store &store) {
			if (!store.HasResource<ShardCalls>()) store.SetResource(ShardCalls{});
			return *store.ResourceMutable<ShardCalls>();
		}

		void Queue(ecs::Store &store, uint32_t to, ShardCall call) {
			Outgoing &out = Reach(store).Out[to];
			const auto alike = [&](const ShardCall &waiting) {
				return waiting.Player == call.Player && waiting.Refuses == call.Refuses &&
					   waiting.IsSaid() == call.IsSaid();
			};
			const size_t most = call.Refuses	? limits::REFUSALS_PER_PLAYER
								: call.IsSaid() ? limits::WAITING_PER_PLAYER
												: limits::WAITING;
			if (most != limits::WAITING &&
				static_cast<size_t>(std::ranges::count_if(out.Calls, alike)) >= most) {
				core::Metrics::Count("shard.remotes.dropped", 1.0);
				return;
			}
			if (out.Calls.size() >= limits::WAITING) {
				ENGINE_WARN_EVERY(
					10.0, "shard: too many remote calls wait for another shard, so the oldest is dropped"
				);
				core::Metrics::Count("shard.remotes.dropped", 1.0);
				out.Calls.pop_front();
			}
			call.Sequence = ++out.Last;
			out.Calls.push_back(std::move(call));
		}

		// Sends a call towards where it is wanted: by way of the home shard, or from it.
		void Send(ecs::Store &store, const scene::WorldShard &shard, const ShardCall &call) {
			if (!shard.IsHome()) return Queue(store, 0, call);
			for (uint32_t other = 1; other < shard.Table.ShardCount(); other++)
				if (other != call.Origin && (call.Target == EVERY_SHARD || call.Target == other))
					Queue(store, other, call);
		}

		// Whether a pushed remote tells its client that a question was not taken.
		bool IsFailure(std::span<const std::byte> message) {
			return message.size() > 7 &&
				   message[7] == std::byte{static_cast<uint8_t>(RemoteCallKind::Failure)};
		}

		// Ticks after a player has left in which something may still come here for them. The home
		// shard hears of it a tick late, another one yet a tick later, and what that one sent
		// before passes the home shard.
		uint64_t PassingTicks(const scene::WorldShard &shard) {
			return std::min<uint64_t>(shard.Table.ShardCount() - 1, 3);
		}

		// Ends the wait for the shard a player left.
		void Settle(ecs::Store &store, Entity player) {
			Reach(store).Arrived.erase(player.Id);
			JoinEarlyPushes(store, player);
		}

		// Notes which shard each player is in, and who came or left.
		void NoteStays(ecs::Store &store, const scene::WorldShard &shard) {
			ShardCalls &all = Reach(store);
			std::map<uint64_t, Stay> &stays = all.Stays;
			const uint64_t tick = store.Time().Tick;
			store.EachChild(scene::PlayersOf(store), [&](Entity player) {
				const auto *ghost = store.Get<scene::ShardGhost>(player);
				const uint32_t now = ghost == nullptr ? shard.Shard : ghost->Owner;
				Stay &stay = stays.try_emplace(player.Id, Stay{now, now}).first->second;
				if (stay.Now != now) {
					stay = {now, stay.Now};
					if (now == shard.Shard) {
						all.Arrived[player.Id] = {stay.Before, tick};
						all.Left.erase(player.Id);
					} else if (stay.Before == shard.Shard) {
						all.Left[player.Id] = {now, tick};
					}
				}
				stay.Seen = tick;
			});
			std::erase_if(all.Left, [&](const auto &left) { return !stays.contains(left.first); });
			std::erase_if(all.Arrived, [&](const auto &came) { return !stays.contains(came.first); });
			std::vector<Entity> late;
			for (const auto &[player, awaited] : all.Arrived)
				if (awaited.Since + AWAIT_TICKS < tick) late.push_back(Entity{player});
			for (const Entity player : late) {
				core::Metrics::Count("shard.remotes.not_passed", 1.0);
				Settle(store, player);
			}
			// What a player said last may come after they left.
			std::erase_if(stays, [&](const auto &stay) { return stay.second.Seen + STAY_TICKS < tick; });
		}

		// Whether the home shard knows a shard to have the player, or to have had them last.
		// What they said there may come after they have gone on.
		bool SpeaksFor(ecs::Store &store, uint32_t shard, const ShardCall &call) {
			const bool asks = call.IsSaid() || call.Kind == CallKind::ChatDelivery;
			// A script may say something to all of them.
			if (!asks || (call.Kind != CallKind::Remote && call.Player == ecs::NULL_ENTITY)) return true;
			const std::map<uint64_t, Stay> &stays = Reach(store).Stays;
			const auto stay = stays.find(call.Player.Id);
			return stay != stays.end() && (stay->second.Now == shard || stay->second.Before == shard);
		}

		void Collect(ecs::Store &store, std::vector<world::TickExchangeRequest> &out) {
			const auto *shard = store.Resource<scene::WorldShard>();
			if (shard == nullptr) return;
			NoteStays(store, *shard);
			// What the shard before has not passed on yet goes first.
			const auto waits = [&](Entity player) { return Reach(store).Arrived.contains(player.Id); };
			TakeFarPushes(store, waits, [&](Entity player, std::vector<std::byte> message) {
				// To the shard they went to until `Passed` is said there, even if they went on.
				const auto &left = Reach(store).Left;
				const auto departed = left.find(player.Id);
				const uint32_t owner = departed == left.end() ? store.Get<scene::ShardGhost>(player)->Owner
															  : departed->second.To;
				ShardCall call{0, shard->Shard, owner, player, std::move(message)};
				call.Refuses = IsFailure(call.Message);
				Send(store, *shard, call);
			});
			TakeFarChat(store, [&](const TextChatMessage &message, Entity player) {
				ShardCall call{0, shard->Shard, store.Get<scene::ShardGhost>(player)->Owner, player, {}};
				call.Message = EncodeShardChatDelivery(message, {&player, 1}, false);
				call.Kind = CallKind::ChatDelivery;
				call.Refuses = message.Status != TextChatStatus::Success;
				Send(store, *shard, call);
			});
			std::vector<std::pair<Entity, uint32_t>> passed;
			for (const auto &[player, left] : Reach(store).Left)
				if (left.Since + PassingTicks(*shard) <= store.Time().Tick && !waits(Entity{player}))
					passed.emplace_back(Entity{player}, left.To);
			for (const auto &[player, to] : passed) {
				Reach(store).Left.erase(player.Id);
				Send(store, *shard, {0, shard->Shard, to, player, {}, CallKind::Passed});
			}
			if (store.Time().Tick % JOIN_INTERVAL == 0) JoinFarPlayers(store);
			const auto *calls = store.Resource<ShardCalls>();
			if (calls == nullptr) return;
			for (const auto &[other, waiting] : calls->Out) {
				if (waiting.Calls.empty()) continue;
				core::ByteWriter body;
				uint32_t count = 0;
				for (const ShardCall &call : waiting.Calls) {
					if (count == limits::CALLS ||
						body.Size() + CALL_BYTES + call.Message.size() > limits::BYTES)
						break;
					body.WriteUInt8(static_cast<uint8_t>(call.Kind));
					body.WriteUInt32(call.Origin);
					body.WriteUInt32(call.Target);
					body.WriteUInt64(call.Player.Id);
					body.WriteUInt32(static_cast<uint32_t>(call.Message.size()));
					body.WriteRaw(call.Message.data(), call.Message.size());
					count++;
				}
				core::ByteWriter writer;
				writer.WriteUInt8(CALLS_VERSION);
				writer.WriteUInt32(store.HandleBlock());
				// They were given their numbers one after the other.
				writer.WriteUInt64(waiting.Calls.front().Sequence);
				writer.WriteUInt32(count);
				writer.WriteRaw(body.Bytes().data(), body.Size());
				world::TickExchangeRequest request;
				request.Stamp.DestinationWorld = shard->Table.NameOf(other).Text();
				request.Payload = writer.TakeBytes();
				out.push_back(std::move(request));
			}
		}

		std::optional<std::vector<ShardCall>> ReadCalls(
			std::span<const std::byte> payload, const scene::WorldShard &shard, uint32_t from, uint32_t &run
		) {
			core::ByteReader reader(payload);
			const uint8_t version = reader.ReadUInt8();
			run = reader.ReadUInt32();
			const uint64_t first = reader.ReadUInt64();
			const uint32_t count = reader.ReadUInt32();
			if (reader.Failed() || version != CALLS_VERSION || run == 0 || first == 0 || count == 0 ||
				count > limits::CALLS || count > reader.Remaining() / CALL_BYTES)
				return std::nullopt;
			std::vector<ShardCall> calls;
			for (uint32_t index = 0; index < count; index++) {
				ShardCall call;
				call.Sequence = first + index;
				const uint8_t kind = reader.ReadUInt8();
				call.Kind = static_cast<CallKind>(kind);
				call.Origin = reader.ReadUInt32();
				call.Target = reader.ReadUInt32();
				call.Player = Entity{reader.ReadUInt64()};
				const uint32_t size = reader.ReadUInt32();
				if (reader.Failed() || size > MESSAGE_BYTES || size > reader.Remaining() ||
					call.Origin >= shard.Table.ShardCount() || call.Origin == shard.Shard ||
					(call.Target != EVERY_SHARD && call.Target >= shard.Table.ShardCount()) ||
					// Only the home shard speaks for others.
					(from != 0 && call.Origin != from) || ecs::Store::IsPredicted(call.Player) ||
					kind > static_cast<uint8_t>(CallKind::Passed) ||
					// It alone decides about text chat.
					(call.Kind == CallKind::ChatSend && call.Target != 0) ||
					(call.Kind == CallKind::ChatDelivery && call.Target == EVERY_SHARD) ||
					((call.Kind == CallKind::Character || call.Kind == CallKind::Passed) &&
					 (call.Target == EVERY_SHARD || size != 0)))
					return std::nullopt;
				const auto bytes = payload.subspan(reader.Position(), size);
				call.Message.assign(bytes.begin(), bytes.end());
				(void)reader.Skip(size);
				calls.push_back(std::move(call));
			}
			return reader.AtEnd() ? std::optional(std::move(calls)) : std::nullopt;
		}

		void TakeChatCall(ecs::Store &store, const scene::WorldShard &shard, const ShardCall &call) {
			if (call.Target != shard.Shard) return;
			if (call.Kind == CallKind::ChatSend) {
				if (const auto said = DecodeShardChatSend(call.Message)) {
					if (call.Player == ecs::NULL_ENTITY)
						(void)PostSystemMessage(store, said->Channel, said->Text);
					else
						(void)SubmitTextChat(store, call.Player, said->Channel, said->Text);
					return;
				}
			} else if (auto heard = DecodeShardChatDelivery(call.Message)) {
				// Only the home shard says what everybody keeps.
				AcceptShardChat(
					store,
					std::move(heard->Message),
					std::move(heard->Recipients),
					heard->Logged && call.Origin == 0
				);
				return;
			}
			ENGINE_WARN_EVERY(10.0, "shard: a text message from another shard could not be read");
			core::Metrics::Count("shard.remotes.dropped", 1.0);
		}

		world::TickExchangeStatus
		Serve(ecs::Store &store, const world::TickExchangeRequest &request, std::vector<std::byte> &payload) {
			using world::TickExchangeStatus;
			const auto *shard = store.Resource<scene::WorldShard>();
			const auto from =
				shard == nullptr ? std::nullopt : shard->Table.ShardNamed(request.Stamp.SourceWorld);
			if (!from || *from == shard->Shard || (!shard->IsHome() && *from != 0))
				return TickExchangeStatus::Refused;
			uint32_t run = 0;
			auto calls = ReadCalls(request.Payload, *shard, *from, run);
			if (!calls) return TickExchangeStatus::Refused;
			// Whether the shard a player left says it, and has more.
			const auto comesFromLast = [&](const ShardCall &call) {
				const auto &arrived = Reach(store).Arrived;
				const auto awaited = arrived.find(call.Player.Id);
				return awaited != arrived.end() && awaited->second.From == call.Origin;
			};
			Heard heard = Reach(store).In[*from];
			if (heard.Run != run) {
				heard = {};
				heard.Run = run;
			}
			for (ShardCall &call : *calls) {
				if (call.Sequence <= heard.Sequence) continue;
				if (shard->IsHome() && !SpeaksFor(store, *from, call)) {
					const uint64_t now = store.Time().Tick;
					if (heard.Doubted != call.Player) {
						heard.Doubted = call.Player;
						heard.DoubtedAt = now;
					}
					// The player may have come there in this tick. The other shard sends it again.
					if (now - heard.DoubtedAt < DOUBT_TICKS) break;
					heard.Sequence = call.Sequence;
					core::Metrics::Count("shard.remotes.refused", 1.0);
					ENGINE_WARN_EVERY(
						10.0, "shard: '{}' spoke for a player it does not have", request.Stamp.SourceWorld
					);
					continue;
				}
				heard.Doubted = ecs::NULL_ENTITY;
				heard.Sequence = call.Sequence;
				if (shard->IsHome()) Send(store, *shard, call);
				if (call.Kind == CallKind::Character) {
					if (call.Target != shard->Shard) continue;
					// They may have gone on since.
					if (!AskForCharacter(store, call.Player)) scene::WantCharacter(store, call.Player);
				} else if (call.Kind == CallKind::Passed) {
					if (call.Target == shard->Shard && comesFromLast(call)) Settle(store, call.Player);
				} else if (call.Kind != CallKind::Remote)
					TakeChatCall(store, *shard, call);
				else if (call.Target == EVERY_SHARD)
					(void)AcceptShardRequest(store, call.Message, call.Player);
				else if (call.Target == shard->Shard)
					(void)AcceptShardPush(store, call.Message, call.Player, comesFromLast(call));
			}
			Reach(store).In[*from] = heard;
			core::ByteWriter writer;
			writer.WriteUInt32(run);
			writer.WriteUInt64(heard.Sequence);
			payload = writer.TakeBytes();
			return TickExchangeStatus::Complete;
		}

		void Apply(ecs::Store &store, std::span<const world::TickExchangeReply> replies) {
			const auto *shard = store.Resource<scene::WorldShard>();
			if (shard == nullptr) return;
			for (const world::TickExchangeReply &reply : replies) {
				const auto other = shard->Table.ShardNamed(reply.Stamp.DestinationWorld);
				if (!other || reply.Status != world::TickExchangeStatus::Complete) continue;
				core::ByteReader reader(reply.Payload);
				const uint32_t run = reader.ReadUInt32();
				const uint64_t heard = reader.ReadUInt64();
				if (reader.Failed() || !reader.AtEnd() || run != store.HandleBlock()) continue;
				std::deque<ShardCall> &waiting = Reach(store).Out[*other].Calls;
				while (!waiting.empty() && waiting.front().Sequence <= heard)
					waiting.pop_front();
			}
		}
	}

	bool OpenShardRemotes(ecs::Store &store) {
		// Calls stay in the queue until the other shard says it heard them.
		ReachTextChat(store).Fanout = true;
		const world::TickExchangeChannel channel{std::string(CHANNEL), Collect, Serve, Apply, true};
		return world::RegisterTickExchangeChannel(channel) && world::OpenTickExchange(store, CHANNEL, 1);
	}

	bool PassRequestOn(ecs::Store &store, std::span<const std::byte> message, Entity sender) {
		const auto *shard = store.Resource<scene::WorldShard>();
		if (shard == nullptr) return false;
		Send(store, *shard, {0, shard->Shard, EVERY_SHARD, sender, {message.begin(), message.end()}});
		return true;
	}

	bool AskHomeToChat(ecs::Store &store, Entity player, std::string_view channel, std::string_view text) {
		const auto *shard = store.Resource<scene::WorldShard>();
		if (shard == nullptr || shard->IsHome()) return false;
		ShardCall call{0, shard->Shard, 0, player, EncodeShardChatSend(channel, text), CallKind::ChatSend};
		Send(store, *shard, call);
		return true;
	}

	bool AskForCharacter(ecs::Store &store, Entity player) {
		const auto *shard = store.Resource<scene::WorldShard>();
		const auto *ghost = store.Get<scene::ShardGhost>(player);
		if (shard == nullptr || ghost == nullptr || !store.IsA(player, scene::PlayerClass())) return false;
		Send(store, *shard, {0, shard->Shard, ghost->Owner, player, {}, CallKind::Character});
		return true;
	}

	void ShareTextChat(
		ecs::Store &store, const TextChatMessage &message, std::vector<Entity> &recipients, bool logged
	) {
		const auto *shard = store.Resource<scene::WorldShard>();
		if (shard == nullptr || !shard->IsHome()) return;
		std::map<uint32_t, std::vector<Entity>> far;
		std::erase_if(recipients, [&](Entity player) {
			const auto *ghost = store.Get<scene::ShardGhost>(player);
			if (ghost == nullptr) return false;
			far[ghost->Owner].push_back(player);
			return true;
		});
		for (uint32_t other = 1; other < shard->Table.ShardCount(); other++) {
			const std::vector<Entity> &there = far[other];
			for (size_t at = 0; at < there.size() || (at == 0 && logged); at += SHARD_CHAT_RECIPIENTS) {
				const auto some =
					std::span(there).subspan(at, std::min(there.size() - at, SHARD_CHAT_RECIPIENTS));
				ShardCall call{0, 0, other, {}, {}, CallKind::ChatDelivery};
				if (!logged) call = {0, 0, other, some.front(), {}, CallKind::ChatDelivery, true};
				call.Message = EncodeShardChatDelivery(message, some, logged && at == 0);
				Queue(store, other, std::move(call));
			}
		}
	}

	void JoinFarPlayers(ecs::Store &store) {
		const auto *shard = store.Resource<scene::WorldShard>();
		if (shard == nullptr || !shard->IsHome()) return;
		std::vector<Entity> far;
		store.EachChild(scene::PlayersOf(store), [&](Entity player) {
			if (scene::IsGhost(store, player)) far.push_back(player);
		});
		for (const Entity player : far)
			scene::JoinChatChannels(store, player);
	}

	bool AwaitsLastShard(const ecs::Store &store, Entity player) {
		const auto *shard = store.Resource<scene::WorldShard>();
		const auto *calls = shard == nullptr ? nullptr : store.Resource<ShardCalls>();
		if (calls == nullptr) return false;
		// They may be here before `NoteStays` ran.
		const auto stay = calls->Stays.find(player.Id);
		return calls->Arrived.contains(player.Id) ||
			   (stay != calls->Stays.end() && stay->second.Now != shard->Shard &&
				!scene::IsGhost(store, player));
	}

	bool IsKeptElsewhere(const ecs::Store &store) {
		const auto *shard = store.Resource<scene::WorldShard>();
		return shard != nullptr && !shard->IsHome();
	}

	void RegisterShardRemoteComponents() {
		ecs::Components::Register<ShardCalls>(
			"script.ShardCalls",
			[](core::ByteWriter &, const void *, size_t) {},
			[](core::ByteReader &, void *destination, size_t count) {
				auto *rows = static_cast<ShardCalls *>(destination);
				for (size_t row = 0; row < count; row++)
					rows[row] = {};
			}
		);
	}
}
