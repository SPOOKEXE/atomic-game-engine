#pragma once

// Two shards of a town on hosts that are threads, over links that lose and repeat
// frames, and a driver that replaces whichever dies.
//
// Each host has a universe of its own at the far end of a local link and answers it as
// `mono.server` does. A host dies of a command the test names, before or after it was
// carried out, so every stage of every exchange can be the last one.

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/WorldShard.hpp>
#include <engine/parallel/Channel.hpp>
#include <engine/scene/portals/BodyIdentity.hpp>
#include <engine/scene/streaming/ShardCrossing.hpp>
#include <engine/scene/streaming/ShardGhosts.hpp>
#include <engine/scene/streaming/WorldShard.hpp>
#include <engine/world/Driver.hpp>
#include <engine/world/HostLink.hpp>
#include <engine/world/Recording.hpp>
#include <engine/world/TickExchangeHost.hpp>

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace shard_rig {
	using engine::core::Name;
	using engine::ecs::Entity;
	using engine::ecs::Store;
	using namespace engine;
	using namespace engine::world;

	// What a town's functions use in place of `REQUIRE`. They run on the threads of
	// two hosts at once, and Catch's assertions abort when two threads make one.
	inline void Need(bool held, std::string_view what) {
		if (held) return;
		std::cerr << "shard rig: not held: " << what << '\n';
		std::abort();
	}
	template <class T> void Set(Store &store, Entity row, std::string_view property, const T &value) {
		Need(store.SetProperty(row, Name(property), &value, sizeof(T)), property);
	}

	// One body as one shard ticked it.
	struct Seen {
		scene::BodyKey Key;
		Entity Body;
		bool Whole = false;
	};
	using Census = std::map<std::string, std::vector<Seen>>;

	enum class Stage { Settle, Begin, Round, End };

	// What a host builds and runs, and which command it dies of.
	struct Town {
		std::function<void(Store &)> Build;
		// @param census Called at the end of each tick of a shard.
		std::function<void(ecs::Scheduler &, std::function<void(Store &)> census)> Systems;
		// Whether a body came with all it carries.
		std::function<bool(const Store &, Entity, const scene::BodyIdentity &)> IsWhole;
		uint64_t Authored = 0;
		size_t Bodies = 0;
		// The bodies in the stored cells of a world. None when it stores no cell.
		std::function<std::vector<Entity>(const Store &)> Stored{};
	};
	using Fatal = std::function<bool(const TickExchangeCommand &)>;

	struct Shared {
		std::mutex Lock;
		std::map<uint64_t, Census> Frames;
		// Whether each host records what it is told, and the recordings of those that
		// ended, by the world they had.
		bool Records = false;
		std::map<std::string, std::vector<std::byte>> Recordings;
		Town What;
	};

	// A host on a thread of its own.
	struct Host {
		// arch-waiver ecs-copy: the rig outlives every host.
		Shared &Seen_;
		std::atomic<bool> Stop = false;
		std::atomic<bool> Gone = false;
		std::mutex FateLock;
		Fatal Fate;
		// Whether it dies after the command was carried out and before it was answered.
		std::atomic<bool> DieAfter = false;
		// Lose or repeat one command in so many. Zero never does.
		std::atomic<uint32_t> LoseEvery = 0;
		std::atomic<uint32_t> RepeatEvery = 0;
		std::thread Thread;

		Host(Shared &shared, std::unique_ptr<parallel::Channel> channel, std::string name) : Seen_(shared) {
			Thread = std::thread([this, name, far = std::move(channel)]() mutable {
				Run(HostLink(std::move(far), Name(name)));
				Gone = true;
			});
		}
		~Host() {
			Stop = true;
			Thread.join();
		}

		static Stage StageOf(TickExchangeOperation operation) {
			switch (operation) {
			case TickExchangeOperation::Settle:
				return Stage::Settle;
			case TickExchangeOperation::Begin:
				return Stage::Begin;
			case TickExchangeOperation::End:
				return Stage::End;
			default:
				return Stage::Round;
			}
		}

		// Tells it what to die of.
		void Doom(Fatal fate, bool after) {
			const std::lock_guard lock(FateLock);
			Fate = std::move(fate);
			DieAfter = after;
		}
		void DoomAt(Stage stage, bool after = false) {
			Doom(
				[stage](const TickExchangeCommand &command) { return StageOf(command.Operation) == stage; },
				after
			);
		}
		bool Dies(const TickExchangeCommand &command) {
			const std::lock_guard lock(FateLock);
			return Fate && Fate(command);
		}

		void Run(HostLink link) {
			Universe worlds;
			Recorder recorder;
			float frameSeconds = 0.0f;
			const auto finish = [&] {
				if (!recorder.Recording_()) return;
				recorder.End(worlds);
				core::ByteWriter writer;
				if (!recorder.Write(writer)) std::abort();
				const std::lock_guard lock(Seen_.Lock);
				Seen_.Recordings[std::string(worlds.NameOf(worlds.Worlds().front()).Text())] =
					writer.TakeBytes();
			};
			TickExchangeHost exchange(worlds);
			uint64_t frameNow = 0;
			Census census;
			exchange.SetShardOpener(
				[&](WorldId world, const CellTable &table, uint32_t shard, uint32_t block) {
					std::optional<uint64_t> authored;
					(void)worlds.Enter(world, [&](Store &store) {
						std::string error;
						authored = game::OpenWorldShard(store, table, shard, block, error);
					});
					return authored;
				}
			);
			exchange.SetShardTransfers(scene::ShardTransfers());
			const auto prepare = [&](WorldId world, bool build) {
				(void)worlds.Enter(world, [&](Store &store, ecs::Scheduler &systems) {
					if (build) Seen_.What.Build(store);
					Seen_.What.Systems(systems, [&census, this](Store &live) {
						std::vector<Seen> &seen = census[std::string(live.Name())];
						seen.clear();
						live.Each<const scene::BodyIdentity>([&](Entity body,
																 const scene::BodyIdentity &identity) {
							if (scene::IsGhost(live, body)) return;
							seen.push_back({identity.Key, body, Seen_.What.IsWhole(live, body, identity)});
						});
						if (!Seen_.What.Stored) return;
						// Their keys are in the bytes, so they are told apart by handle.
						for (const Entity body : Seen_.What.Stored(live))
							seen.push_back({{Seen_.What.Authored, body.Id << 20}, body, true});
					});
				});
			};
			CheckpointAssembly arriving;
			std::map<Name, uint64_t> savedAt;
			std::vector<HostFrame> frames;
			uint32_t commands = 0;
			while (!Stop && link.Connected()) {
				link.Wait(std::chrono::milliseconds(1));
				frames.clear();
				link.Receive(frames);
				for (HostFrame &frame : frames) {
					if (frame.Signal == HostSignal::Checkpoint) {
						(void)arriving.Add(std::move(frame.Piece));
						continue;
					}
					if (frame.Signal == HostSignal::Grant) {
						WorldId id;
						if (frame.Tick == 0) {
							WorldSettings settings;
							settings.Name = frame.World;
							settings.TickRate = 60.0;
							id = worlds.Create(settings);
						} else {
							const Checkpoint saved = arriving.Take();
							core::ByteReader reader(saved.State);
							id = worlds.LoadWorld(reader, frame.World);
						}
						if (id.IsValid()) prepare(id, frame.Tick == 0);
						if (id.IsValid() && Seen_.Records && !recorder.Begin(worlds)) std::abort();
						link.AnswerGrant(frame.World, id.IsValid(), frame.Tick, 4000);
						continue;
					}
					if (frame.Signal != HostSignal::TickExchangeCommand) continue;
					const TickExchangeCommand &command = frame.ExchangeCommand;
					const bool dies = Dies(command);
					if (dies && !DieAfter) return;
					commands++;
					const bool loses = LoseEvery != 0 && commands % LoseEvery == 0;
					// Half of what is lost is the question, and half the answer.
					if (loses && commands / LoseEvery % 2 == 0) continue;
					if (command.Operation == TickExchangeOperation::Begin) census.clear();
					frameNow = command.Frame;
					HostFrame answer;
					answer.Signal = HostSignal::TickExchangeResult;
					answer.ExchangeResult = exchange.Handle(command);
					const bool repeats = RepeatEvery != 0 && commands % RepeatEvery == 0;
					recorder.NoteCommand(command, answer.ExchangeResult.Success);
					if (command.Operation == TickExchangeOperation::Begin)
						frameSeconds = command.FrameSeconds;
					if (command.Operation == TickExchangeOperation::End && answer.ExchangeResult.Success)
						recorder.Capture(worlds, frameSeconds);
					if (repeats) {
						const TickExchangeResult again = exchange.Handle(command);
						if (again.Success != answer.ExchangeResult.Success) std::abort();
					}
					if (command.Operation == TickExchangeOperation::End && answer.ExchangeResult.Success) {
						const std::lock_guard lock(Seen_.Lock);
						Census &all = Seen_.Frames[frameNow];
						for (auto &[world, seen] : census)
							all[world] = seen;
					}
					if (dies) return;
					if (loses) continue;
					link.Send(answer);
					if (repeats) link.Send(answer);
					if (command.Operation != TickExchangeOperation::End) continue;
					for (const WorldId id : worlds.Worlds()) {
						const uint64_t tick = worlds.StatisticsOf(id).Ticks;
						uint64_t &last = savedAt[worlds.NameOf(id)];
						if (tick < last + 10) continue;
						last = tick;
						core::ByteWriter writer;
						if (!worlds.SaveWorld(id, writer)) std::abort();
						Checkpoint whole{worlds.NameOf(id), tick, writer.TakeBytes()};
						(void)worlds.Enter(id, [&](Store &store) {
							whole.Applied = store.Resource<scene::WorldShard>()->Applied;
						});
						for (uint64_t at = 0; at < whole.State.size(); at += CHECKPOINT_PIECE_BYTES)
							link.SendCheckpoint(CutCheckpoint(whole, at));
					}
				}
				link.Heartbeat(commands);
			}
			finish();
		}
	};

	struct Rig {
		Shared Counted;
		std::map<std::string, std::unique_ptr<Host>> Hosts;
		double Now = 1.0;
		int Joined = 0;
		uint32_t LoseEvery = 0, RepeatEvery = 0;
		// Ticks in which every shard ran, and what was wrong in any.
		int Whole = 0;
		int Ticks = 0;
		int Failed = 0;
		std::string Wrong;
		// Every live handle of the tick before.
		std::set<uint64_t> Before;
		Driver Machine{Settings()};

		static DriverSettings Settings() {
			DriverSettings settings;
			settings.Placement.OnJoin = true;
			settings.Placement.GatherHosts = 2;
			settings.Placement.LossLimit = 1'000;
			settings.Hosts.HeartbeatSeconds = 10'000.0;
			settings.Hosts.GrantSeconds = 10'000.0;
			settings.CoordinateHostTicks = true;
			settings.TickExchangeSeconds = 2.0;
			return settings;
		}

		explicit Rig(Town what) {
			Counted.What = std::move(what);
			REQUIRE(Machine.Distribute(*CellTable::Create(Name("Town"), *ParseCellSplit("x:0")), {}));
			Machine.SetShardTransfers(scene::ShardTransfers());
			WorldSettings town, other;
			town.Name = Name("Town");
			other.Name = Name("Town~1");
			town.TickRate = other.TickRate = 60.0;
			REQUIRE(Machine.Start({town, other}) == 0);
		}

		void Join() {
			const std::string name = "host" + std::to_string(++Joined);
			auto [near, far] = parallel::MakeLocalChannel();
			REQUIRE(Machine.Hosts().Join(HostJoin{Name(name), 1, "10.0.0.1"}, std::move(near), Now));
			auto host = std::make_unique<Host>(Counted, std::move(far), name);
			host->LoseEvery = LoseEvery;
			host->RepeatEvery = RepeatEvery;
			Hosts[name] = std::move(host);
		}

		// The host that runs a shard, or null.
		Host *RunsOn(uint32_t shard) {
			const auto place = Machine.Shards().at(shard);
			const auto host = Hosts.find(std::string(place.Host.Text()));
			return host == Hosts.end() || host->second->Gone ? nullptr : host->second.get();
		}

		void Check(const Census &census, bool authored) {
			std::set<std::pair<uint64_t, uint64_t>> keys;
			std::set<uint64_t> handles;
			size_t found = 0;
			for (const auto &[world, bodies] : census) {
				for (const Seen &seen : bodies) {
					if (!keys.insert({seen.Key.High, seen.Key.Low}).second)
						Wrong = "a body is live twice: " + std::to_string(seen.Key.Low);
					if (!handles.insert(seen.Body.Id).second) Wrong = "a handle is live twice";
					if (!seen.Whole) Wrong = "a body came without what it carries";
					found += seen.Key.High == Counted.What.Authored ? 1 : 0;
				}
			}
			if (authored && found != Counted.What.Bodies) {
				Wrong =
					std::to_string(found) + " of " + std::to_string(Counted.What.Bodies) + " bodies are live";
				for (const auto &[world, bodies] : census)
					Wrong += ", " + std::to_string(bodies.size()) + " in " + world;
				for (const uint64_t handle : Before)
					if (!handles.contains(handle)) Wrong += ", without " + std::to_string(handle);
				for (const uint64_t handle : handles)
					if (!Before.contains(handle)) Wrong += ", with " + std::to_string(handle);
				Wrong += " at driver tick " + std::to_string(Ticks);
			}
			Before = std::move(handles);
		}

		// Ticks until every shard ran in `count` ticks, joining hosts as they go.
		void Tick(int count, bool authored = true) {
			const int goal = Whole + count;
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
			while (Whole < goal && Wrong.empty()) {
				if (std::chrono::steady_clock::now() > deadline) {
					Wrong = "the shards do not tick: " + std::to_string(Ticks) + " driver ticks, " +
							std::to_string(Failed) + " failed, " + std::to_string(Whole) + " whole";
					break;
				}
				size_t alive = 0;
				for (const auto &[name, host] : Hosts)
					alive += host->Gone ? 0 : 1;
				for (; alive < 3; alive++)
					Join();
				// The settled time of a checkpoint passes in thirty ticks.
				Now += 2.0;
				Machine.Tick(1.0f / 60.0f, Now);
				Ticks++;
				Failed += Machine.Statistics().TickExchangeFailed ? 1 : 0;
				std::map<uint64_t, Census> frames;
				{
					const std::lock_guard lock(Counted.Lock);
					frames.swap(Counted.Frames);
				}
				if (Machine.Statistics().TickExchangeFailed || frames.empty()) continue;
				const Census &census = frames.rbegin()->second;
				Check(census, authored && census.size() == 2);
				if (census.size() == 2) Whole++;
			}
		}

		uint64_t Crossings() const {
			return Machine.TransfersOf(Name("Town"))->Sequence();
		}
	};
}
