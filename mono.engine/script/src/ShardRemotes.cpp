#include "ShardCalls.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/streaming/ShardGhosts.hpp>
#include <engine/scene/streaming/WorldShard.hpp>
#include <engine/script/RemoteEvent.hpp>
#include <engine/script/ShardRemotes.hpp>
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
		constexpr uint8_t CALLS_VERSION = 1;
		constexpr uint32_t EVERY_SHARD = 0xFFFF'FFFFu;
		// The header of a user-lane envelope and the most one may carry.
		constexpr size_t MESSAGE_BYTES = REMOTE_EVENT_MAXIMUM_PUSH_BYTES + 64;
		constexpr size_t CALL_BYTES = 4 + 4 + 8 + 4;

		struct ShardCall {
			uint64_t Sequence = 0;
			uint32_t Origin = 0;
			// The shard that has the player, or `EVERY_SHARD` for what a player says.
			uint32_t Target = EVERY_SHARD;
			Entity Player;
			std::vector<std::byte> Message;
		};

		struct Outgoing {
			std::deque<ShardCall> Calls;
			uint64_t Last = 0;
		};
		struct Heard {
			// The handle block of the run that spoke. No two runs have the same.
			uint32_t Run = 0;
			uint64_t Sequence = 0;
		};

		// Resource, by shard.
		struct ShardCalls {
			std::map<uint32_t, Outgoing> Out;
			std::map<uint32_t, Heard> In;
		};

		ShardCalls &Reach(ecs::Store &store) {
			if (!store.HasResource<ShardCalls>()) store.SetResource(ShardCalls{});
			return *store.ResourceMutable<ShardCalls>();
		}

		void Queue(ecs::Store &store, uint32_t to, ShardCall call) {
			Outgoing &out = Reach(store).Out[to];
			const auto from = [&](const ShardCall &waiting) {
				return waiting.Player == call.Player && waiting.Target == EVERY_SHARD;
			};
			if (call.Target == EVERY_SHARD &&
				static_cast<size_t>(std::ranges::count_if(out.Calls, from)) >= limits::WAITING_PER_PLAYER) {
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

		void Collect(ecs::Store &store, std::vector<world::TickExchangeRequest> &out) {
			const auto *shard = store.Resource<scene::WorldShard>();
			if (shard == nullptr) return;
			TakeFarPushes(store, [&](Entity player, std::vector<std::byte> message) {
				const auto *ghost = store.Get<scene::ShardGhost>(player);
				Send(store, *shard, {0, shard->Shard, ghost->Owner, player, std::move(message)});
			});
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
				call.Origin = reader.ReadUInt32();
				call.Target = reader.ReadUInt32();
				call.Player = Entity{reader.ReadUInt64()};
				const uint32_t size = reader.ReadUInt32();
				if (reader.Failed() || size > MESSAGE_BYTES || size > reader.Remaining() ||
					call.Origin >= shard.Table.ShardCount() || call.Origin == shard.Shard ||
					(call.Target != EVERY_SHARD && call.Target >= shard.Table.ShardCount()) ||
					// Only the home shard speaks for others.
					(from != 0 && call.Origin != from) || ecs::Store::IsPredicted(call.Player))
					return std::nullopt;
				const auto bytes = payload.subspan(reader.Position(), size);
				call.Message.assign(bytes.begin(), bytes.end());
				(void)reader.Skip(size);
				calls.push_back(std::move(call));
			}
			return reader.AtEnd() ? std::optional(std::move(calls)) : std::nullopt;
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
			Heard heard = Reach(store).In[*from];
			if (heard.Run != run) heard = {run, 0};
			for (ShardCall &call : *calls) {
				if (call.Sequence <= heard.Sequence) continue;
				heard.Sequence = call.Sequence;
				if (shard->IsHome()) Send(store, *shard, call);
				if (call.Target == EVERY_SHARD)
					(void)AcceptShardRequest(store, call.Message, call.Player);
				else if (call.Target == shard->Shard)
					(void)AcceptShardPush(store, call.Message, call.Player);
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
		const world::TickExchangeChannel channel{std::string(CHANNEL), Collect, Serve, Apply, true};
		return world::RegisterTickExchangeChannel(channel) && world::OpenTickExchange(store, CHANNEL, 1);
	}

	bool PassRequestOn(ecs::Store &store, std::span<const std::byte> message, Entity sender) {
		const auto *shard = store.Resource<scene::WorldShard>();
		if (shard == nullptr) return false;
		Send(store, *shard, {0, shard->Shard, EVERY_SHARD, sender, {message.begin(), message.end()}});
		return true;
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
