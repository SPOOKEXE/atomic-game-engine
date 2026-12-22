// Worlds that change host while the universe runs.
//
// The hosts here are the far end of a local channel with a universe of their
// own, because what a socket and a process add is tested where they live:
// `orchestration` proves the link, and `mono.server` proves two real hosts and
// the death of one.

#include <engine/core/Bytes.hpp>
#include <engine/parallel/Channel.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Driver.hpp>
#include <engine/world/HostLink.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.world.driver_placement")
TEST_TIER("fast")

using engine::core::ByteReader;
using engine::core::ByteWriter;
using engine::core::Name;
using engine::ecs::Store;
using engine::parallel::MakeLocalChannel;
using engine::world::BusKind;
using engine::world::Checkpoint;
using engine::world::CheckpointAssembly;
using engine::world::CutCheckpoint;
using engine::world::Driver;
using engine::world::DriverSettings;
using engine::world::Envelope;
using engine::world::HostFrame;
using engine::world::HostJoin;
using engine::world::HostLink;
using engine::world::HostPlan;
using engine::world::HostSignal;
using engine::world::HostState;
using engine::world::Universe;
using engine::world::WorldPlacement;
using engine::world::WorldSettings;

namespace {
	struct HostedScore {
		int Value = 0;
	};

	WorldSettings Named(const char *name) {
		WorldSettings settings;
		settings.Name = Name(name);
		settings.TickRate = 60.0;
		return settings;
	}

	// The host side of the protocol, as `mono.server` speaks it.
	struct Host {
		std::unique_ptr<HostLink> Link;
		Universe Worlds;
		CheckpointAssembly Incoming;

		// What it was told to hold, with the tick it was told to resume from.
		std::vector<std::pair<std::string, uint64_t>> Granted;
		bool Refuses = false;
		bool Answers = true;

		void Service(double) {
			std::vector<HostFrame> frames;
			Link->Receive(frames);
			for (HostFrame &frame : frames) {
				if (frame.Signal == HostSignal::Checkpoint) {
					Incoming.Add(std::move(frame.Piece));
				} else if (frame.Signal == HostSignal::Grant) {
					Granted.emplace_back(frame.World.Text(), frame.Tick);
					if (Answers) Answer(frame);
				}
			}
			if (Answers) Link->Heartbeat(1);
		}

		void Answer(const HostFrame &frame) {
			bool held = !Refuses;
			if (held && frame.Tick != 0) {
				const Checkpoint copy = Incoming.Take();
				ByteReader reader(copy.State);
				held = copy.World == frame.World && Worlds.LoadWorld(reader, frame.World).IsValid();
			} else if (held) {
				Worlds.Create(Named(std::string(frame.World.Text()).c_str()));
			}
			Link->AnswerGrant(frame.World, held, frame.Tick, 4000);
		}

		void SetScore(const char *world, int value) {
			Worlds.Enter(Worlds.Find(Name(world)), [value](Store &store) {
				store.Set(store.Create(), HostedScore{value});
			});
		}

		int ScoreOf(const char *world) {
			int total = 0;
			Worlds.Enter(Worlds.Find(Name(world)), [&total](Store &store) {
				store.Each<HostedScore>([&total](auto, const HostedScore &score) { total += score.Value; });
			});
			return total;
		}

		void SendCheckpoint(const char *world, uint64_t tick) {
			ByteWriter writer;
			REQUIRE(Worlds.SaveWorld(Worlds.Find(Name(world)), writer));
			const Checkpoint copy{Name(world), tick, writer.TakeBytes()};
			for (uint64_t offset = 0; offset < copy.State.size();) {
				auto piece = CutCheckpoint(copy, offset);
				offset += piece.Bytes.size();
				REQUIRE(Link->SendCheckpoint(std::move(piece)));
			}
		}
	};

	struct Rig {
		Rig() : Rig(OnJoin(1)) {}
		explicit Rig(const DriverSettings &settings) : Machine(settings) {}

		static DriverSettings OnJoin(uint32_t gather) {
			DriverSettings settings;
			settings.Placement.OnJoin = true;
			settings.Placement.GatherHosts = gather;
			return settings;
		}

		Host &Join(const char *name, uint32_t capacity = 8) {
			auto [near, far] = MakeLocalChannel();
			REQUIRE(Machine.Hosts().Join(HostJoin{Name(name), capacity, "10.0.0.1"}, std::move(near), Now));
			Host &host = Hosts[name];
			host.Link = std::make_unique<HostLink>(std::move(far), Name(name));
			return host;
		}

		void Kill(const char *name) {
			Hosts.at(name).Link->Close();
			Hosts.erase(name);
		}

		// Runs the driver and every host for some seconds, ten times a second.
		void Run(double seconds = 1.0) {
			for (const double until = Now + seconds; Now < until; Now += 0.1) {
				Machine.Tick(0.1f, Now);
				for (auto &host : Hosts) {
					host.second.Service(Now);
				}
			}
		}

