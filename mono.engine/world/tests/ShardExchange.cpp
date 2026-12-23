// Shards of one world on hosts, and what a host that was replaced can still do.
//
// Each host is a thread at the far end of a local channel with a universe of its
// own. `mono.server` proves the same with real processes.

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Channel.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Driver.hpp>
#include <engine/world/HostLink.hpp>
#include <engine/world/TickExchangeHost.hpp>

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

TEST_SUITE_ID("engine.world.shardexchange")
TEST_DEPENDS("engine.world.celltable")
TEST_DEPENDS("engine.world.tickexchangehost")

using engine::core::ByteWriter;
using engine::core::Name;
using namespace engine::world;

namespace {
	WorldSettings Named(const char *name) {
		WorldSettings settings;
		settings.Name = Name(name);
		settings.TickRate = 60.0;
		return settings;
	}

	CellTable TownTable() {
		return *CellTable::Create(Name("Town"), *ParseCellSplit("x:0"));
	}

	std::vector<std::byte> Encoded(const CellTable &table) {
		ByteWriter writer;
		table.Write(writer);
		return writer.TakeBytes();
	}

	// Shards that hold nothing but how much of the log they have taken in, and cells of
	// three pieces.
	ShardTransferCallbacks Moving(std::map<const engine::ecs::Store *, uint64_t> &applied) {
		using engine::ecs::Store;
		ShardTransferCallbacks calls;
		calls.Offer = [](Store &, size_t, std::vector<ShardOffer> &) {};
		calls.Release = [](Store &) {};
		calls.Take = [&applied](Store &store, const ShardTransfer &transfer) {
			applied[&store] = transfer.Sequence;
			return true;
		};
		calls.Applied = [&applied](const Store &store) {
			const auto known = applied.find(&store);
			return known == applied.end() ? uint64_t{0} : known->second;
		};
		calls.Check = [](const ShardOffer &) { return true; };
		calls.SealCell = [](Store &, const CellMoveCommand &, std::vector<std::byte> &bytes, std::string &) {
			bytes.assign(2 * cell_move_limits::PIECE_BYTES + 1, std::byte{3});
			return CellMoveState::Done;
		};
		calls.ReleaseCell = [](Store &) {};
		calls.CheckCell = [](std::span<const std::byte>) { return true; };
		calls.ListCell = [](std::span<const std::byte>) {
			return std::optional<std::vector<uint64_t>>(std::vector<uint64_t>{});
		};
		return calls;
	}

	// A host on a thread of its own, as `mono.server` answers its link.
	struct Host {
		std::atomic<bool> Stop = false;
		std::atomic<bool> Paused = false;
		std::atomic<bool> Gone = false;
		std::atomic<uint64_t> Ticks = 0;
		std::atomic<int> Opened = 0;
		std::atomic<uint64_t> Digest = 77;
		// Says it has none of the bytes of a cell it is given, and that it has taken in
		// more of the log than there is.
		std::atomic<bool> Stalls = false;
		std::atomic<uint64_t> Ahead = 0;
		std::map<const engine::ecs::Store *, uint64_t> Applied;
		std::thread Thread;

		Host(std::unique_ptr<engine::parallel::Channel> channel, const char *name) {
			Thread = std::thread([this, name, far = std::move(channel)]() mutable {
				HostLink link(std::move(far), Name(name));
				Universe worlds;
				TickExchangeHost exchange(worlds);
				exchange.SetShardOpener(
					[&](WorldId, const CellTable &, uint32_t, uint32_t) -> std::optional<uint64_t> {
						Opened++;
						return Digest.load();
					}
				);
				exchange.SetShardTransfers(Moving(Applied));
				std::vector<HostFrame> frames;
				while (!Stop) {
					std::this_thread::sleep_for(std::chrono::milliseconds(1));
					if (Paused) continue;
					if (!link.Connected()) {
						Gone = true;
						return;
					}
					frames.clear();
					link.Receive(frames);
					for (const HostFrame &frame : frames) {
						if (frame.Signal == HostSignal::Grant) {
							worlds.Create(Named(std::string(frame.World.Text()).c_str()));
							link.AnswerGrant(frame.World, true, 0, 4000);
						} else if (frame.Signal == HostSignal::TickExchangeCommand) {
							HostFrame answer;
							answer.Signal = HostSignal::TickExchangeResult;
							answer.ExchangeResult = exchange.Handle(frame.ExchangeCommand);
							if (Stalls)
								for (CellMoveAnswer &move : answer.ExchangeResult.Moves)
									if (move.Operation == CellMoveOperation::Stage) move.Bytes = 0;
							for (ShardAnswer &shard : answer.ExchangeResult.Shards)
								shard.Applied += Ahead;
							if (frame.ExchangeCommand.Operation == TickExchangeOperation::End &&
								answer.ExchangeResult.Success)
								Ticks++;
							link.Send(answer);
						}
					}
					link.Heartbeat(Ticks);
				}
			});
		}
		~Host() {
			Stop = true;
			Thread.join();
		}
	};

