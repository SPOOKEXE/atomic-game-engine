#include <engine/core/Bytes.hpp>
#include <engine/core/Clock.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/WorkerLanes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/TickExchange.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

TEST_SUITE_ID("engine.world.tickexchange")
using namespace engine;
namespace {
	struct Fixture {
		int Applied = 0;
		std::vector<world::TickExchangeReply> Replies;
	};
	void Collect(ecs::Store &, std::vector<world::TickExchangeRequest> &out) {
		world::TickExchangeRequest request;
		request.Stamp = {"spoofed", "destination", "spoofed.channel", 999, 999, 999};
		request.Payload = {std::byte{3}, std::byte{7}};
		out.push_back(std::move(request));
	}
	world::TickExchangeStatus
	Serve(ecs::Store &, const world::TickExchangeRequest &request, std::vector<std::byte> &out) {
		out = request.Payload;
		out.push_back(std::byte{11});
		return world::TickExchangeStatus::Complete;
	}
	void Apply(ecs::Store &store, std::span<const world::TickExchangeReply> replies) {
		auto *fixture = store.ResourceMutable<Fixture>();
		if (!fixture) return;
		fixture->Applied++;
		fixture->Replies.assign(replies.begin(), replies.end());
	}
	void Register() {
		world::RegisterTickExchangeComponents();
		ecs::Components::Register<Fixture>("test.TickExchangeFixture");
		REQUIRE(world::RegisterTickExchangeChannel({"contacts.test", Collect, Serve, Apply}));
	}
}
TEST_CASE(
	"tick exchange copies bytes stamps source identity and rejects stale replies", "[world][tick-exchange]"
) {
	Register();
	ecs::Store source("source"), destination("destination");
	REQUIRE(world::OpenTickExchange(source, "contacts.test", 101));
	REQUIRE(world::OpenTickExchange(destination, "contacts.test", 202));
	source.SetResource(Fixture{});
	source.AdvanceTick(1.0f / 60);
	std::vector<world::TickExchangeRequest> requests;
	REQUIRE(world::CollectTickExchanges(source, "source", requests));
	REQUIRE(requests.size() == 1);
	const auto &stamp = requests[0].Stamp;
	REQUIRE(stamp.SourceWorld == "source");
	REQUIRE(stamp.Channel == "contacts.test");
	REQUIRE(stamp.SourceIncarnation == 101);
	REQUIRE(stamp.SourceTick == 1);
	REQUIRE(stamp.Sequence == 1);
	const auto reply = world::ServeTickExchange(destination, requests[0]);
	REQUIRE(reply.Status == world::TickExchangeStatus::Complete);
	REQUIRE(reply.DestinationIncarnation == 202);
	REQUIRE(reply.DestinationTick == 0);
	REQUIRE(reply.Payload.size() == 3);
	REQUIRE(world::ApplyTickExchanges(source, std::span(&reply, 1)));
	REQUIRE(source.Resource<Fixture>()->Applied == 1);
	auto stale = reply;
	stale.Stamp.SourceIncarnation++;
	REQUIRE_FALSE(world::ApplyTickExchanges(source, std::span(&stale, 1)));
	REQUIRE(source.Resource<Fixture>()->Applied == 1);
	source.AdvanceTick(1.0f / 60);
	REQUIRE_FALSE(world::ApplyTickExchanges(source, std::span(&reply, 1)));
}
TEST_CASE("tick exchange codec rejects every truncation transactionally", "[world][tick-exchange]") {
	const world::TickExchangeRequest request{
		{"source", "destination", "contacts.test", 101, 3, 7}, {std::byte{1}, std::byte{2}}
	};
	core::ByteWriter bytes;
	REQUIRE(world::WriteTickExchange(bytes, request));
	for (size_t size = 0; size < bytes.Size(); ++size) {
		core::ByteReader reader(bytes.Bytes().first(size));
		world::TickExchangeRequest out;
		out.Stamp.SourceWorld = "sentinel";
		REQUIRE_FALSE(world::ReadTickExchange(reader, out));
		REQUIRE(out.Stamp.SourceWorld == "sentinel");
	}
	core::ByteReader complete(bytes.Bytes());
	world::TickExchangeRequest decoded;
	REQUIRE(world::ReadTickExchange(complete, decoded));
	REQUIRE(complete.AtEnd());
	REQUIRE(decoded.Payload == request.Payload);
	world::TickExchangeReply reply;
	reply.Stamp = request.Stamp;
	reply.Status = world::TickExchangeStatus::Cancelled;
	core::ByteWriter response;
	REQUIRE(world::WriteTickExchange(response, reply));
	for (size_t size = 0; size < response.Size(); ++size) {
		core::ByteReader reader(response.Bytes().first(size));
		world::TickExchangeReply out;
		out.Stamp.Channel = "sentinel";
		REQUIRE_FALSE(world::ReadTickExchange(reader, out));
		REQUIRE(out.Stamp.Channel == "sentinel");
	}
	auto invalid = request;
	invalid.Payload.resize(world::MAXIMUM_TICK_EXCHANGE_BYTES + 1);
	const auto before = bytes.Size();
	REQUIRE_FALSE(world::WriteTickExchange(bytes, invalid));
	REQUIRE(bytes.Size() == before);
}

