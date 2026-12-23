#include "BusRouter.hpp"

#include <engine/core/Clock.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/world/Universe.hpp>
#include <engine/world/WallClock.hpp>

#include <algorithm>
#include <cmath>
#include <tuple>

namespace engine::world {
	// What `ExchangeParticipants` holds for a world that sent something to the
	// fixed-step barrier. Any other in the round is a one.
	static constexpr uint8_t SPOKE = 2;

	namespace {
		auto Key(const TickExchangeStamp &stamp) {
			return std::tie(stamp.SourceWorld, stamp.Channel, stamp.SourceTick, stamp.Sequence);
		}
		template <class Message> bool Bounded(std::span<const Message> messages) {
			if (messages.size() > MAXIMUM_TICK_EXCHANGE_MESSAGES) return false;
			size_t bytes = 0;
			for (const auto &message : messages) {
				core::ByteWriter encoded;
				if (!WriteTickExchange(encoded, message) ||
					encoded.Size() > MAXIMUM_TICK_EXCHANGE_BYTES - bytes)
					return false;
				bytes += encoded.Size();
			}
			return true;
		}
	}

	bool Universe::HasTickExchangeEndpoints() const {
		RequireDriverThread("HasTickExchangeEndpoints");
		for (size_t at = 0; at < Registry.size(); ++at) {
			if (Registry[at] && !IsRemote(WorldId(static_cast<uint32_t>(at))) &&
				HasTickExchanges(Registry[at]->Storage()))
				return true;
		}
		return false;
	}
	bool Universe::TickExchangeFrameOpen() const {
		return ExchangeStage != ExchangePhase::Closed;
	}
	int Universe::BeginTickExchangeFrame(float frameSeconds, std::optional<double> clockSeconds) {
		RequireDriverThread("BeginTickExchangeFrame");
		NoteGlobalMutation();
		if (!RetainedWorlds.empty()) {
			RetentionViolation = true;
			return -1;
		}
		ENGINE_PROFILE("begin tick exchange frame");
		if (Ticking || !std::isfinite(frameSeconds) || frameSeconds < 0) return -1;
		ExchangeStarted = core::Clock::Nanoseconds();
		// One `os.clock()` for the whole frame, as in `Tick`.
		if (!clockSeconds && Settings_.WallClockEpoch >= 0.0)
			clockSeconds = PinnedClockSeconds += static_cast<double>(frameSeconds);
		LastClockSample = clockSeconds ? *clockSeconds : SampleClockSeconds();
		for (const auto &world : Registry)
			if (world != nullptr) world->ClockSample = LastClockSample;
		DrainControls();
		RouteBarrier();
		RefreshLanes(parallel::Jobs::PinnedWorkerCount());
		BudgetCatchUp(frameSeconds);
		ActiveList.clear();
		ActiveLanes.clear();
		OwedList.clear();
		ExchangeRound = 0;
		ExchangeRounds = 0;
		// Passive local worlds remain serveable at their last committed tick.
		// They incur no Input, integration or clock advance merely for answering.
		for (size_t at = 0; at < Registry.size(); ++at) {
			if (!Registry[at] || IsRemote(WorldId(static_cast<uint32_t>(at)))) continue;
			const int owed = Registry[at]->Owed(frameSeconds, CatchUpLimit(at));
			ActiveList.push_back(Registry[at].get());
			ActiveLanes.push_back(LaneByWorld[at]);
			OwedList.push_back(owed);
			ExchangeRounds = std::max(ExchangeRounds, static_cast<unsigned>(owed));
		}
		ExchangeParticipants.assign(ActiveList.size(), 0);
		ExchangeRequests.clear();
		Ticking = true;
		ExchangeStage = ExchangePhase::BetweenRounds;
		return static_cast<int>(ExchangeRounds);
	}
	bool Universe::ExchangeUsesWorkers(ExchangeWork work) const {
		return Settings_.Mode == ExecutionMode::WorldParallel && !parallel::ForceSerialCompute() &&
			   LaneCount && ActiveList.size() > 1 &&
			   LanesPay(ActiveLanes, ExchangeWorkMilliseconds[static_cast<size_t>(work)], 0.0f);
	}
	void Universe::DispatchExchangeWorlds(ExchangeWork work, const std::function<void(size_t)> &body) {
		float &estimated = ExchangeWorkMilliseconds[static_cast<size_t>(work)];
		const bool workers = ExchangeUsesWorkers(work);
		ExchangeWorldMilliseconds.resize(ActiveList.size());
		const auto run = [&](size_t begin, size_t end) {
			for (size_t at = begin; at < end; ++at) {
				ActiveList[at]->Storage().BindToCallingThread();
				const core::FrameGraph::TraceRecording recording(ActiveList[at]->Profile);
				const uint64_t started = core::Clock::Nanoseconds();
				body(at);
				ExchangeWorldMilliseconds[at] =
					static_cast<float>(core::Clock::Nanoseconds() - started) / 1e6f;
			}
		};
		if (workers) {
			parallel::Jobs::ForWorkers(ActiveLanes, run);
			SpliceWorkerTraces("exchange worlds (pinned workers)", ExchangeWorldMilliseconds);
		} else {
			run(0, ActiveList.size());
		}
		estimated = 0;
		for (const float milliseconds : ExchangeWorldMilliseconds)
			estimated += milliseconds;
	}
	bool Universe::BeginTickExchangeRound() {
		RequireDriverThread("BeginTickExchangeRound");
		ENGINE_PROFILE("tick exchange input");
		if (ExchangeStage != ExchangePhase::BetweenRounds) return false;
		ExchangeRequests.clear();
		std::vector<uint8_t> success(ActiveList.size(), 1);
		DispatchExchangeWorlds(ExchangeWork::Input, [&](size_t at) {
			const bool participant =
				static_cast<unsigned>(OwedList[at]) > ExchangeRound && Ticks(ActiveList[at]->State());
			ExchangeParticipants[at] = participant;
			if (participant) success[at] = ActiveList[at]->BeginExchangeRound(ExchangeRound == 0);
		});
		ExchangeStage = ExchangePhase::Input;
		if (std::find(success.begin(), success.end(), 0) != success.end()) {
			CancelTickExchangeFrame();
			return false;
		}
		return true;
	}
	bool Universe::CollectTickExchangeRequests(std::vector<TickExchangeRequest> &out) {
		RequireDriverThread("CollectTickExchangeRequests");
		ENGINE_PROFILE("tick exchange requests");
		if (ExchangeStage != ExchangePhase::Input) return false;
		std::vector<std::vector<TickExchangeRequest>> collected(ActiveList.size());
		std::vector<uint8_t> success(ActiveList.size(), 1);
		DispatchExchangeWorlds(ExchangeWork::Collect, [&](size_t at) {
			if (!ExchangeParticipants[at]) return;
			try {
				success[at] = CollectTickExchanges(
					ActiveList[at]->Storage(), ActiveList[at]->Name().Text(), collected[at]
				);
			} catch (...) {
				success[at] = 0;
			}
		});
		if (std::find(success.begin(), success.end(), 0) != success.end()) return false;
		std::vector<TickExchangeRequest> requests;
		for (auto &batch : collected) {
			if (batch.size() > MAXIMUM_TICK_EXCHANGE_MESSAGES - requests.size()) return false;
			for (auto &request : batch)
				requests.push_back(std::move(request));
		}
		std::sort(requests.begin(), requests.end(), [](const auto &a, const auto &b) {
			return Key(a.Stamp) < Key(b.Stamp);
		});
		if (!Bounded<TickExchangeRequest>(requests)) return false;
		ExchangeRequests = requests;
		out = std::move(requests);
		ExchangeStage = ExchangePhase::Collected;
		return true;
	}
	bool Universe::ServeTickExchangeRequests(
		std::span<const TickExchangeRequest> requests, std::vector<TickExchangeReply> &out
	) {
		RequireDriverThread("ServeTickExchangeRequests");
		ENGINE_PROFILE("tick exchange destinations");
		if (ExchangeStage != ExchangePhase::Collected || !Bounded(requests)) return false;
		std::vector<TickExchangeReply> replies(requests.size());
		for (size_t at = 0; at < requests.size(); ++at)
			replies[at].Stamp = requests[at].Stamp;
		DispatchExchangeWorlds(ExchangeWork::Serve, [&](size_t worldIndex) {
			auto &world = *ActiveList[worldIndex];
			if (world.State() == WorldState::Faulted) return;
			for (size_t at = 0; at < requests.size(); ++at) {
				if (requests[at].Stamp.DestinationWorld != world.Name().Text()) continue;
				try {
					replies[at] = ServeTickExchange(world.Storage(), requests[at]);
				} catch (...) {
					replies[at].Status = TickExchangeStatus::Refused;
				}
			}
		});
		if (!Bounded<TickExchangeReply>(replies)) return false;
		out = std::move(replies);
		return true;
	}
	bool Universe::ApplyTickExchangeReplies(std::span<const TickExchangeReply> replies) {
		RequireDriverThread("ApplyTickExchangeReplies");
		ENGINE_PROFILE("tick exchange sources");
		if (ExchangeStage != ExchangePhase::Collected || replies.size() != ExchangeRequests.size() ||
			!Bounded(replies))
			return false;
		std::vector<TickExchangeReply> ordered(replies.begin(), replies.end());
		std::sort(ordered.begin(), ordered.end(), [](const auto &a, const auto &b) {
			return Key(a.Stamp) < Key(b.Stamp);
		});
		for (size_t at = 0; at < ordered.size(); ++at) {
			if (!(ordered[at].Stamp == ExchangeRequests[at].Stamp) ||
				(ordered[at].Status == TickExchangeStatus::Complete && !ordered[at].DestinationIncarnation))
				return false;
		}
		std::vector<uint8_t> success(ActiveList.size(), 1);
		DispatchExchangeWorlds(ExchangeWork::Apply, [&](size_t at) {
			if (!ExchangeParticipants[at]) return;
			std::vector<TickExchangeReply> selected;
			for (const auto &reply : ordered)
				if (reply.Stamp.SourceWorld == ActiveList[at]->Name().Text()) selected.push_back(reply);
			try {
				success[at] = ApplyTickExchanges(ActiveList[at]->Storage(), selected);
			} catch (...) {
				success[at] = 0;
			}
		});
		if (std::find(success.begin(), success.end(), 0) != success.end()) return false;
		ExchangeStage = ExchangePhase::Applied;
		return true;
	}
	bool Universe::FinishTickExchangeRound() {
		RequireDriverThread("FinishTickExchangeRound");
		ENGINE_PROFILE("tick exchange integration");
		// Existing hosts finish directly. They retain the old whole-tick path;
		// a seam coordinator may stop at the joined fixed-step barrier.
		if (ExchangeStage == ExchangePhase::Applied && !AdvanceTickExchangeRoundToPhysics()) return false;
		if (ExchangeStage == ExchangePhase::Simulated) ExchangeStage = ExchangePhase::BarrierApplied;
		if (ExchangeStage != ExchangePhase::BarrierApplied) return false;
		DispatchExchangeWorlds(ExchangeWork::Commit, [&](size_t at) {
			if (ExchangeParticipants[at]) (void)ActiveList[at]->FinishExchangeRound();
		});
		std::fill(ExchangeParticipants.begin(), ExchangeParticipants.end(), 0);
		ExchangeRequests.clear();
		++ExchangeRound;
		ExchangeStage = ExchangePhase::BetweenRounds;
		return true;
	}