		WorldPlacement Where(const char *world) {
			for (const WorldPlacement &placed : Machine.Placements()) {
				if (placed.World == Name(world)) return placed;
			}
			return {};
		}

		double Now = 1.0;
		std::map<std::string, Host> Hosts;
		Driver Machine;
	};
}

TEST_CASE("a dead host's world comes back on another with its state", "[world][placement]") {
	Rig rig(Rig::OnJoin(2));
	REQUIRE(rig.Machine.Start({Named("arena"), Named("lobby")}) == 0);

	// Both wait for the second host, so the first does not take them all.
	rig.Join("one");
	rig.Run();
	CHECK_FALSE(rig.Where("arena").Host.IsValid());
	rig.Join("two");
	rig.Run();
	REQUIRE(rig.Where("arena").Running);
	REQUIRE(rig.Where("lobby").Running);
	REQUIRE(rig.Where("arena").Host == Name("one"));
	REQUIRE(rig.Where("lobby").Host == Name("two"));
	CHECK(rig.Machine.Hosts().StatusOf(Name("one")).Address == "10.0.0.1");
	CHECK(rig.Machine.Hosts().StatusOf(Name("one")).Port == 4000);

	rig.Hosts.at("one").SetScore("arena", 41);
	rig.Hosts.at("one").SendCheckpoint("arena", 300);
	rig.Run(0.2);
	REQUIRE(rig.Where("arena").CheckpointTick == 300);

	const auto arena = rig.Machine.Worlds().Find(Name("arena"));
	rig.Kill("one");
	rig.Run();
	CHECK(rig.Where("arena").Running);
	CHECK(rig.Where("arena").Host == Name("two"));
	CHECK(rig.Machine.Worlds().HostOf(arena) == Name("two"));
	CHECK(rig.Hosts.at("two").Granted.back() == std::pair<std::string, uint64_t>{"arena", 300});
	CHECK(rig.Hosts.at("two").ScoreOf("arena") == 41);

	// Only the new host may speak for it.
	CHECK(rig.Machine.Hosts().StatusOf(Name("one")).State == HostState::Idle);
	Envelope posted;
	posted.Bus = BusKind::Messaging;
	posted.Operation = engine::world::BusOperation::Publish;
	posted.Key = Name("news");
	posted.From = Name("arena");
	posted.Sequence = 1;
	rig.Hosts.at("two").Link->SendTraffic(std::vector{posted});
	Host &back = rig.Join("one");
	back.Link->SendTraffic(std::vector{posted});
	rig.Machine.Tick(0.1f, rig.Now);
	CHECK(rig.Machine.Statistics().TrafficAccepted == 1);
	CHECK(rig.Machine.Statistics().TrafficRefused == 1);

	// And the one that came back takes nothing from a host that is well.
	rig.Run();
	CHECK(rig.Where("arena").Host == Name("two"));
	CHECK(back.Granted.empty());
}

TEST_CASE("a world that keeps taking hosts down starts fresh, then is held down", "[world][placement]") {
	Rig rig;
	rig.Machine.Start({Named("cursed"), Named("fine")});
	rig.Join("a", 1);
	rig.Join("spare", 1);
	rig.Run();
	REQUIRE(rig.Where("cursed").Host == Name("a"));
	rig.Hosts.at("a").SendCheckpoint("cursed", 60);
	rig.Run(0.2);

	// No room anywhere: it waits, and goes to the next host that joins.
	rig.Kill("a");
	rig.Run();
	CHECK_FALSE(rig.Where("cursed").Host.IsValid());
	CHECK(rig.Where("cursed").Losses == 1);
	CHECK(rig.Join("b", 1).Granted.empty());
	rig.Run();
	CHECK(rig.Hosts.at("b").Granted.back().second == 60);

	// It died again before it sent another copy, so that copy is not trusted.
	rig.Kill("b");
	rig.Join("c", 1);
	rig.Run();
	CHECK(rig.Hosts.at("c").Granted.back() == std::pair<std::string, uint64_t>{"cursed", 0});

	rig.Kill("c");
	rig.Join("d", 1);
	rig.Run();
	CHECK(rig.Where("cursed").HeldDown);
	CHECK(rig.Hosts.at("d").Granted.empty());
	CHECK(rig.Where("fine").Running);
	CHECK(rig.Where("fine").Losses == 0);
}