namespace {
	struct PhaseTrace {
		uint64_t Input = 0;
		uint64_t Observed = 0;
		uint64_t Integrated = 0;
		uint64_t Arrivals = 0;
	};
	void CollectPhase(ecs::Store &, std::vector<world::TickExchangeRequest> &out) {
		world::TickExchangeRequest request;
		request.Stamp.DestinationWorld = "phase-destination";
		out.push_back(std::move(request));
	}
	world::TickExchangeStatus
	ServePhase(ecs::Store &store, const world::TickExchangeRequest &, std::vector<std::byte> &out) {
		core::ByteWriter bytes;
		bytes.WriteUInt64(store.Resource<PhaseTrace>()->Input);
		out.assign(bytes.Bytes().begin(), bytes.Bytes().end());
		return world::TickExchangeStatus::Complete;
	}
	void ApplyPhase(ecs::Store &store, std::span<const world::TickExchangeReply> replies) {
		auto *trace = store.ResourceMutable<PhaseTrace>();
		for (const auto &reply : replies) {
			core::ByteReader bytes(reply.Payload);
			trace->Observed = bytes.ReadUInt64();
			trace->Arrivals++;
		}
	}
	void InstallPhase(ecs::Store &store, ecs::Scheduler &systems) {
		store.SetResource(PhaseTrace{});
		REQUIRE(world::OpenTickExchange(store, "phase.test", 303));
		systems.Add("phase.intent", ecs::Phase::Input, [](ecs::Store &world) {
			world.ResourceMutable<PhaseTrace>()->Input = world.Time().Tick;
		});
		systems.Add("phase.integrate", ecs::Phase::Simulation, [](ecs::Store &world) {
			auto *trace = world.ResourceMutable<PhaseTrace>();
			trace->Integrated += trace->Observed;
		});
	}
	void RegisterPhase() {
		ecs::Components::Register<PhaseTrace>("test.TickExchangePhaseTrace");
		REQUIRE(world::RegisterTickExchangeChannel({"phase.test", CollectPhase, ServePhase, ApplyPhase}));
	}

	struct Pool {
		explicit Pool(unsigned workers) {
			parallel::Jobs::Start(workers);
		}
		~Pool() {
			parallel::Jobs::Stop();
		}
	};

	void InstallProfilePhase(ecs::Store &store, ecs::Scheduler &systems) {
		InstallPhase(store, systems);
		systems.Add("physics.profile-step", ecs::Phase::Simulation, [](ecs::Store &world) {
			world.ResourceMutable<PhaseTrace>()->Integrated++;
		});
	}