	struct Rig {
		std::map<std::string, std::unique_ptr<Host>> Hosts;
		double Now = 1.0;
		Driver Machine{Settings()};

		static DriverSettings Settings() {
			DriverSettings settings;
			settings.Placement.OnJoin = true;
			settings.Placement.GatherHosts = 2;
			settings.CoordinateHostTicks = true;
			settings.TickExchangeSeconds = 0.5;
			return settings;
		}

		Host &Join(const char *name) {
			auto [near, far] = engine::parallel::MakeLocalChannel();
			REQUIRE(Machine.Hosts().Join(HostJoin{Name(name), 1, "10.0.0.1"}, std::move(near), Now));
			return *(Hosts[name] = std::make_unique<Host>(std::move(far), name));
		}

		// @return How many of the ticks every host finished.
		int Tick(int count) {
			int whole = 0;
			for (int at = 0; at < count; at++, Now += 1.0 / 60.0) {
				Machine.Tick(1.0f / 60.0f, Now);
				whole += Machine.Statistics().TickExchangeFailed ? 0 : 1;
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			}
			return whole;
		}

		template <class Condition> bool Until(Condition &&condition) {
			for (int at = 0; at < 2'000 && !condition(); at++)
				Tick(1);
			return condition();
		}

		Driver::ShardPlace Where(uint32_t shard) const {
			return Machine.Shards().at(shard);
		}
	};
}

TEST_CASE("a host runs a shard only under the grant and the table the driver names", "[world][shards]") {
	Universe worlds;
	const WorldId town = worlds.Create(Named("Town"));
	worlds.Create(Named("Town~1"));
	TickExchangeHost host(worlds);
	CellTable table = TownTable();
	int opened = 0;

	uint64_t frame = 0;
	// One whole frame. Returns whether the shards ticked.
	const auto run = [&](std::vector<ShardStamp> shards, bool told) {
		TickExchangeCommand command;
		command.Frame = ++frame;
		command.FrameSeconds = 1.0f / 60.0f;
		command.Shards = std::move(shards);
		for (ShardStamp &stamp : command.Shards)
			stamp.Block = static_cast<uint32_t>(stamp.Run);
		if (told) command.Tables = {Encoded(table)};
		const uint64_t before = worlds.StatisticsOf(town).Ticks;
		const TickExchangeResult begun = host.Handle(command);
		if (begun.Success) {
			CHECK(begun.Shards.size() == command.Shards.size());
			for (uint32_t round = 0; round < begun.Rounds; round++) {
				for (const auto operation :
					 {TickExchangeOperation::Collect,
					  TickExchangeOperation::Serve,
					  TickExchangeOperation::Apply}) {
					TickExchangeCommand next;
					next.Operation = operation;
					next.Frame = frame;
					next.Round = round;
					REQUIRE(host.Handle(next).Success);
				}
			}
			TickExchangeCommand end;
			end.Operation = TickExchangeOperation::End;
			end.Frame = frame;
			end.Round = begun.Rounds;
			REQUIRE(host.Handle(end).Success);
		}
		CHECK((worlds.StatisticsOf(town).Ticks != before) == begun.Success);
		return begun.Success;
	};

	// Without the table, and then with nothing here that could open a shard.
	CHECK_FALSE(run({{"Town", 1, 1}}, false));
	CHECK_FALSE(run({{"Town", 1, 1}}, true));
	host.SetShardOpener([&](WorldId, const CellTable &, uint32_t shard, uint32_t) -> std::optional<uint64_t> {
		opened++;
		return 10 + shard;
	});
	REQUIRE(run({{"Town", 1, 1}, {"Town~1", 2, 1}}, true));
	CHECK(opened == 2);
	REQUIRE(run({{"Town", 1, 1}, {"Town~1", 2, 1}}, false));
	CHECK(opened == 2);

	// Another grant, a table this host was not given, a shard it has not got, and
	// a Begin that forgets one it has.
	CHECK_FALSE(run({{"Town", 3, 1}, {"Town~1", 2, 1}}, false));
	CHECK_FALSE(run({{"Town", 1, 2}, {"Town~1", 2, 2}}, false));
	CHECK_FALSE(run({{"Town", 1, 1}, {"Town~2", 2, 1}}, false));
	CHECK_FALSE(run({{"Town", 1, 1}}, false));
	CHECK_FALSE(run({}, false));

	const CellTable old = table;
	REQUIRE(table.Move({4, 0, 0}, 0, 0) == CellMove::Moved);
	REQUIRE(run({{"Town", 1, 2}, {"Town~1", 2, 2}}, true));
	CHECK(opened == 4);
	table = old;
	CHECK_FALSE(run({{"Town", 1, 1}, {"Town~1", 2, 1}}, true));
	REQUIRE(run({{"Town", 1, 2}, {"Town~1", 2, 2}}, false));
}

TEST_CASE("a host that was paused and replaced changes nothing when it goes on", "[world][shards]") {
	Rig rig;
	REQUIRE(rig.Machine.Distribute(TownTable(), {}));
	CHECK_FALSE(rig.Machine.Distribute(TownTable(), {}));
	REQUIRE(rig.Machine.Start({Named("Town"), Named("Town~1")}) == 0);
	rig.Join("one");
	Host &paused = rig.Join("two");
	REQUIRE(rig.Until([&] { return rig.Where(0).Run != 0 && rig.Where(1).Run != 0; }));
	REQUIRE(rig.Tick(30) == 30);
	const Driver::ShardPlace first = rig.Where(1);
	REQUIRE(first.Host == Name("two"));
	const uint64_t before = paused.Ticks;
	CHECK(before >= 30);

	Host &spare = rig.Join("three");
	REQUIRE(rig.Tick(5) == 5);
	paused.Paused = true;
	REQUIRE(rig.Until([&] { return rig.Where(1).Host == Name("three"); }));
	const Driver::ShardPlace second = rig.Where(1);
	CHECK(second.Run > first.Run);
	CHECK(rig.Where(0).Host == Name("one"));
	const uint64_t stopped = paused.Ticks;
	REQUIRE(rig.Tick(30) == 30);

	// It wakes up, answers what it had been asked and finds its link closed.
	paused.Paused = false;
	const uint64_t taken = spare.Ticks;
	REQUIRE(rig.Tick(60) == 60);
	CHECK(paused.Gone);
	CHECK(paused.Ticks <= stopped + 1);
	CHECK(spare.Ticks == taken + 60);
	CHECK(rig.Where(1).Run == second.Run);
	CHECK(rig.Where(1).Host == Name("three"));

	// One that loaded something else is not let in at all.
	rig.Hosts.at("three")->Paused = true;
	Host &wrong = rig.Join("four");
	wrong.Digest = 78;
	REQUIRE(rig.Until([&] { return wrong.Opened > 0 && wrong.Gone; }));
	CHECK(wrong.Ticks == 0);
	REQUIRE(rig.Until([&] { return !rig.Machine.Statistics().TickExchangeFailed; }));
}

TEST_CASE("a host whose answers cannot be true is closed and the others go on", "[world][shards]") {
	std::map<const engine::ecs::Store *, uint64_t> here;
	Rig rig;
	REQUIRE(rig.Machine.Distribute(TownTable(), {}));
	rig.Machine.SetShardTransfers(Moving(here));
	REQUIRE(rig.Machine.Start({Named("Town"), Named("Town~1")}) == 0);
	rig.Join("one");
	Host &second = rig.Join("two");

	SECTION("it takes in nothing of a cell it was given") {
		REQUIRE(rig.Until([&] { return rig.Where(0).Run != 0 && rig.Where(1).Run != 0; }));
		REQUIRE(rig.Where(1).Host == Name("two"));
		std::string reason;
		REQUIRE(rig.Machine.MoveCell(Name("Town"), {-4, 0, 0}, 1, reason).has_value());
		REQUIRE(rig.Until([&] { return !rig.Machine.MovesOf(Name("Town"))->Outcomes().empty(); }));
		REQUIRE(rig.Machine.MovesOf(Name("Town"))->Outcomes().back().Moved);
		REQUIRE(rig.Tick(5) == 5);

		// The next host has no copy of the world, so it is given the cell again.
		Host &stalling = rig.Join("three");
		stalling.Stalls = true;
		second.Paused = true;
		REQUIRE(rig.Until([&] { return rig.Where(1).Host == Name("three"); }));
		for (int tick = 0; tick < 20 && !stalling.Gone; tick++)
			(void)rig.Tick(1);
		REQUIRE(stalling.Gone);
		CHECK(stalling.Ticks == 0);
		rig.Join("four");
		REQUIRE(rig.Until([&] { return rig.Where(1).Host == Name("four"); }));
		REQUIRE(rig.Until([&] { return !rig.Machine.Statistics().TickExchangeFailed; }));
		CHECK(rig.Tick(30) == 30);
	}
	SECTION("it has taken in more of the log than there is") {
		second.Ahead = 5;
		for (int tick = 0; tick < 500 && !second.Gone; tick++)
			(void)rig.Tick(1);
		CHECK(second.Gone);
		CHECK(second.Ticks == 0);
	}
	SECTION("what the first one loaded is not the measure once it is gone") {
		Host &one = *rig.Hosts.at("one");
		one.Digest = 78;
		REQUIRE(rig.Until([&] { return one.Gone || second.Gone; }));
		// Whichever answered first is still there, and the ones after it are like the other.
		const bool wasOne = second.Gone;
		rig.Hosts.erase(wasOne ? "one" : "two");
		for (const char *name : {"three", "four"})
			rig.Join(name).Digest = wasOne ? 77 : 78;
		REQUIRE(rig.Until([&] {
			return rig.Hosts.at("three")->Ticks > 30 && rig.Hosts.at("four")->Ticks > 30;
		}));
		CHECK(rig.Tick(30) == 30);
	}
}
