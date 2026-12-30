#include <engine/core/Bytes.hpp>
#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/SparseSet.hpp>
#include <engine/world/Driver.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <tuple>
#include <utility>

namespace engine::world {
	namespace {
		// For a name as a host wrote it. A `core::Name` is kept for ever, so none is made of
		// text that names no world.
		WorldId FindNamed(const Universe &universe, std::string_view name) {
			return core::Name::Exists(name) ? universe.Find(core::Name(name)) : WorldId{};
		}
	}

	bool Driver::Distribute(
		const CellTable &table, ShardOpener opener, std::optional<std::vector<LoadedInstance>> loaded
	) {
		if (!Settings_.CoordinateHostTicks || table.Revision() == 0 || TableOf(table.World()) != nullptr)
			return false;
		DistributedWorld &world = Distributed.emplace_back();
		world.Table = table;
		if (loaded) world.Log.SetLoaded(std::move(*loaded));
		for (uint32_t shard = 0; shard < table.ShardCount(); shard++)
			world.Shards.emplace_back().World = table.NameOf(shard);
		// A shard may be opened ahead of its first grant to find out whether it can be,
		// so the first blocks are those runs' and no grant has one.
		for (uint32_t shard = 0; shard < table.ShardCount(); shard++)
			world.Log.GrantBlock(++world.Blocks, shard);
		LocalExchange.SetShardOpener(std::move(opener));
		return true;
	}

	const CellTable *Driver::TableOf(core::Name world) const {
		for (const DistributedWorld &distributed : Distributed)
			if (distributed.Table.ShardOf(world)) return &distributed.Table;
		return nullptr;
	}

	void Driver::SetShardTransfers(ShardTransferCallbacks callbacks) {
		Transfers = callbacks;
		LocalExchange.SetShardTransfers(std::move(callbacks));
	}

	const ShardTransferLog *Driver::TransfersOf(core::Name world) const {
		for (const DistributedWorld &distributed : Distributed)
			if (distributed.Table.ShardOf(world)) return &distributed.Log;
		return nullptr;
	}

	const CellMover *Driver::MovesOf(core::Name world) const {
		for (const DistributedWorld &distributed : Distributed)
			if (distributed.Table.ShardOf(world)) return &distributed.Mover;
		return nullptr;
	}

	std::optional<uint64_t>
	Driver::MoveCell(core::Name world, const CellUnit &unit, uint32_t shard, std::string &reason, bool busy) {
		for (DistributedWorld &distributed : Distributed) {
			if (!distributed.Table.ShardOf(world)) continue;
			if (Transfers.MovesCells())
				return distributed.Mover.Ask(distributed.Table, unit, shard, reason, busy);
			reason = "this server moves no cells";
			return std::nullopt;
		}
		reason = "the world is not split";
		return std::nullopt;
	}

	std::span<const ShardLoad> Driver::LoadsOf(core::Name world) const {
		for (const DistributedWorld &distributed : Distributed)
			if (distributed.Table.ShardOf(world)) return distributed.Loads;
		return {};
	}

	void Driver::BalanceShards() {
		for (DistributedWorld &world : Distributed) {
			NoteLoads(world.Balance, Settings_.Balance, world.Loads, ExchangeFrame);
			// One at a time, and nothing is measured while a cell is on its way.
			if (!world.Mover.Idle()) continue;
			const auto move =
				DecideCellMove(world.Table, Settings_.Balance, world.Balance, world.Loads, ExchangeFrame);
			if (!move) continue;
			NoteMove(world.Balance, *move, ExchangeFrame);
			std::string reason;
			if (!world.Mover.Ask(world.Table, move->Unit, move->To, reason, true)) continue;
			ENGINE_INFO(
				"shard '{}' costs {:.1f} ms a tick, so cell {},{},{} goes to '{}'",
				world.Table.NameOf(move->From).Text(),
				world.Loads[move->From].Milliseconds,
				move->Unit.X,
				move->Unit.Y,
				move->Unit.Z,
				world.Table.NameOf(move->To).Text()
			);
		}
	}

	void Driver::DecideCells() {
		for (DistributedWorld &world : Distributed) {
			auto ready = world.Mover.TakeReady();
			if (!ready) continue;
			auto handles = Transfers.ListCell(ready->Bytes);
			CellTable next = world.Table;
			std::string reason;
			if (!handles)
				reason = "its bytes name nothing";
			else if (next.Move(ready->Asked.Unit, ready->Epoch, ready->Asked.To) != CellMove::Moved)
				reason = "the table cannot give it away";
			else if (world.Log.AdmitCell(
						 ready->From,
						 ready->Asked.To,
						 ready->Asked.Unit,
						 ready->Asked.Number,
						 next.Revision(),
						 std::move(*handles),
						 std::move(ready->Bytes)
					 ) != ShardVerdict::Accepted)
				reason = "it holds what is not its shard's own";
			else
				world.Table = std::move(next);
			world.Mover.Decided(*ready, reason.empty(), reason);
		}
	}