	struct StageAdmissionTrace {
		std::thread::id Driver;
		bool InputOnDriver = true;
		bool SimulationOnDriver = true;
		bool CollectOnDriver = true;
	};
	void CollectAdmission(ecs::Store &store, std::vector<world::TickExchangeRequest> &out) {
		auto *trace = store.ResourceMutable<StageAdmissionTrace>();
		trace->CollectOnDriver = std::this_thread::get_id() == trace->Driver;
		CollectPhase(store, out);
	}
	void SpendAdmissionWork() {
		// A bounded busy interval gives admission a known lower bound without
		// putting a blocking wait in a world system or asserting a machine's speed.
		const uint64_t began = core::Clock::Nanoseconds();
		while (core::Clock::Nanoseconds() - began < 2'000'000) {}
	}
}
TEST_CASE(
	"phase exchange joins input before serving and catch-up round before next input", "[world][tick-exchange]"
) {
	RegisterPhase();
	for (const auto mode : {world::ExecutionMode::WorldSerial, world::ExecutionMode::WorldParallel}) {
		world::UniverseSettings configuration;
		configuration.Mode = mode;
		configuration.WorldParallelFloorMilliseconds = 0;
		world::Universe worlds(configuration);
		world::WorldSettings settings;
		settings.Name = core::Name("phase-source");
		const auto source = worlds.Create(settings);
		settings.Name = core::Name("phase-destination");
		const auto destination = worlds.Create(settings);
		worlds.Enter(source, InstallPhase);
		worlds.Enter(destination, InstallPhase);
		worlds.Tick(3.0f / 60);
		for (const auto id : {source, destination})
			worlds.Enter(id, [&](ecs::Store &store) {
				const auto *trace = store.Resource<PhaseTrace>();
				REQUIRE(store.Time().Tick == 3);
				REQUIRE(trace->Input == 3);
				REQUIRE(trace->Observed == 3);
				REQUIRE(trace->Integrated == 6);
				REQUIRE(trace->Arrivals == 3);
			});
	}
}

TEST_CASE("parallel endpoint exchange reports each physics worker stage once", "[world][tick-exchange]") {
	Pool pool{4};
	if (parallel::Jobs::PinnedWorkerCount() < 2) {
		SUCCEED("this platform or process affinity exposes fewer than two pinned workers");
		return;
	}

	RegisterPhase();
	struct RecordedTree {
		std::vector<std::string> Names;
		std::vector<uint32_t> Parents;
		std::vector<uint8_t> Reported;
	};
	const auto capture = [](world::ExecutionMode mode) {
		world::UniverseSettings settings;
		settings.Mode = mode;
		settings.WorldParallelFloorMilliseconds = 0.0f;
		world::Universe worlds(settings);
		world::WorldSettings worldSettings;
		worldSettings.Name = core::Name("phase-source");
		const world::WorldId source = worlds.Create(worldSettings);
		worldSettings.Name = core::Name("phase-destination");
		const world::WorldId destination = worlds.Create(worldSettings);
		worlds.Enter(source, InstallProfilePhase);
		worlds.Enter(destination, InstallProfilePhase);

		const bool enabled = core::FrameGraph::IsEnabled();
		core::FrameGraph::SetEnabled(true);
		core::FrameGraph::BeginFrame();
		worlds.Tick(2.0f / 60.0f);
		core::FrameGraph::EndFrame();
		RecordedTree recorded;
		for (const core::FrameSpan &span : core::FrameGraph::Spans()) {
			recorded.Names.emplace_back(span.Name);
			recorded.Parents.push_back(span.Parent);
			recorded.Reported.push_back(span.Reported);
		}
		core::FrameGraph::SetEnabled(enabled);
		return recorded;
	};

	const auto countPhysics = [](const RecordedTree &recorded) {
		return std::count(recorded.Names.begin(), recorded.Names.end(), "physics.profile-step");
	};
	const auto hasWorldAncestor = [](const RecordedTree &recorded, size_t index) {
		for (uint32_t parent = recorded.Parents[index]; parent < index; parent = recorded.Parents[parent]) {
			if (recorded.Names[parent] == "phase-source" || recorded.Names[parent] == "phase-destination") {
				return true;
			}
		}
		return false;
	};

	const RecordedTree parallel = capture(world::ExecutionMode::WorldParallel);
	CHECK(countPhysics(parallel) == 4);
	bool measuredExchangeWorlds = false;
	for (size_t index = 0; index < parallel.Names.size(); ++index) {
		if (parallel.Names[index] != "jobs.assigned") continue;
		bool sourceReported = false;
		bool destinationReported = false;
		for (size_t child = index + 1; child < parallel.Names.size(); child++) {
			const uint32_t lane = parallel.Parents[child];
			if (lane >= child || !core::IsWorkerLane(parallel.Names[lane]) ||
				parallel.Parents[lane] != index || !parallel.Reported[child])
				continue;
			sourceReported |= parallel.Names[child] == "phase-source";
			destinationReported |= parallel.Names[child] == "phase-destination";
		}
		measuredExchangeWorlds |= sourceReported && destinationReported;
	}
	CHECK(measuredExchangeWorlds);
	for (size_t index = 0; index < parallel.Names.size(); ++index) {
		if (parallel.Names[index] == "physics.profile-step") {
			CHECK(parallel.Reported[index]);
			CHECK(hasWorldAncestor(parallel, index));
		}
	}

	const RecordedTree serial = capture(world::ExecutionMode::WorldSerial);
	CHECK(countPhysics(serial) == 4);
	for (size_t index = 0; index < serial.Names.size(); ++index) {
		if (serial.Names[index] == "physics.profile-step") {
			CHECK_FALSE(serial.Reported[index]);
		}
	}
}

