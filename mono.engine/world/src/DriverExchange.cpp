#include <engine/core/Bytes.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/world/Driver.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>

namespace engine::world {
	bool Driver::Distribute(const CellTable &table, ShardOpener opener) {
		if (!Settings_.CoordinateHostTicks || table.Revision() == 0 || TableOf(table.World()) != nullptr)
			return false;
		DistributedWorld &world = Distributed.emplace_back();
		world.Table = table;
		for (uint32_t shard = 0; shard < table.ShardCount(); shard++)
			world.Shards.emplace_back().World = table.NameOf(shard);
		LocalExchange.SetShardOpener(std::move(opener));
		return true;
	}

	const CellTable *Driver::TableOf(core::Name world) const {
		for (const DistributedWorld &distributed : Distributed)
			if (distributed.Table.ShardOf(world)) return &distributed.Table;
		return nullptr;
	}

	std::vector<Driver::ShardPlace> Driver::Shards() const {
		std::vector<ShardPlace> places;
		for (const DistributedWorld &world : Distributed)
			for (const GrantedShard &shard : world.Shards)
				places.push_back({shard.World, shard.Host, shard.Run});
		return places;
	}

	void Driver::StampShards(const HostStatus *host, TickExchangeCommand &command) {
		for (DistributedWorld &world : Distributed) {
			bool needsTable = false;
			bool stamped = false;
			for (GrantedShard &shard : world.Shards) {
				const WorldId id = Universe_.Find(shard.World);
				if (!id.IsValid() || Universe_.IsRemote(id) != (host != nullptr) ||
					(host != nullptr && Universe_.HostOf(id) != host->Name)) {
					continue;
				}
				const core::Name name = host == nullptr ? core::Name{} : host->Name;
				const uint32_t process = host == nullptr ? 0 : host->ProcessIndex;
				const uint32_t restarts = host == nullptr ? 0 : host->Restarts;
				// Another process than the one that had it, so another grant.
				if (shard.Run == 0 || shard.Host != name || shard.ProcessIndex != process ||
					shard.Restarts != restarts) {
					shard = {shard.World, name, process, restarts, ++ShardRuns, 0};
				}
				needsTable = needsTable || shard.Told != world.Table.Revision();
				stamped = true;
				command.Shards.push_back(
					{std::string(shard.World.Text()), shard.Run, world.Table.Revision()}
				);
			}
			if (!stamped || !needsTable) continue;
			core::ByteWriter writer;
			world.Table.Write(writer);
			command.Tables.push_back(writer.TakeBytes());
		}
	}

	bool Driver::SettleShards(const TickExchangeCommand &command, const TickExchangeResult &result) {
		if (result.Shards.size() != command.Shards.size()) return false;
		for (size_t at = 0; at < command.Shards.size(); at++) {
			const ShardStamp &stamp = command.Shards[at];
			const ShardAnswer &answer = result.Shards[at];
			if (answer.World != stamp.World || answer.Run != stamp.Run) return false;
			for (DistributedWorld &world : Distributed) {
				const auto number = world.Table.ShardOf(core::Name(stamp.World));
				if (!number) continue;
				// The same handle has to name the same thing in all of them.
				if (world.Authored.value_or(answer.Authored) != answer.Authored) {
					ENGINE_ERROR(
						"shard '{}' loaded something else than the others, so it cannot be run. Its host "
						"needs the same game and the same build.",
						stamp.World
					);
					return false;
				}
				world.Authored = answer.Authored;
				world.Shards[*number].Told = stamp.Revision;
			}
		}
		return true;
	}