	bool Universe::AdvanceTickExchangeRoundToPhysics() {
		RequireDriverThread("AdvanceTickExchangeRoundToPhysics");
		if (ExchangeStage != ExchangePhase::Applied) return false;
		std::vector<uint8_t> success(ActiveList.size(), 1);
		DispatchExchangeWorlds(ExchangeWork::Simulation, [&](size_t at) {
			if (ExchangeParticipants[at]) success[at] = ActiveList[at]->AdvanceExchangeRoundToPhysics();
		});
		if (std::find(success.begin(), success.end(), 0) != success.end()) {
			CancelTickExchangeFrame();
			return false;
		}
		ExchangeStage = ExchangePhase::Simulated;
		return true;
	}

	bool Universe::CollectFixedStepBarrier(
		FixedStepBarrierCollect collect, std::vector<FixedStepBarrierRecord> &records
	) {
		RequireDriverThread("CollectFixedStepBarrier");
		if (ExchangeStage != ExchangePhase::Simulated || !collect) return false;
		std::vector<std::vector<std::byte>> payloads(ActiveList.size());
		DispatchExchangeWorlds(ExchangeWork::BarrierCollect, [&](size_t at) {
			if (ExchangeParticipants[at])
				collect(ActiveList[at]->Id(), ActiveList[at]->Storage(), payloads[at]);
		});
		records.clear();
		for (size_t at = 0; at < payloads.size(); ++at) {
			if (payloads[at].empty() || !ExchangeParticipants[at]) continue;
			ExchangeParticipants[at] = SPOKE;
			records.push_back({std::string(ActiveList[at]->Name().Text()), std::move(payloads[at])});
		}
		std::sort(records.begin(), records.end(), [](const auto &left, const auto &right) {
			return left.World < right.World;
		});
		ExchangeStage = ExchangePhase::BarrierCollected;
		return true;
	}