TEST_CASE(
	"exchange admission separates costly systems from cold bookkeeping stages", "[world][tick-exchange]"
) {
	Pool pool{4};
	if (parallel::Jobs::PinnedWorkerCount() < 2) {
		SUCCEED("this platform or process affinity exposes fewer than two pinned workers");
		return;
	}
	ecs::Components::Register<PhaseTrace>("test.TickExchangePhaseTrace");
	ecs::Components::Register<StageAdmissionTrace>("test.TickExchangeStageAdmission");
	REQUIRE(
		world::RegisterTickExchangeChannel({"phase.admission", CollectAdmission, ServePhase, ApplyPhase})
	);
	world::UniverseSettings configuration;
	configuration.WorldParallelFloorMilliseconds = 0.5f;
	world::Universe worlds(configuration);
	world::WorldSettings settings;
	settings.Name = core::Name("phase-source");
	const auto source = worlds.Create(settings);
	settings.Name = core::Name("phase-destination");
	const auto destination = worlds.Create(settings);
	for (const auto id : {source, destination}) {
		worlds.Enter(id, [](ecs::Store &store, ecs::Scheduler &systems) {
			store.SetResource(PhaseTrace{});
			store.SetResource(StageAdmissionTrace{.Driver = std::this_thread::get_id()});
			REQUIRE(world::OpenTickExchange(store, "phase.admission", 303));
			systems.Add("phase.admission-input", ecs::Phase::Input, [](ecs::Store &store) {
				auto *trace = store.ResourceMutable<StageAdmissionTrace>();
				trace->InputOnDriver = std::this_thread::get_id() == trace->Driver;
				store.ResourceMutable<PhaseTrace>()->Input = store.Time().Tick;
				SpendAdmissionWork();
			});
			systems.Add("phase.admission-simulation", ecs::Phase::Simulation, [](ecs::Store &store) {
				auto *trace = store.ResourceMutable<StageAdmissionTrace>();
				trace->SimulationOnDriver = std::this_thread::get_id() == trace->Driver;
				auto *phase = store.ResourceMutable<PhaseTrace>();
				phase->Integrated += phase->Observed;
				SpendAdmissionWork();
			});
		});
	}
	for (const bool cold : {true, false}) {
		REQUIRE(worlds.BeginTickExchangeFrame(1.0f / 60) == 1);
		REQUIRE(worlds.BeginTickExchangeRound());
		std::vector<world::TickExchangeRequest> requests;
		std::vector<world::TickExchangeReply> replies;
		REQUIRE(worlds.CollectTickExchangeRequests(requests));
		REQUIRE(worlds.ServeTickExchangeRequests(requests, replies));
		REQUIRE(worlds.ApplyTickExchangeReplies(replies));
		const float sourceBefore = worlds.StatisticsOf(source).LastTickMilliseconds;
		const float destinationBefore = worlds.StatisticsOf(destination).LastTickMilliseconds;
		REQUIRE(worlds.AdvanceTickExchangeRoundToPhysics());
		CHECK(worlds.StatisticsOf(source).LastTickMilliseconds - sourceBefore >= 1.9f);
		CHECK(worlds.StatisticsOf(destination).LastTickMilliseconds - destinationBefore >= 1.9f);
		REQUIRE(worlds.FinishTickExchangeRound());
		REQUIRE(worlds.EndTickExchangeFrame());
		for (const auto id : {source, destination}) {
			worlds.Enter(id, [&](ecs::Store &store) {
				const auto *trace = store.Resource<StageAdmissionTrace>();
				CHECK(trace->InputOnDriver == cold);
				CHECK(trace->SimulationOnDriver == cold);
				// The first collect stays inline even after input has spent more
				// than the floor. Its estimate belongs to collect, not input.
				if (cold) CHECK(trace->CollectOnDriver);
			});
		}
	}
	for (const auto id : {source, destination}) {
		worlds.Enter(id, [](ecs::Store &store) {
			const auto *trace = store.Resource<PhaseTrace>();
			CHECK(store.Time().Tick == 2);
			CHECK(trace->Observed == 2);
			CHECK(trace->Integrated == 3);
			CHECK(trace->Arrivals == 2);
		});
	}
}
TEST_CASE(
	"phase exchange refuses missing duplicate changed replies and cancellation never integrates",
	"[world][tick-exchange]"
) {
	RegisterPhase();
	world::Universe worlds;
	world::WorldSettings settings;
	settings.Name = core::Name("phase-source");
	const auto source = worlds.Create(settings);
	settings.Name = core::Name("phase-destination");
	const auto destination = worlds.Create(settings);
	worlds.Enter(source, InstallPhase);
	worlds.Enter(destination, InstallPhase);
	REQUIRE(worlds.BeginTickExchangeFrame(1.0f / 60) == 1);
	REQUIRE(worlds.BeginTickExchangeRound());
	std::vector<world::TickExchangeRequest> requests;
	std::vector<world::TickExchangeReply> replies;
	REQUIRE(worlds.CollectTickExchangeRequests(requests));
	REQUIRE(worlds.ServeTickExchangeRequests(requests, replies));
	REQUIRE(replies.size() == 2);
	core::ByteWriter snapshot;
	snapshot.WriteUInt8(99);
	REQUIRE_FALSE(worlds.Save(snapshot));
	REQUIRE(snapshot.Size() == 1);
	REQUIRE_FALSE(worlds.FinishTickExchangeRound());
	REQUIRE_FALSE(worlds.ApplyTickExchangeReplies(std::span(replies).first(1)));
	auto duplicate = replies;
	duplicate[1] = duplicate[0];
	REQUIRE_FALSE(worlds.ApplyTickExchangeReplies(duplicate));
	auto changed = replies;
	changed[0].Stamp.DestinationWorld = "spoofed";
	REQUIRE_FALSE(worlds.ApplyTickExchangeReplies(changed));
	worlds.CancelTickExchangeFrame();
	REQUIRE_FALSE(worlds.TickExchangeFrameOpen());
	for (const auto id : {source, destination})
		worlds.Enter(id, [&](ecs::Store &store) {
			REQUIRE(store.Resource<PhaseTrace>()->Input == 1);
			REQUIRE(store.Resource<PhaseTrace>()->Integrated == 0);
			REQUIRE(store.Resource<PhaseTrace>()->Arrivals == 0);
		});
}