	bool Driver::TickHosts(float frameSeconds, double now) {
		ENGINE_PROFILE("driver tick exchange");
		if (!std::isfinite(Settings_.TickExchangeSeconds) || Settings_.TickExchangeSeconds <= 0 ||
			Settings_.TickExchangeSeconds > 60 || ExchangeFrame == std::numeric_limits<uint64_t>::max())
			return false;
		struct Participant {
			core::Name Host;
			TickExchangeCommand Command;
			TickExchangeResult Result;
			std::vector<TickExchangeReply> ApplyReplies;
			std::vector<std::pair<size_t, size_t>> ReplyTargets;
			bool Waiting = false;
		};
		std::vector<Participant> participants(1);
		StampShards(nullptr, participants[0].Command);
		for (const auto &host : Supervisor_.Hosts()) {
			// Retired worlds answer Unavailable through the directory below. Their
			// failure must not freeze unrelated surviving worlds indefinitely.
			if (host.State == HostState::Failed) {
				if (host.Linked) Supervisor_.CloseLink(host.Name);
				continue;
			}
			// Nothing to tick, or building a world and answering nothing until it
			// has. The rest of the universe goes on without it.
			if (host.Held == 0 || host.Building) continue;

			// Started late, restarting or on its way out, so it is not waited for.
			// It joins at the first frame that finds it ready.
			if ((host.OnDemand || host.Joined || host.Restarts > 0) &&
				(!host.Linked || !host.Ready || host.RetireRequested || host.State != HostState::Running)) {
				continue;
			}
			if (!host.Linked || !host.Ready || host.State != HostState::Running) return false;
			participants.emplace_back();
			participants.back().Host = host.Name;
			StampShards(&host, participants.back().Command);
		}
		const auto started = std::chrono::steady_clock::now();
		const auto deadline = started + std::chrono::duration<double>(Settings_.TickExchangeSeconds);
		const uint64_t frame = ++ExchangeFrame;
		uint32_t round = 0;
		const auto awaitReplies = [&](auto until, bool requireSuccess) {
			for (;;) {
				const double elapsed =
					std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
				Stats.FramesReceived += Supervisor_.Pump(now + elapsed);
				core::Name waiting;
				for (size_t at = 1; at < participants.size(); ++at) {
					auto &participant = participants[at];
					if (!participant.Waiting) continue;
					if (auto result = Supervisor_.TakeTickExchange(participant.Host)) {
						participant.Result = std::move(*result);
						participant.Waiting = false;
						if (requireSuccess && !participant.Result.Success) return false;
					} else {
						if (!Supervisor_.StatusOf(participant.Host).Linked) return false;
						waiting = participant.Host;
					}
				}
				if (!waiting.IsValid()) return true;
				if (std::chrono::steady_clock::now() >= until) return false;
				ENGINE_PROFILE_CAT("host phase wait", core::ProfileCategory::Idle);
				// On one of them. The answers of the others are read with its own.
				Supervisor_.WaitFor(waiting, std::chrono::milliseconds(1));
			}
		};
		const auto phase = [&](TickExchangeOperation operation) {
			for (auto &participant : participants) {
				participant.Command.Operation = operation;
				participant.Command.Frame = frame;
				participant.Command.Round = round;
				participant.Command.FrameSeconds =
					operation == TickExchangeOperation::Begin ? frameSeconds : 0;
			}
			for (size_t at = 1; at < participants.size(); ++at) {
				auto &participant = participants[at];
				if (!Supervisor_.SendTickExchange(participant.Host, participant.Command)) return false;
				participant.Waiting = true;
			}
			participants[0].Result = LocalExchange.Handle(participants[0].Command);
			return participants[0].Result.Success && awaitReplies(deadline, true);
		};
		const auto validBarrierRecords = [&](const Participant &participant,
											 std::span<const FixedStepBarrierRecord> records) {
			if (records.size() > MAXIMUM_TICK_EXCHANGE_MESSAGES) return false;
			size_t bytes = sizeof(uint32_t);
			for (const auto &record : records) {
				if (record.World.empty() || record.Payload.size() > MAXIMUM_TICK_EXCHANGE_BYTES) return false;
				bytes += sizeof(uint32_t) + record.World.size() + sizeof(uint32_t) + record.Payload.size();
				if (bytes > MAXIMUM_TICK_EXCHANGE_BYTES) return false;
				const WorldId world = Universe_.Find(core::Name(record.World));
				if (!world.IsValid() || Universe_.HostOf(world) != participant.Host) return false;
			}
			return true;
		};
		const auto boundedBarrierRecords = [](std::span<const FixedStepBarrierRecord> records) {
			if (records.size() > MAXIMUM_TICK_EXCHANGE_MESSAGES) return false;
			size_t bytes = sizeof(uint32_t);
			for (const auto &record : records) {
				if (record.World.empty() || record.Payload.size() > MAXIMUM_TICK_EXCHANGE_BYTES) return false;
				bytes += sizeof(uint32_t) + record.World.size() + sizeof(uint32_t) + record.Payload.size();
				if (bytes > MAXIMUM_TICK_EXCHANGE_BYTES) return false;
			}
			return true;
		};
		const auto orderedUnique = [](std::vector<FixedStepBarrierRecord> &records) {
			std::sort(records.begin(), records.end(), [](const auto &left, const auto &right) {
				return left.World < right.World;
			});
			return std::adjacent_find(
					   records.begin(), records.end(), [](const auto &left, const auto &right) {
						   return left.World == right.World;
					   }
				   ) == records.end();
		};
		const auto cancel = [&] {
			LocalExchange.Disconnect();
			for (size_t at = 1; at < participants.size(); ++at) {
				auto &participant = participants[at];
				TickExchangeCommand command;
				command.Operation = TickExchangeOperation::Cancel;
				command.Frame = frame;
				command.Round = round;
				participant.Waiting = Supervisor_.SendTickExchange(participant.Host, command);
				if (!participant.Waiting) Supervisor_.CloseLink(participant.Host);
			}
			// An unacknowledged cancellation cannot leak a paused frame into the
			// next driver tick. Closing the link makes the host cancel on disconnect.
			(void)awaitReplies(std::chrono::steady_clock::now() + std::chrono::milliseconds(100), false);
			for (size_t at = 1; at < participants.size(); ++at)
				if (participants[at].Waiting) Supervisor_.CloseLink(participants[at].Host);
			ENGINE_WARN("driver cancelled host exchange frame {} round {}", frame, round);
			return false;
		};
		if (!phase(TickExchangeOperation::Begin)) {
			// A host that does not agree on what it runs is started again, because
			// asking it once more would fail every tick for everybody.
			for (size_t at = 1; at < participants.size(); ++at) {
				const auto &participant = participants[at];
				if (participant.Command.Shards.empty() || participant.Result.Frame != frame ||
					participant.Result.Success)
					continue;
				ENGINE_ERROR("host '{}' refused its shards and is closed.", participant.Host.Text());
				Supervisor_.CloseLink(participant.Host);
			}
			return cancel();
		}
		bool settled = true;
		for (auto &participant : participants) {
			if (!SettleShards(participant.Command, participant.Result)) {
				settled = false;
				if (participant.Host.IsValid()) Supervisor_.CloseLink(participant.Host);
			}
			participant.Command.Shards.clear();
			participant.Command.Tables.clear();
		}
		if (!settled) return cancel();
		uint32_t rounds = 0;
		for (const auto &participant : participants)
			rounds = std::max(rounds, participant.Result.Rounds);
		for (; round < rounds; ++round) {
			if (!phase(TickExchangeOperation::Collect)) return cancel();
			for (size_t source = 0; source < participants.size(); ++source) {
				auto &origin = participants[source];
				for (auto &request : origin.Result.Requests) {
					const size_t replyIndex = origin.ApplyReplies.size();
					TickExchangeReply unavailable;
					unavailable.Stamp = request.Stamp;
					origin.ApplyReplies.push_back(std::move(unavailable));
					const auto destination = Universe_.Find(core::Name(request.Stamp.DestinationWorld));
					if (!destination.IsValid()) continue;
					const auto host = Universe_.HostOf(destination);
					const auto target =
						std::find_if(participants.begin(), participants.end(), [host](const auto &p) {
							return p.Host == host;
						});
					if (target == participants.end()) continue;
					if (target->Command.Requests.size() >= MAXIMUM_TICK_EXCHANGE_MESSAGES) return cancel();
					target->ReplyTargets.emplace_back(source, replyIndex);
					target->Command.Requests.push_back(std::move(request));
				}
			}
			if (!phase(TickExchangeOperation::Serve)) return cancel();
			for (auto &destination : participants) {
				if (destination.Result.Replies.size() != destination.ReplyTargets.size()) return cancel();
				for (size_t at = 0; at < destination.ReplyTargets.size(); ++at) {
					const auto [source, reply] = destination.ReplyTargets[at];
					participants[source].ApplyReplies[reply] = std::move(destination.Result.Replies[at]);
				}
				destination.Command.Requests.clear();
				destination.ReplyTargets.clear();
			}
			for (auto &participant : participants) {
				participant.Command.Replies = std::move(participant.ApplyReplies);
				participant.ApplyReplies.clear();
			}
			if (!phase(TickExchangeOperation::Apply)) return cancel();
			for (auto &participant : participants)
				participant.Command.Replies.clear();
			if (Barrier.Valid()) {
				if (!phase(TickExchangeOperation::BarrierCollect)) return cancel();
				std::vector<FixedStepBarrierRecord> records;
				for (const auto &participant : participants) {
					if (!validBarrierRecords(participant, participant.Result.BarrierRecords)) return cancel();
					records.insert(
						records.end(),
						participant.Result.BarrierRecords.begin(),
						participant.Result.BarrierRecords.end()
					);
				}
				if (!orderedUnique(records)) return cancel();
				std::vector<FixedStepBarrierRecord> results;
				if (!Barrier.Resolve(records, results) || !orderedUnique(results)) return cancel();
				if (!boundedBarrierRecords(results)) return cancel();
				for (const auto &result : results) {
					const WorldId world = Universe_.Find(core::Name(result.World));
					if (!world.IsValid() || result.Payload.size() > MAXIMUM_TICK_EXCHANGE_BYTES)
						return cancel();
					const auto collected = std::lower_bound(
						records.begin(),
						records.end(),
						result.World,
						[](const auto &record, const auto &name) { return record.World < name; }
					);
					if (collected == records.end() || collected->World != result.World) return cancel();
				}
				for (auto &participant : participants)
					participant.Command.BarrierRecords = results;
				if (!phase(TickExchangeOperation::BarrierResolve)) return cancel();
				for (auto &participant : participants)
					participant.Command.BarrierRecords.clear();
				if (!phase(TickExchangeOperation::BarrierApply)) return cancel();
			}
		}
		if (!phase(TickExchangeOperation::End)) return cancel();
		return true;
	}
}