	bool Universe::ApplyFixedStepBarrier(
		FixedStepBarrierApply apply, std::span<const FixedStepBarrierRecord> records
	) {
		RequireDriverThread("ApplyFixedStepBarrier");
		if (ExchangeStage != ExchangePhase::BarrierCollected || !apply) return false;
		std::vector<uint8_t> success(ActiveList.size(), 1);
		DispatchExchangeWorlds(ExchangeWork::BarrierApply, [&](size_t at) {
			if (!ExchangeParticipants[at]) return;
			const std::string_view name = ActiveList[at]->Name().Text();
			const auto found =
				std::lower_bound(records.begin(), records.end(), name, [](const auto &record, auto key) {
					return record.World < key;
				});
			const std::span<const std::byte> payload = found != records.end() && found->World == name
														   ? std::span<const std::byte>(found->Payload)
														   : std::span<const std::byte>{};
			success[at] = apply(ActiveList[at]->Id(), ActiveList[at]->Storage(), payload);
		});
		if (std::find(success.begin(), success.end(), 0) != success.end()) {
			CancelTickExchangeFrame();
			return false;
		}
		ExchangeStage = ExchangePhase::BarrierApplied;
		return true;
	}
	void Universe::CompleteExchangeFrame() {
		ENGINE_PROFILE("end tick exchange frame");
		Ticking = false;
		ExchangeStage = ExchangePhase::Closed;
		ExchangeRequests.clear();
		Stats.ActiveWorlds = static_cast<size_t>(
			std::count_if(OwedList.begin(), OwedList.end(), [](int owed) { return owed > 0; })
		);
		Stats.Suspended = Stats.Faulted = Stats.Remote = Stats.SimulationTicks = 0;
		DrainControls();
		for (const auto &world : Registry) {
			if (!world) continue;
			Stats.Suspended += world->State() == WorldState::Suspended;
			Stats.Faulted += world->State() == WorldState::Faulted;
			Stats.Remote += world->State() == WorldState::Remote;
			Stats.SimulationTicks += world->Statistics().Ticks;
		}
		Stats.LastTickMilliseconds =
			static_cast<float>(core::Clock::Nanoseconds() - ExchangeStarted) / 1'000'000;
	}
	bool Universe::EndTickExchangeFrame() {
		RequireDriverThread("EndTickExchangeFrame");
		if (ExchangeStage != ExchangePhase::BetweenRounds || ExchangeRound < ExchangeRounds) return false;
		CompleteExchangeFrame();
		return true;
	}
	void Universe::CancelTickExchangeFrame() {
		RequireDriverThread("CancelTickExchangeFrame");
		if (ExchangeStage == ExchangePhase::Closed) return;
		// A world that gave nobody anything and waits for nobody ends its tick alone,
		// one ahead of the others. One with half an answer cannot go on, unless it asks
		// for all of it again.
		DispatchExchangeWorlds(ExchangeWork::Cancel, [&](size_t at) {
			World &world = *ActiveList[at];
			if (!ExchangeParticipants[at] || world.State() == WorldState::Faulted) return;
			const bool answered =
				ExchangeStage == ExchangePhase::BarrierCollected && ExchangeParticipants[at] == SPOKE;
			if (answered || NeedsTickExchangeAnswer(world.Storage())) {
				ENGINE_ERROR(
					"world '{}' stops, because the exchange it was in was cancelled", world.Name().Text()
				);
				world.CancelExchangeRound();
				return;
			}
			const bool simulated = ExchangeStage == ExchangePhase::Simulated ||
								   ExchangeStage == ExchangePhase::BarrierCollected ||
								   ExchangeStage == ExchangePhase::BarrierApplied;
			if (simulated || world.AdvanceExchangeRoundToPhysics()) (void)world.FinishExchangeRound();
		});
		CompleteExchangeFrame();
	}
}