TEST_CASE("a cancelled tick ends alone when all its channels ask again", "[world][tick-exchange]") {
	ecs::Components::Register<PhaseTrace>("test.TickExchangePhaseTrace");
	REQUIRE(
		world::RegisterTickExchangeChannel({"phase.repeats", CollectPhase, ServePhase, ApplyPhase, true})
	);
	CHECK_FALSE(world::RegisterTickExchangeChannel({"phase.repeats", CollectPhase, ServePhase, ApplyPhase}));
	// Cancelled ahead of the questions, with them asked, and with them answered.
	for (int stage = 0; stage < 4; stage++) {
		CAPTURE(stage);
		world::UniverseSettings configuration;
		configuration.WallClockEpoch = 0.0;
		world::Universe worlds(configuration);
		world::WorldSettings settings;
		settings.Name = core::Name("phase-source");
		const auto source = worlds.Create(settings);
		settings.Name = core::Name("phase-destination");
		const auto destination = worlds.Create(settings);
		for (const auto id : {source, destination})
			worlds.Enter(id, [](ecs::Store &store) {
				store.SetResource(PhaseTrace{});
				REQUIRE(world::OpenTickExchange(store, "phase.repeats", 303));
				CHECK(world::HasTickExchanges(store));
				CHECK_FALSE(world::NeedsTickExchangeAnswer(store));
			});
		std::vector<world::TickExchangeRequest> requests;
		std::vector<world::TickExchangeReply> replies;
		REQUIRE(worlds.BeginTickExchangeFrame(1.0f / 60) == 1);
		REQUIRE(worlds.BeginTickExchangeRound());
		if (stage > 0) REQUIRE(worlds.CollectTickExchangeRequests(requests));
		if (stage > 1) REQUIRE(worlds.ServeTickExchangeRequests(requests, replies));
		if (stage > 2) REQUIRE(worlds.ApplyTickExchangeReplies(replies));
		worlds.CancelTickExchangeFrame();
		CHECK(worlds.StateOf(source) == world::WorldState::Active);
		worlds.Tick(1.0f / 60);
		for (const auto id : {source, destination})
			worlds.Enter(id, [&](ecs::Store &store) {
				CHECK(store.Time().Tick == 2);
				// Both ask the destination alone.
				CHECK(store.Resource<PhaseTrace>()->Arrivals == (stage > 2 ? 2 : 1));
			});
		// `os.clock()` goes on in a frame ticked by phases as in any other.
		CHECK(worlds.ClockSample() == 2.0 * static_cast<double>(1.0f / 60));
	}
}