	std::vector<Driver::ShardPlace> Driver::Shards() const {
		std::vector<ShardPlace> places;
		for (const DistributedWorld &world : Distributed)
			for (const GrantedShard &shard : world.Shards)
				places.push_back({shard.World, shard.Host, shard.Run});
		return places;
	}

	bool Driver::StampShards(const HostStatus *host, TickExchangeCommand &command) {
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
					if (world.Blocks + 1 >= ecs::SparseSet::BLOCKS) {
						ENGINE_ERROR_EVERY(
							30.0,
							"shard '{}' was lost, and its world has used up every block of handles. Restart "
							"the server.",
							shard.World.Text()
						);
						return false;
					}
					shard = {
						.World = shard.World,
						.Host = name,
						.ProcessIndex = process,
						.Restarts = restarts,
						.Run = ++ShardRuns,
						.Repair = {}
					};
					shard.Block = ++world.Blocks;
					world.Log.GrantBlock(shard.Block, *world.Table.ShardOf(shard.World));
				}
				needsTable = needsTable || shard.Told != world.Table.Revision();
				stamped = true;
				command.Shards.push_back(
					{std::string(shard.World.Text()), shard.Run, world.Table.Revision(), shard.Block}
				);
			}
			if (!stamped || !needsTable) continue;
			core::ByteWriter writer;
			world.Table.Write(writer);
			command.Tables.push_back(writer.TakeBytes());
		}
		return true;
	}

	bool Driver::FillSettle(TickExchangeCommand &command) {
		// Leaves room for the stamps. The largest set is smaller than this.
		constexpr size_t SETTLE_BYTES = 640 * 1024;
		bool any = false;
		command.Transfers.clear();
		command.Moves.clear();
		for (const ShardStamp &stamp : command.Shards) {
			for (DistributedWorld &world : Distributed) {
				const auto number = world.Table.ShardNamed(stamp.World);
				if (!number) continue;
				const GrantedShard &shard = world.Shards[*number];
				if (!shard.Asked) {
					any = true;
				} else if (!shard.Repair.empty()) {
					// Alone, so it is within the limit with any other shard's.
					any = true;
					if (command.Transfers.empty()) command.Transfers.push_back(shard.Repair.front());
				} else if (world.Log.LastFor(*number) > shard.Applied) {
					any = true;
					const auto cell = world.Log.CellDue(*number, shard.Applied);
					if (cell && (shard.StagedMove != cell->Move || !shard.StagedWhole)) {
						// A piece in each round, and a table alone, so it fits beside the rest.
						if (!command.Tables.empty() || !command.Moves.empty()) continue;
						const uint64_t from = shard.StagedMove == cell->Move ? shard.StagedBytes : 0;
						const auto piece = cell->Bytes.subspan(
							from, std::min<size_t>(cell->Bytes.size() - from, cell_move_limits::PIECE_BYTES)
						);
						CellMoveCommand &stage = command.Moves.emplace_back();
						stage.World = stamp.World;
						stage.Move = cell->Move;
						stage.Operation = CellMoveOperation::Stage;
						stage.Unit = cell->Unit;
						stage.Bytes = cell->Bytes.size();
						stage.Offset = from;
						stage.Piece.assign(piece.begin(), piece.end());
						continue;
					}
					(void)world.Log.Collect(
						*number,
						stamp.World,
						shard.Applied,
						SETTLE_BYTES,
						command.Transfers,
						shard.StagedWhole ? shard.StagedMove : 0
					);
				}
				if (command.Tables.empty()) {
					const size_t before = command.Moves.size();
					world.Mover.Commands(world.Table, *number, command.Moves);
					any = any || command.Moves.size() != before;
				}
			}
		}
		return any;
	}

	void Driver::TakeOffers(std::vector<ShardOffer> &offers, const std::function<bool(core::Name)> &ticks) {
		if (offers.empty()) return;
		ENGINE_PROFILE("driver shard transfers");
		ENGINE_DELTA("world.shards.offers.take");
		std::sort(offers.begin(), offers.end(), [](const ShardOffer &left, const ShardOffer &right) {
			return std::tie(left.World, left.Handles) < std::tie(right.World, right.Handles);
		});
		for (ShardOffer &offer : offers) {
			for (DistributedWorld &world : Distributed) {
				const auto from = world.Table.ShardNamed(offer.World);
				if (!from) continue;
				if (offer.To >= world.Table.ShardCount() || !Transfers.Valid() || !Transfers.Check(offer)) {
					Stats.ShardOffersRefused++;
					ENGINE_WARN_EVERY(5.0, "shard '{}' offered a set that nobody can take", offer.World);
					continue;
				}
				if (!ticks(world.Table.NameOf(offer.To))) {
					Stats.ShardOffersWaiting++;
					continue;
				}
				switch (world.Log.Admit(*from, std::move(offer))) {
				case ShardVerdict::Accepted:
					Stats.ShardTransfers++;
					break;
				case ShardVerdict::Refused:
					Stats.ShardOffersRefused++;
					ENGINE_WARN_EVERY(
						5.0, "shard '{}' offered a set that is not its own", world.Table.NameOf(*from).Text()
					);
					break;
				case ShardVerdict::Full:
					Stats.ShardOffersWaiting++;
					ENGINE_WARN_EVERY(
						30.0,
						"the transfer log of '{}' is full, so nothing crosses until its shards have newer "
						"checkpoints",
						world.Table.World().Text()
					);
					break;
				}
				break;
			}
		}
	}

	void Driver::PruneTransfers() {
		std::vector<uint64_t> kept;
		for (DistributedWorld &world : Distributed) {
			if (world.Log.Entries() == 0) continue;
			kept.clear();
			for (const GrantedShard &shard : world.Shards) {
				// A shard in this process is lost only with the driver.
				kept.push_back(
					shard.Host.IsValid() ? std::min(shard.Applied, Supervisor_.CheckpointApplied(shard.World))
										 : shard.Applied
				);
			}
			world.Log.Prune(kept);
		}
	}

	bool Driver::SettleShards(const TickExchangeCommand &command, const TickExchangeResult &result) {
		if (result.Shards.size() != command.Shards.size() || result.Moves.size() != command.Moves.size())
			return false;
		for (size_t at = 0; at < command.Moves.size(); at++) {
			const CellMoveCommand &asked = command.Moves[at];
			CellMoveAnswer answer = result.Moves[at];
			if (answer.World != asked.World || answer.Move != asked.Move ||
				answer.Operation != asked.Operation)
				return false;
			for (DistributedWorld &world : Distributed) {
				const auto number = world.Table.ShardNamed(asked.World);
				if (!number) continue;
				if (asked.Operation == CellMoveOperation::Stage) {
					GrantedShard &shard = world.Shards[*number];
					shard.StagedMove = asked.Move;
					shard.StagedBytes = std::min(answer.Bytes, asked.Bytes);
					shard.StagedWhole = answer.State == CellMoveState::Done && answer.Bytes == asked.Bytes;
					const auto due = world.Log.CellDue(*number, shard.Applied);
					// It was read by such a shard before it was decided. One that does not
					// get further would be asked for ever, and nobody would tick.
					if (due && due->Move == asked.Move &&
						(answer.State != CellMoveState::Done ||
						 shard.StagedBytes < asked.Offset + asked.Piece.size())) {
						ENGINE_ERROR(
							"shard '{}' cannot take a cell it was given: {}",
							asked.World,
							answer.Reason.empty() ? "it has less of it than it was sent" : answer.Reason
						);
						return false;
					}
				}
				world.Mover.Hear(*number, std::move(answer));
				break;
			}
		}
		for (size_t at = 0; at < command.Shards.size(); at++) {
			const ShardStamp &stamp = command.Shards[at];
			const ShardAnswer &answer = result.Shards[at];
			if (answer.World != stamp.World || answer.Run != stamp.Run) return false;
			for (DistributedWorld &world : Distributed) {
				const auto number = world.Table.ShardNamed(stamp.World);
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
				if (answer.Applied > world.Log.LastFor(*number)) {
					ENGINE_ERROR("shard '{}' has taken in more than ever came to it", stamp.World);
					return false;
				}
				GrantedShard &shard = world.Shards[*number];
				shard.Told = stamp.Revision;
				shard.Applied = answer.Applied;
				if (!std::exchange(shard.Asked, true) && world.Log.Forgotten(*number, answer.Applied)) {
					ENGINE_WARN(
						"shard '{}' starts from less than the transfer log covers, so what had come to it "
						"is lost",
						stamp.World
					);
					shard.Repair = world.Log.Rebuild(*number, stamp.World);
				}
				for (const ShardTransfer &transfer : command.Transfers) {
					if (transfer.World != stamp.World) continue;
					if (transfer.Sequence > answer.Applied) return false;
					if (!shard.Repair.empty() && shard.Repair.front() == transfer)
						shard.Repair.erase(shard.Repair.begin());
				}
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
		ENGINE_DELTA("world.hosts.exchange");
		std::vector<Participant> participants(1);
		if (!StampShards(nullptr, participants[0].Command)) return false;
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
			if (!StampShards(&host, participants.back().Command)) return false;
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
				const WorldId world = FindNamed(Universe_, record.World);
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
			// next driver tick. Closing the link makes the host cancel on disconnect. The
			// wait is long enough for a host whose machine is busy, which is not dead.
			(void)awaitReplies(
				std::chrono::steady_clock::now() +
					std::chrono::duration<double>(std::max(Settings_.TickExchangeSeconds * 0.5, 0.1)),
				false
			);
			for (size_t at = 1; at < participants.size(); ++at)
				if (participants[at].Waiting) Supervisor_.CloseLink(participants[at].Host);
			ENGINE_WARN("driver cancelled host exchange frame {} round {}", frame, round);
			return false;
		};
		// Closes the hosts that do not agree on what they run. They are started again,
		// because asking once more would fail every tick for everybody.
		const auto closeRefusing = [&] {
			for (size_t at = 1; at < participants.size(); ++at) {
				const auto &participant = participants[at];
				if (participant.Command.Shards.empty() || participant.Result.Frame != frame ||
					participant.Result.Success)
					continue;
				ENGINE_ERROR("host '{}' refused its shards and is closed.", participant.Host.Text());
				Supervisor_.CloseLink(participant.Host);
			}
		};
		const auto settleAll = [&] {
			bool settled = true;
			for (auto &participant : participants) {
				if (!SettleShards(participant.Command, participant.Result)) {
					settled = false;
					if (participant.Host.IsValid()) Supervisor_.CloseLink(participant.Host);
				}
				participant.Command.Tables.clear();
				participant.Command.Transfers.clear();
				participant.Command.Moves.clear();
			}
			return settled;
		};
		for (DistributedWorld &world : Distributed) {
			std::vector<uint64_t> runs(world.Shards.size(), 0);
			for (const auto &participant : participants)
				for (const ShardStamp &stamp : participant.Command.Shards)
					if (const auto number = world.Table.ShardNamed(stamp.World)) runs[*number] = stamp.Run;
			// What was loaded is measured by those that run. With none of them left, the
			// next to answer is the measure.
			bool measured = false;
			for (size_t number = 0; number < runs.size(); number++)
				measured = measured || (runs[number] != 0 && world.Shards[number].Asked);
			if (!measured) world.Authored.reset();
			world.Mover.Tick(world.Table, runs, !world.Log.HoldsCell());
		}
		// What came and went is told before anybody simulates, so no tick has a set in
		// two shards or in none.
		for (;;) {
			bool any = false;
			for (auto &participant : participants)
				any = FillSettle(participant.Command) || any;
			if (!any) break;
			if (round >= MAXIMUM_HOST_EXCHANGE_ROUNDS) return cancel();
			if (!phase(TickExchangeOperation::Settle)) {
				closeRefusing();
				return cancel();
			}
			if (!settleAll()) return cancel();
			++round;
		}
		round = 0;
		if (!phase(TickExchangeOperation::Begin)) {
			closeRefusing();
			return cancel();
		}
		if (!settleAll()) return cancel();
		for (auto &participant : participants)
			participant.Command.Shards.clear();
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
					const auto destination = FindNamed(Universe_, request.Stamp.DestinationWorld);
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
		const bool measure = !Distributed.empty() && Settings_.Balance.BudgetMilliseconds > 0.0f &&
							 frame % cell_balance_limits::REPORT_TICKS == 0;
		for (auto &participant : participants)
			participant.Command.Measure = measure;
		if (!phase(TickExchangeOperation::End)) return cancel();
		if (Distributed.empty()) return true;
		if (measure) {
			for (DistributedWorld &world : Distributed)
				world.Loads.assign(world.Table.ShardCount(), {});
			for (auto &participant : participants)
				for (ShardLoad &load : participant.Result.Loads) {
					for (DistributedWorld &world : Distributed) {
						const auto number = world.Table.ShardNamed(load.World);
						if (!number) continue;
						const WorldId id = Universe_.Find(world.Table.NameOf(*number));
						if (id.IsValid() && Universe_.HostOf(id) == participant.Host)
							world.Loads[*number] = std::move(load);
						break;
					}
				}
			BalanceShards();
		}
		std::vector<ShardOffer> offers;
		for (auto &participant : participants) {
			for (ShardOffer &offer : participant.Result.Offers) {
				const WorldId world = FindNamed(Universe_, offer.World);
				if (world.IsValid() && Universe_.HostOf(world) == participant.Host)
					offers.push_back(std::move(offer));
				else
					Stats.ShardOffersRefused++;
			}
		}
		TakeOffers(offers, [&](core::Name shard) {
			const WorldId world = Universe_.Find(shard);
			return world.IsValid() &&
				   std::any_of(participants.begin(), participants.end(), [&](const Participant &participant) {
					   return participant.Host == Universe_.HostOf(world);
				   });
		});
		DecideCells();
		PruneTransfers();
		return true;
	}
}