TEST_CASE("a world is judged by its own runs and not by its neighbour's", "[world][placement]") {
	Rig rig;
	rig.Machine.Start({Named("first"), Named("second")});
	rig.Join("box");
	rig.Run();
	rig.Hosts.at("box").SendCheckpoint("first", 60);
	rig.Hosts.at("box").SendCheckpoint("second", 60);
	rig.Run(0.2);
	rig.Kill("box");
	rig.Run(0.2);

	// Dies building the first. The second was waiting behind it, so its copy is
	// still good and the loss is not its own.
	using Grants = std::vector<std::pair<std::string, uint64_t>>;
	rig.Join("box").Answers = false;
	rig.Run();
	CHECK(rig.Hosts.at("box").Granted == Grants{{"first", 60}});
	rig.Kill("box");
	rig.Run(0.2);
	CHECK(rig.Where("first").Losses == 2);
	CHECK(rig.Where("second").Losses == 1);
	rig.Join("box");
	rig.Run();
	CHECK(rig.Hosts.at("box").Granted == Grants{{"first", 0}, {"second", 60}});

	// A world that ran well from its copy may use it again.
	rig.Run(61.0);
	rig.Kill("box");
	rig.Run(0.2);
	CHECK(rig.Where("first").Losses == 1);
	rig.Join("box");
	rig.Run();
	CHECK(rig.Hosts.at("box").Granted == Grants{{"first", 0}, {"second", 60}});
}

TEST_CASE("a host that refuses a world or never builds it loses it to another", "[world][placement]") {
	DriverSettings settings = Rig::OnJoin(1);
	settings.Hosts.HeartbeatSeconds = 1.0;
	settings.Hosts.GrantSeconds = 3.0;
	Rig rig(settings);
	rig.Machine.Start({Named("arena")});
	rig.Join("a.refuses").Refuses = true;
	rig.Run();
	CHECK(rig.Hosts.at("a.refuses").Granted.size() == 1);
	CHECK_FALSE(rig.Where("arena").Host.IsValid());

	// Silent for longer than a heartbeat allows, which a host that is building
	// is entitled to, and then for longer than a grant allows.
	rig.Join("b.hangs").Answers = false;
	rig.Run(0.5);
	REQUIRE(rig.Where("arena").Host == Name("b.hangs"));
	CHECK_FALSE(rig.Where("arena").Running);
	rig.Join("c");
	rig.Run(1.5);
	CHECK(rig.Where("arena").Host == Name("b.hangs"));
	rig.Run(2.0);
	CHECK(rig.Where("arena").Host == Name("c"));
	CHECK(rig.Where("arena").Running);
	CHECK(rig.Hosts.at("a.refuses").Granted.size() == 1);
	CHECK_FALSE(rig.Hosts.at("b.hangs").Link->Connected());
}

TEST_CASE("a world nobody joins for is run on this machine after a wait", "[world][placement]") {
	DriverSettings settings = Rig::OnJoin(1);
	settings.Placement.GatherSeconds = 2.0;
	settings.Placement.SpawnAfterSeconds = 2.0;
	settings.Hosts.HeartbeatSeconds = 0.0;
	Rig rig(settings);
	int launched = 0;
	rig.Machine.Hosts().SetLauncher([&](const HostPlan &plan, engine::parallel::Process &) {
		launched++;
		auto [near, far] = MakeLocalChannel();
		const std::string name(plan.Name.Text());
		rig.Hosts[name].Link = std::make_unique<HostLink>(std::move(far), plan.Name);
		HostFrame ready;
		ready.Signal = HostSignal::Ready;
		rig.Hosts[name].Link->Send(ready);
		return rig.Machine.Hosts().Attach(plan.Name, std::move(near));
	});
	rig.Machine.Start({Named("arena"), Named("lobby")});
	rig.Run(1.5);
	CHECK(launched == 0);
	rig.Run(3.0);

	// One process for both, because the second world finds room in the first.
	CHECK(launched == 1);
	CHECK(rig.Where("arena").Running);
	CHECK(rig.Where("lobby").Host == rig.Where("arena").Host);
}

TEST_CASE("a host is let in once under one name", "[world][placement]") {
	Rig rig;
	rig.Join("one");
	auto [near, far] = MakeLocalChannel();
	CHECK_FALSE(rig.Machine.Hosts().Join(HostJoin{Name("one")}, std::move(near), rig.Now));
	CHECK(rig.Machine.Hosts().Count() == 1);

	// The old one is missed at its heartbeat deadline, and then the name is free.
	for (int tick = 0; tick < 60; tick++) {
		rig.Machine.Tick(0.1f, rig.Now += 0.1);
	}
	CHECK_FALSE(rig.Hosts.at("one").Link->Connected());
	rig.Join("one");
	CHECK(rig.Machine.Hosts().StatusOf(Name("one")).State == HostState::Running);
}

TEST_CASE("the universe ticks on while a host builds its world", "[world][placement][host-exchange]") {
	DriverSettings settings = Rig::OnJoin(1);
	settings.CoordinateHostTicks = true;
	Rig rig(settings);
	const auto local = rig.Machine.Worlds().Create(Named("here"));
	rig.Machine.Start({Named("arena")});
	rig.Join("slow").Answers = false;
	for (int tick = 0; tick < 5; tick++) {
		rig.Machine.Tick(1.0f / 60.0f, rig.Now += 0.01);
		CHECK_FALSE(rig.Machine.Statistics().TickExchangeFailed);
	}
	CHECK(rig.Machine.Worlds().StatisticsOf(local).Ticks == 5);
	CHECK(rig.Machine.Hosts().StatusOf(Name("slow")).Building);
}