TEST_CASE(
	"exchange housekeeping is reported once per worker round without systems", "[world][tick-exchange]"
) {
	Pool pool{4};
	if (parallel::Jobs::PinnedWorkerCount() < 2) {
		SUCCEED("this platform or process affinity exposes fewer than two pinned workers");
		return;
	}
	RegisterPhase();
	world::UniverseSettings settings;
	settings.WorldParallelFloorMilliseconds = 0;
	world::Universe worlds(settings);
	for (const char *name : {"phase-source", "phase-destination"}) {
		const auto id = worlds.Create({.Name = core::Name(name)});
		worlds.Enter(id, [](ecs::Store &store, ecs::Scheduler &) {
			store.SetResource(PhaseTrace{});
			REQUIRE(world::OpenTickExchange(store, "phase.test", 303));
		});
	}
	const bool enabled = core::FrameGraph::IsEnabled();
	core::FrameGraph::SetEnabled(true);
	core::FrameGraph::BeginFrame();
	worlds.Tick(2.0f / 60.0f);
	core::FrameGraph::EndFrame();
	unsigned setupCount = 0, prepareCount = 0, commitCount = 0;
	const auto &spans = core::FrameGraph::Spans();
	for (size_t index = 0; index < spans.size(); ++index) {
		const auto &span = spans[index];
		if (span.Name != "tick setup" && span.Name != "tick prepare" && span.Name != "tick commit") continue;
		setupCount += span.Name == "tick setup";
		prepareCount += span.Name == "tick prepare";
		commitCount += span.Name == "tick commit";
		CHECK(span.Reported);
		CHECK(span.Milliseconds > 0);
		REQUIRE(span.Parent < index);
		CHECK((spans[span.Parent].Name == "phase-source" || spans[span.Parent].Name == "phase-destination"));
		bool correctStage = false;
		const std::string_view expected =
			span.Name == "tick commit" ? "tick exchange integration" : "tick exchange input";
		for (uint32_t parent = span.Parent; parent < index; parent = spans[parent].Parent) {
			if (spans[parent].Name == expected) correctStage = true;
			if (spans[parent].Parent >= parent) break;
		}
		CHECK(correctStage);
	}
	CHECK(setupCount == 4);
	CHECK(prepareCount == 4);
	CHECK(commitCount == 4);
	CHECK(worlds.Statistics().SimulationTicks == 4);
	core::FrameGraph::SetEnabled(enabled);
}
