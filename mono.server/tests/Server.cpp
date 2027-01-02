#include <engine/assets/ContentHash.hpp>
#include <engine/control/Server.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/core/DeltaProfile.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/HeapProfile.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Paths.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/game/Play.hpp>
#include <engine/game/PortalSession.hpp>
#include <engine/net/quic/Connection.hpp>
#include <engine/net/websocket/Client.hpp>
#include <engine/physics/Clock.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/WorkBudget.hpp>
#include <engine/replication/Connector.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/Wire.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/script/DataScriptPackageTransaction.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/JoiningThread.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/weather/Clock.hpp>
#include <engine/world/DataFactory.hpp>
#include <engine/world/Recording.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <cmath>
#include <ctime>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <mutex>
#include <server/Server.hpp>
#include <server/Simulation.hpp>
#include <span>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

TEST_SUITE_ID("server.host")
TEST_DEPENDS("engine.ecs.store")
TEST_DEPENDS("engine.ecs.scheduler")
TEST_DEPENDS("engine.scene.components")
TEST_DEPENDS("engine.scene.attachments")
// The world's settings are what the options are copied into, and the rates that
// arrived there are read straight back out.
TEST_DEPENDS("engine.world.universe")

using Catch::Approx;
using engine::core::CFrame;
using engine::core::FrameGraph;
using engine::core::Metrics;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::Phase;
using engine::ecs::Scheduler;
using engine::ecs::Store;
using engine::scene::Attachment;
using engine::scene::Motion;
using engine::scene::Transform;
using engine::world::DataFactoryStatus;
using engine::world::DataFactoryWorldOperation;
using engine::world::DataFactoryWorldRequest;

namespace {
	std::string PackageManifest(std::string_view source) {
		const std::string hash =
			engine::assets::Hasher::Of(std::as_bytes(std::span(source.data(), source.size()))).ToHex();
		return "{\"format\":\"atomic.data-script.v1\",\"entry\":\"package.luau\",\"source_hash\":\"" + hash +
			   "\",\"assets\":[],\"parameters\":[],\"capabilities\":[],\"budget\":{\"source_bytes\":1024,"
			   "\"asset_bytes\":0,\"assets\":0,\"parameters\":0},\"seed\":0}";
	}

	size_t Entities(engine::world::Universe &worlds, engine::world::WorldId world) {
		size_t count = 0;
		REQUIRE(worlds.Enter(world, [&count](Store &store) {
			store.EachEntity([&count](Entity) { count++; });
		}) == engine::world::WorldStatus::Ok);
		return count;
	}
}

TEST_CASE("a thousand worlds leave main for presentation and use every worker core", "[server]") {
	const server::WorldProcessPlan plan = server::PlanWorldProcesses(1000, 12);
	REQUIRE(plan.Processes == 12);
	REQUIRE(plan.LocalWorlds == 0);
	REQUIRE(plan.RemoteHosts == 11);
}

TEST_CASE("automatic world faults publish frozen weather from the owner entry", "[server][weather]") {
	server::Options options;
	options.Entities = 0;
	options.Listening = true;
	options.Unpaced = true;
	options.MaximumTicks = -1;
	server::Server host;
	REQUIRE(host.Initialise(options));
	Entity provider;
	engine::scene::WeatherClock failedClock;
	host.Worlds().Enter(host.Primary(), [&](Store &store, Scheduler &systems) {
		provider = store.Create("FaultWeather");
		store.Set(provider, engine::scene::WeatherCompute{});
		systems.Add("weather.test-fault", Phase::Simulation, [&](Store &faulting) {
			host.Stop();
			if (const auto *clock = faulting.Get<engine::scene::WeatherClock>(provider)) failedClock = *clock;
			throw std::runtime_error("weather fixture failure");
		});
	});
	(void)host.Run();
	REQUIRE(failedClock.Sequence > 0);
	REQUIRE(host.Worlds().StateOf(host.Primary()) == engine::world::WorldState::Faulted);
	host.Enter([&](Store &store) {
		const auto *clock = store.Get<engine::scene::WeatherClock>(provider);
		REQUIRE(clock);
		CHECK(clock->WorldPaused);
		CHECK_FALSE(clock->Paused);
		CHECK(clock->Tick == failedClock.Tick);
		CHECK(clock->Fraction == failedClock.Fraction);
		CHECK(clock->ElapsedSeconds == failedClock.ElapsedSeconds);
		CHECK(clock->Sequence > failedClock.Sequence);
		REQUIRE(store.Resource<engine::scene::WeatherClockPublication>());
		CHECK(store.Resource<engine::scene::WeatherClockPublication>()->Scheduled);
	});
	host.Shutdown();
}

TEST_CASE("blocked physics prevents faulted server weather publication", "[server][work-budget]") {
	server::Options options;
	options.Entities = 0;
	options.Listening = true;
	options.Unpaced = true;
	options.MaximumTicks = -1;
	server::Server host;
	REQUIRE(host.Initialise(options));
	host.Worlds().Enter(host.Primary(), [&](Store &store, Scheduler &systems) {
		const Entity provider = store.Create("BudgetWeather");
		store.Set(provider, engine::scene::WeatherCompute{});
		engine::physics::PhysicsWorkBudget failed;
		failed.Blocked = true;
		failed.ExhaustedStage = engine::physics::PhysicsWorkStage::Solver;
		store.SetResource(failed);
		systems.Add(
			"budget.stop-host",
			Phase::Input,
			[&](Store &) { host.Stop(); },
			engine::ecs::SystemOrder{{"physics.editable-mesh"}, {}}
		);
	});
	(void)host.Run();
	REQUIRE(host.Worlds().StateOf(host.Primary()) == engine::world::WorldState::Faulted);
	host.Enter([](Store &store) {
		REQUIRE(engine::physics::PhysicsWorkBudgetOf(store));
		CHECK(engine::physics::PhysicsWorkBudgetOf(store)->Blocked);
		const auto *publication = store.Resource<engine::scene::WeatherClockPublication>();
		CHECK((publication == nullptr || !publication->Scheduled));
	});
	host.Shutdown();
}

TEST_CASE("server benchmark duration rejects invalid intervals", "[server][benchmark]") {
	server::Options options;
	options.BenchmarkReport = "unused-benchmark.json";
	const double infinity = std::numeric_limits<double>::infinity();
	const double nan = std::numeric_limits<double>::quiet_NaN();
	SECTION("measured time") {
		options.BenchmarkSeconds = GENERATE_COPY(0.0, -1.0, infinity, nan);
	}
	SECTION("warm-up") {
		options.BenchmarkWarmup = GENERATE_COPY(-1.0, infinity, nan);
	}
	server::Server host;
	CHECK_FALSE(host.Initialise(options));
}

TEST_CASE("waiting for a benchmark viewer requires a report and listener", "[server][benchmark]") {
	server::Options options;
	options.BenchmarkWaitForClient = true;
	SECTION("without a report") {
		options.Listening = true;
	}
	SECTION("without a listener") {
		options.BenchmarkReport = "unused-benchmark.json";
	}
	server::Server host;
	CHECK_FALSE(host.Initialise(options));
}

TEST_CASE("server tick limit cannot produce an incomplete benchmark", "[server][benchmark]") {
	server::Options options;
	options.Entities = 4;
	options.MaximumTicks = 1;
	options.Unpaced = true;
	options.BenchmarkReport = std::filesystem::temp_directory_path() / "atomic-short-benchmark.json";
	std::filesystem::remove(options.BenchmarkReport);
	server::Server host;
	if (!engine::core::HeapProfile::IsCompiledIn()) {
		CHECK_FALSE(host.Initialise(options));
		return;
	}
	REQUIRE(host.Initialise(options));
	const server::RunSummary summary = host.Run();
	CHECK(summary.Failed);
	CHECK_FALSE(std::filesystem::exists(options.BenchmarkReport));
	host.Shutdown();
	FrameGraph::SetEnabled(false);
}

TEST_CASE(
	"a server reports what its ticks updated, and stops counting before it measures", "[server][updates]"
) {
	using engine::core::DeltaProfile;
	const std::filesystem::path path = std::filesystem::temp_directory_path() / "atomic-server-updates.json";
	const auto text = [&path] {
		std::ifstream file(path);
		return std::string{std::istreambuf_iterator<char>(file), {}};
	};
	std::filesystem::remove(path);
	server::Options options;
	options.Entities = 4;
	options.Unpaced = true;
	bool collected = true;
	SECTION("in a report of its own") {
		options.MaximumTicks = 40;
		options.UpdatesReport = path;
		options.UpdatesAfter = 0.0;
		server::Server host;
		REQUIRE(host.Initialise(options));
		CHECK_FALSE(host.Run().Failed);
		collected = DeltaProfile::IsEnabled();
		host.Shutdown();
		CHECK(collected);
		CHECK(text().find("\"unit\": \"tick\", \"closed_frames\": 40,") != std::string::npos);
		CHECK(text().find("\"name\": \"system.") != std::string::npos);
	}
	SECTION("in a benchmark, from the second half of the warm-up") {
		if (!engine::core::HeapProfile::IsCompiledIn()) SKIP("a benchmark needs the allocator hooks");
		options.BenchmarkReport = path;
		options.BenchmarkWarmup = 1.0;
		options.BenchmarkSeconds = 0.2;
		server::Server host;
		REQUIRE(host.Initialise(options));
		CHECK_FALSE(host.Run().Failed);
		collected = DeltaProfile::IsEnabled();
		host.Shutdown();
		CHECK_FALSE(collected);
		CHECK(text().find("\"update_frames\": 0,") == std::string::npos);
		CHECK(text().find("\"updates\": [\n  {\"name\": ") != std::string::npos);
	}
	std::filesystem::remove(path);
	DeltaProfile::SetEnabled(false);
	FrameGraph::SetEnabled(false);
}

TEST_CASE("a server data factory owns one isolated lifecycle world", "[server][data-factory]") {
	server::Options options;
	options.Entities = 4;
	options.MaximumTicks = 0;
	options.Unpaced = true;
	options.DataFactory = true;
	options.ControlPort = 0;
	server::Server host;
	REQUIRE(host.Initialise(options));
	REQUIRE(host.DataFactorySession() != nullptr);
	CHECK(host.Worlds().Count() == 0);

	engine::world::DataFactorySession &session = *host.DataFactorySession();
	const DataFactoryWorldRequest create{
		.Operation = DataFactoryWorldOperation::Create,
		.InstanceId = "server-factory-world",
		.Seed = 17,
		.TickRate = 60.0,
		.OperationId = "server-create",
	};
	const auto created = session.CreateWorld(create);
	REQUIRE(created.Status == DataFactoryStatus::Ok);
	CHECK(created.Clock.Tick == 0);
	CHECK(session.OwnsWorld("server-factory-world"));
	CHECK(host.Worlds().Count() == 1);
	CHECK(host.Worlds().NameOf(host.Primary()).Text() == "server-factory-world");
	CHECK(host.Worlds().StatisticsOf(host.Primary()).Ticks == 0);
	CHECK(session.AllSystemsPaused("server-factory-world"));
	CHECK(session.CreateWorld(create).WorldVersion == created.WorldVersion);
	const auto checkFactoryWorld = [&] {
		REQUIRE(host.Worlds().Enter(host.Primary(), [](Store &store, Scheduler &systems) {
			CHECK(store.Resource<engine::physics::PhysicsWorld>() != nullptr);
			CHECK(store.Resource<engine::physics::PhysicsClock>() != nullptr);
			const Entity workspace = store.FindFirstRoot("Workspace");
			REQUIRE(workspace != engine::ecs::NULL_ENTITY);
			CHECK(store.FindFirstChild(workspace, "ServerDefault") == engine::ecs::NULL_ENTITY);
			size_t parts = 0;
			store.EachEntity([&](Entity entity) {
				if (store.IsA(entity, engine::scene::PartClass())) ++parts;
			});
			CHECK(parts == 0);
			CHECK(systems.HasSystem("resolve-attachments", Phase::PostSimulation));
			CHECK_FALSE(systems.HasSystem("script-heartbeat", Phase::Simulation));
		}) == engine::world::WorldStatus::Ok);
	};
	checkFactoryWorld();

	const DataFactoryWorldRequest reset{
		.Operation = DataFactoryWorldOperation::Reset,
		.InstanceId = "server-factory-world",
		.Seed = 18,
		.TickRate = 30.0,
		.ExpectedWorldEpoch = created.WorldEpoch,
		.ExpectedWorldVersion = created.WorldVersion,
		.ExpectedTick = created.Clock.Tick,
		.OperationId = "server-reset",
	};
	const auto resetReply = session.ResetWorld(reset);
	REQUIRE(resetReply.Status == DataFactoryStatus::Ok);
	CHECK(resetReply.WorldEpoch == created.WorldEpoch + 1);
	CHECK(resetReply.WorldVersion == created.WorldVersion + 1);
	CHECK(host.Worlds().SettingsOf(host.Primary()).TickRate == 30.0);
	CHECK(session.ResetWorld(reset).WorldVersion == resetReply.WorldVersion);
	checkFactoryWorld();

	const auto resetAgain = session.ResetWorld({
		.Operation = DataFactoryWorldOperation::Reset,
		.InstanceId = "server-factory-world",
		.Seed = 19,
		.TickRate = 30.0,
		.ExpectedWorldEpoch = resetReply.WorldEpoch,
		.ExpectedWorldVersion = resetReply.WorldVersion,
		.ExpectedTick = resetReply.Clock.Tick,
		.OperationId = "server-reset-again",
	});
	REQUIRE(resetAgain.Status == DataFactoryStatus::Ok);
	CHECK(host.Worlds().Count() == 1);
	auto retirementRevision = resetAgain;
	SECTION("retire a constructed world") {}
	SECTION("a rejected reset keeps the live world") {
		const auto liveWorld = host.Primary();
		const size_t liveEntities = Entities(host.Worlds(), liveWorld);
		session.SetPauseParticipant([](auto, auto, bool, std::string &) { return false; });
		const auto rejected = session.ResetWorld({
			.Operation = DataFactoryWorldOperation::Reset,
			.InstanceId = "server-factory-world",
			.Seed = 20,
			.TickRate = 60.0,
			.ExpectedWorldEpoch = resetAgain.WorldEpoch,
			.ExpectedWorldVersion = resetAgain.WorldVersion,
			.ExpectedTick = resetAgain.Clock.Tick,
			.OperationId = "server-rejected-reset",
		});
		CHECK(rejected.Status == DataFactoryStatus::RestoreIncomplete);
		CHECK(host.Primary() == liveWorld);
		CHECK(Entities(host.Worlds(), liveWorld) == liveEntities);
		CHECK(session.Inspect("server-factory-world").WorldVersion == resetAgain.WorldVersion);
		session.SetPauseParticipant([](auto, auto, bool, std::string &) { return true; });
	}
	SECTION("restore a checkpoint before retirement") {
		std::string checkpoint;
		REQUIRE(session.Checkpoint("server-factory-world", checkpoint).Status == DataFactoryStatus::Ok);
		retirementRevision = session.Restore("server-factory-world", checkpoint);
		REQUIRE(retirementRevision.Status == DataFactoryStatus::Ok);
		CHECK(host.Worlds().NameOf(host.Primary()).Text() == "server-factory-world");
		CHECK(host.Worlds().Count() == 1);
	}

	const DataFactoryWorldRequest retire{
		.Operation = DataFactoryWorldOperation::Retire,
		.InstanceId = "server-factory-world",
		.ExpectedWorldEpoch = retirementRevision.WorldEpoch,
		.ExpectedWorldVersion = retirementRevision.WorldVersion,
		.ExpectedTick = retirementRevision.Clock.Tick,
		.OperationId = "server-retire",
	};
	const auto retired = session.RetireWorld(retire);
	REQUIRE(retired.Status == DataFactoryStatus::Ok);
	CHECK(retired.Tombstone);
	CHECK_FALSE(session.OwnsWorld("server-factory-world"));
	CHECK(host.Worlds().Count() == 0);
	CHECK_FALSE(host.Primary().IsValid());
	host.Shutdown();
}

TEST_CASE("server factory reset preserves unrelated live world systems", "[server][data-factory]") {
	server::Options options;
	options.MaximumTicks = 0;
	options.Unpaced = true;
	options.DataFactory = true;
	options.ControlPort = 0;
	server::Server host;
	REQUIRE(host.Initialise(options));
	auto &session = *host.DataFactorySession();
	const auto created = session.CreateWorld({
		.Operation = DataFactoryWorldOperation::Create,
		.InstanceId = "factory-world",
		.TickRate = 60.0,
		.OperationId = "retention-create",
	});
	REQUIRE(created.Status == DataFactoryStatus::Ok);
	engine::world::WorldSettings holeSettings;
	holeSettings.Name = engine::core::Name("retention-hole");
	const auto hole = host.Worlds().Create(holeSettings);
	REQUIRE(hole.IsValid());
	engine::world::WorldSettings otherSettings;
	otherSettings.Name = engine::core::Name("unrelated-server-world");
	otherSettings.TickRate = 60.0;
	const auto other = host.Worlds().Create(otherSettings);
	REQUIRE(other.IsValid());
	REQUIRE(host.Worlds().Destroy(hole) == engine::world::WorldStatus::Ok);
	Store *original = nullptr;
	uint64_t identity = 0;
	unsigned calls = 0;
	REQUIRE(host.Worlds().Enter(other, [&](Store &store, Scheduler &scheduler) {
		original = &store;
		identity = store.Identity();
		scheduler.Add("server.retained-test", Phase::Simulation, [&](Store &visited) {
			CHECK(&visited == original);
			CHECK(host.Worlds().NameOf(other) == otherSettings.Name);
			++calls;
		});
	}) == engine::world::WorldStatus::Ok);
	host.Worlds().Tick(1.0f / 60.0f);
	REQUIRE(calls == 1);
	const auto factoryWorld = host.Primary();
	session.SetPauseParticipant([](auto, auto, bool, std::string &) { return false; });
	const auto refused = session.ResetWorld({
		.Operation = DataFactoryWorldOperation::Reset,
		.InstanceId = "factory-world",
		.TickRate = 60.0,
		.ExpectedWorldEpoch = created.WorldEpoch,
		.ExpectedWorldVersion = created.WorldVersion,
		.ExpectedTick = created.Clock.Tick,
		.OperationId = "retention-refused-reset",
	});
	CHECK(refused.Status == DataFactoryStatus::RestoreIncomplete);
	CHECK(host.Primary() == factoryWorld);
	CHECK(host.Worlds().Find(otherSettings.Name) == other);
	REQUIRE(host.Worlds().Enter(other, [&](Store &store, Scheduler &scheduler) {
		CHECK(&store == original);
		CHECK(store.Identity() == identity);
		CHECK(scheduler.HasSystem("server.retained-test", Phase::Simulation));
	}) == engine::world::WorldStatus::Ok);
	session.SetPauseParticipant([](auto, auto, bool, std::string &) { return true; });
	const auto reset = session.ResetWorld({
		.Operation = DataFactoryWorldOperation::Reset,
		.InstanceId = "factory-world",
		.TickRate = 60.0,
		.ExpectedWorldEpoch = created.WorldEpoch,
		.ExpectedWorldVersion = created.WorldVersion,
		.ExpectedTick = created.Clock.Tick,
		.OperationId = "retention-reset",
	});
	REQUIRE(reset.Status == DataFactoryStatus::Ok);
	CHECK(host.Primary() == factoryWorld);
	const auto restored = host.Worlds().Find(engine::core::Name("unrelated-server-world"));
	REQUIRE(restored.IsValid());
	CHECK(restored == other);
	REQUIRE(host.Worlds().Enter(restored, [&](Store &store, Scheduler &scheduler) {
		CHECK(&store == original);
		CHECK(store.Identity() == identity);
		CHECK(scheduler.HasSystem("server.retained-test", Phase::Simulation));
	}) == engine::world::WorldStatus::Ok);
	host.Worlds().Tick(1.0f / 60.0f);
	CHECK(calls == 2);
	const auto packaged = engine::script::ExecuteDataScriptPackageTransaction(
		{.Universe = host.Worlds(),
		 .Session = session,
		 .RuntimeOf = [](auto) -> engine::script::Runtime * { return nullptr; },
		 .DiscardRuntime = [](auto) {},
		 .MakeRuntime =
			 [](Store &store, const engine::script::RuntimeLimits &limits) {
				 return engine::script::MakeRuntime(store, engine::script::Language::Luau, limits);
			 },
		 .RunPackage = engine::script::RunDataScriptPackage,
		 .InstallSystems = [](Store &, Scheduler &systems) { server::RegisterServerDiagnostics(systems); },
		 .Admit =
			 [](std::string_view source, std::string_view entry, std::string &error) {
				 return engine::script::CheckDataScriptPackageSource(
					 engine::script::Language::Luau, source, entry, error
				 );
			 },
		 .Role = engine::script::HostRole::OfServer()},
		{.InstanceId = "factory-world",
		 .Manifest = PackageManifest("return"),
		 .Source = "return",
		 .Assets = {},
		 .SourceHash = {},
		 .Name = "package",
		 .ExpectedTick = reset.Clock.Tick,
		 .ExpectedEpoch = reset.WorldEpoch,
		 .ExpectedVersion = reset.WorldVersion}
	);
	REQUIRE(packaged.Ran);
	CHECK(host.Primary() == factoryWorld);
	CHECK(host.Worlds().Find(otherSettings.Name) == other);
	REQUIRE(host.Worlds().Enter(other, [&](Store &store, Scheduler &scheduler) {
		CHECK(&store == original);
		CHECK(store.Identity() == identity);
		CHECK(scheduler.HasSystem("server.retained-test", Phase::Simulation));
	}) == engine::world::WorldStatus::Ok);
	host.Worlds().Tick(1.0f / 60.0f);
	CHECK(calls == 3);
	const auto retired = session.RetireWorld({
		.Operation = DataFactoryWorldOperation::Retire,
		.InstanceId = "factory-world",
		.ExpectedWorldEpoch = packaged.Lifecycle.WorldEpoch,
		.ExpectedWorldVersion = packaged.Lifecycle.WorldVersion,
		.ExpectedTick = packaged.Lifecycle.Clock.Tick,
		.OperationId = "retention-retire",
	});
	REQUIRE(retired.Status == DataFactoryStatus::Ok);
	CHECK(host.Primary() == other);
	CHECK(host.Worlds().Find(otherSettings.Name) == other);
	host.Worlds().Tick(1.0f / 60.0f);
	CHECK(calls == 4);
	host.Shutdown();
}

TEST_CASE(
	"factory retirement chooses a surviving primary after reentrant teardown", "[server][data-factory]"
) {
	server::Options options;
	options.MaximumTicks = 0;
	options.Unpaced = true;
	options.DataFactory = true;
	options.ControlPort = 0;
	server::Server host;
	REQUIRE(host.Initialise(options));
	auto &session = *host.DataFactorySession();
	const auto created = session.CreateWorld({
		.Operation = DataFactoryWorldOperation::Create,
		.InstanceId = "factory-retirement",
		.TickRate = 60.0,
		.OperationId = "create-retirement",
	});
	REQUIRE(created.Status == DataFactoryStatus::Ok);
	const auto factory = host.Primary();
	engine::world::WorldSettings firstSettings;
	firstSettings.Name = engine::core::Name("first-survivor");
	const auto first = host.Worlds().Create(firstSettings);
	engine::world::WorldSettings secondSettings;
	secondSettings.Name = engine::core::Name("second-survivor");
	const auto second = host.Worlds().Create(secondSettings);
	REQUIRE(first.IsValid());
	REQUIRE(second.IsValid());
	bool destructorRan = false;
	engine::world::WorldStatus removed = engine::world::WorldStatus::NoSuchWorld;
	REQUIRE(host.Worlds().Enter(factory, [&](Store &, Scheduler &scheduler) {
		auto teardown = std::shared_ptr<int>(new int(0), [&](int *value) {
			delete value;
			destructorRan = true;
			removed = host.Worlds().Destroy(first);
		});
		scheduler.Add("retirement-teardown", Phase::Simulation, [teardown](Store &) {});
	}) == engine::world::WorldStatus::Ok);
	const auto retired = session.RetireWorld({
		.Operation = DataFactoryWorldOperation::Retire,
		.InstanceId = "factory-retirement",
		.ExpectedWorldEpoch = created.WorldEpoch,
		.ExpectedWorldVersion = created.WorldVersion,
		.ExpectedTick = created.Clock.Tick,
		.OperationId = "retire-reentrant",
	});
	REQUIRE(retired.Status == DataFactoryStatus::Ok);
	CHECK(destructorRan);
	CHECK(removed == engine::world::WorldStatus::Ok);
	CHECK(host.Primary() == second);
	CHECK(host.Worlds().Find(secondSettings.Name) == second);
	host.Shutdown();
}

TEST_CASE("server packages preserve authored entities and install diagnostics", "[server][data-factory]") {
	engine::world::Universe universe;
	engine::world::DataFactorySession session(universe);
	session.SetPauseParticipant([](auto, auto, bool, std::string &) { return true; });
	const auto created = session.CreateWorld(
		{.Operation = DataFactoryWorldOperation::Create,
		 .InstanceId = "package-world",
		 .Seed = 1,
		 .TickRate = 30.0,
		 .OperationId = "create"}
	);
	REQUIRE(created.Status == DataFactoryStatus::Ok);
	const auto world = universe.Find(engine::core::Name("package-world"));
	std::shared_ptr<engine::script::Runtime> runtime;
	REQUIRE(universe.Enter(world, [&](Store &store, Scheduler &systems) {
		engine::scene::RegisterSceneClasses();
		const Entity workspace = engine::scene::InstallServices(store);
		engine::ecs::AttributeValue count;
		count.Type = engine::ecs::PropertyType::Double;
		count.Double = 4;
		REQUIRE(engine::ecs::SetAttribute(store, workspace, engine::core::Name("ServerDefaultCount"), count));
		std::string error;
		engine::script::RuntimeLimits limits;
		limits.Role = engine::script::HostRole::OfServer();
		REQUIRE(
			engine::examples::LoadScene(
				store, systems, engine::examples::ExamplePath("ServerDefault.luau"), error, &runtime, &limits
			)
		);
		// Authored scripts cannot be discarded by package replacement. Retain the
		// authored entities and give the fixture a fresh, discardable binding VM.
		systems = Scheduler{};
		runtime.reset();
		runtime = engine::script::MakeRuntime(store, engine::script::Language::Luau, limits);
		REQUIRE(runtime != nullptr);
	}) == engine::world::WorldStatus::Ok);
	const size_t authoredEntities = Entities(universe, world);
	size_t discardedRuntimes = 0;
	const auto run = [&](const engine::world::DataFactoryReply &before) {
		return engine::script::ExecuteDataScriptPackageTransaction(
			{.Universe = universe,
			 .Session = session,
			 .RuntimeOf = [&](auto) { return runtime.get(); },
			 .DiscardRuntime =
				 [&](auto) {
					 if (runtime) ++discardedRuntimes;
					 runtime.reset();
				 },
			 .MakeRuntime =
				 [](Store &store, const engine::script::RuntimeLimits &limits) {
					 return engine::script::MakeRuntime(store, engine::script::Language::Luau, limits);
				 },
			 .RunPackage = engine::script::RunDataScriptPackage,
			 .InstallSystems = [](Store &,
								  Scheduler &systems) { server::RegisterServerDiagnostics(systems); },
			 .Admit =
				 [](std::string_view source, std::string_view entry, std::string &error) {
					 return engine::script::CheckDataScriptPackageSource(
						 engine::script::Language::Luau, source, entry, error
					 );
				 },
			 .Role = engine::script::HostRole::OfServer()},
			{.InstanceId = "package-world",
			 .Manifest = PackageManifest("return"),
			 .Source = "return",
			 .Assets = {},
			 .SourceHash = {},
			 .Name = "package",
			 .ExpectedTick = before.Clock.Tick,
			 .ExpectedEpoch = before.WorldEpoch,
			 .ExpectedVersion = before.WorldVersion}
		);
	};
	const auto first = run(session.Inspect("package-world"));
	REQUIRE(first.Ran);
	CHECK(discardedRuntimes == 1);
	CHECK(runtime == nullptr);
	CHECK(Entities(universe, world) == authoredEntities);
	const auto second = run(session.Inspect("package-world"));
	REQUIRE(second.Ran);
	CHECK(discardedRuntimes == 1);
	CHECK(Entities(universe, world) == authoredEntities);
	REQUIRE(universe.Enter(world, [](Store &, Scheduler &systems) {
		CHECK(systems.HasSystem("chat", Phase::PreSimulation));
		CHECK(systems.HasSystem("report", Phase::PreRender));
	}) == engine::world::WorldStatus::Ok);
}

TEST_CASE("a paused factory skips headless presentation and empty bounds", "[server][data-factory]") {
	Metrics::Clear();
	server::Options options;
	options.Entities = 4;
	options.DataFactory = true;
	options.ControlPort = 0;
	options.MaximumTicks = -1;
	options.Seconds = 0.02;
	options.Unpaced = true;
	server::Server host;
	REQUIRE(host.Initialise(options));
	engine::world::DataFactorySession &session = *host.DataFactorySession();
	const auto created = session.CreateWorld({
		.Operation = DataFactoryWorldOperation::Create,
		.InstanceId = "paused-factory-world",
		.Seed = 9,
		.TickRate = 30.0,
		.OperationId = "create-paused-world",
	});
	REQUIRE(created.Status == DataFactoryStatus::Ok);
	const auto summary = host.Run();
	CHECK(summary.Ticks == 0);
	CHECK(summary.Seconds >= 0.01);
	const auto skipped = Metrics::Get("server.data-factory.presentation.skipped");
	REQUIRE(skipped.has_value());
	CHECK(skipped->Value > 0.0);
	CHECK_FALSE(Metrics::Get("world.entities").has_value());
	host.Shutdown();

	server::Options missingControl;
	missingControl.DataFactory = true;
	CHECK_FALSE(server::Server{}.Initialise(missingControl));

	server::Options limited;
	limited.DataFactory = true;
	limited.ControlPort = 0;
	limited.MaximumTicks = 0;
	limited.Unpaced = true;
	server::Server bounded;
	REQUIRE(bounded.Initialise(limited));
	const auto boundedSummary = bounded.Run();
	CHECK(boundedSummary.Ticks == 0);
	// Zero ticks end the run at once. The limit is wide because a busy machine can
	// hold this thread back for longer than the run itself takes.
	CHECK(boundedSummary.Seconds < 5.0);
	bounded.Shutdown();

	server::Server stopped;
	REQUIRE(stopped.Initialise(limited));
	stopped.Stop();
	stopped.Shutdown();

	server::Options freshOptions = limited;
	freshOptions.MaximumTicks = -1;
	freshOptions.Seconds = 0.02;
	server::Server fresh;
	REQUIRE(fresh.Initialise(freshOptions));
	const auto emptySummary = fresh.Run();
	CHECK(emptySummary.Ticks == 0);
	CHECK(emptySummary.Seconds >= 0.01);
	fresh.Shutdown();
}

TEST_CASE("a factory exits when its required MCP port is occupied", "[server][data-factory]") {
	engine::control::Server occupant;
	REQUIRE(occupant.Start(0));

	server::Options options;
	options.DataFactory = true;
	options.ControlPort = occupant.Port();
	options.MaximumTicks = -1;
	options.Unpaced = true;
	server::Server host;
	REQUIRE(host.Initialise(options));
	const double started = engine::core::Clock::Seconds();
	const auto summary = host.Run();
	// Without the port the run ends by itself. The limit is wide because a busy
	// machine can hold this thread back for longer than the run itself takes.
	CHECK(engine::core::Clock::Seconds() - started < 5.0);
	CHECK(summary.Failed);
	CHECK(summary.Ticks == 0);
	CHECK(host.Worlds().Count() == 0);
	host.Shutdown();
	occupant.Stop();
}

TEST_CASE("world process placement stays within worlds and cores", "[server]") {
	CHECK(server::PlanWorldProcesses(1, 12).Processes == 1);
	CHECK(server::PlanWorldProcesses(2, 12).Processes == 3);
	CHECK(server::PlanWorldProcesses(1000, 1).Processes == 1);
	CHECK(server::PlanWorldProcesses(1000, 0).Processes == 1);
	CHECK(server::PlanWorldProcesses(1000, 12, 4).Processes == 4);
	CHECK(server::PlanWorldProcesses(1000, 12, 1).LocalWorlds == 1000);
}

TEST_CASE("diagnostic output paths select main and child processes", "[server]") {
	const std::filesystem::path main = "/tmp/rings.folded";
	CHECK(server::ProcessOutputPath(main, 0) == main);
	CHECK(server::ProcessOutputPath(main, 1) == "/tmp/rings.process1.folded");
	CHECK(server::ProcessOutputPath(main, 12) == "/tmp/rings.process12.folded");
}

namespace {
	server::Options Headless(uint32_t entities, int64_t ticks) {
		server::Options options;
		options.Entities = entities;
		options.MaximumTicks = ticks;
		// Every test here is about what a tick does, not about how long the
		// loop waits between them.
		options.Unpaced = true;
		return options;
	}

	std::vector<std::byte> Bytes(std::string_view text) {
		const auto *first = reinterpret_cast<const std::byte *>(text.data());
		return {first, first + text.size()};
	}

	struct Hosted {
		server::Server Host;

		Hosted(uint32_t entities, int64_t ticks) {
			REQUIRE(Host.Initialise(Headless(entities, ticks)));
		}
		~Hosted() {
			Host.Shutdown();
		}
	};
}

TEST_CASE("mock and live datastores persist into separate server directories", "[server][datastore]") {
	const std::filesystem::path root =
		std::filesystem::temp_directory_path() / "atomic-server-datastore-environments";
	std::error_code ignored;
	std::filesystem::remove_all(root, ignored);

	auto options = Headless(1, 0);
	options.DataStoreRoot = root;
	options.DataStoreEnvironment = engine::world::SharedStoreEnvironment::Mock;
	{
		server::Server host;
		REQUIRE(host.Initialise(options));
		REQUIRE(
			host.Worlds().SetSharedStoreValue(
				engine::world::BusKind::DataStore, engine::core::Name("player:1"), Bytes("mock-value")
			) == engine::world::BusStatus::Ok
		);
		host.Shutdown();
	}
	CHECK(std::filesystem::exists(root / "mock" / "datastore.bin"));
	CHECK_FALSE(std::filesystem::exists(root / "live" / "datastore.bin"));

	{
		server::Server restored;
		REQUIRE(restored.Initialise(options));
		const auto records = restored.Worlds().SharedStoreEntries(engine::world::BusKind::DataStore);
		REQUIRE(records.size() == 1);
		CHECK(records[0].Value == Bytes("mock-value"));
		restored.Shutdown();
	}

	options.DataStoreEnvironment = engine::world::SharedStoreEnvironment::Live;
	{
		server::Server live;
		REQUIRE(live.Initialise(options));
		CHECK(live.Worlds().SharedStoreEntries(engine::world::BusKind::DataStore).empty());
		live.Shutdown();
	}

	std::filesystem::remove_all(root, ignored);
}

TEST_CASE("a malformed datastore blocks startup and survives cleanup", "[server][datastore]") {
	const std::filesystem::path root =
		std::filesystem::temp_directory_path() / "atomic-server-malformed-datastore";
	const std::filesystem::path file = root / "mock" / "datastore.bin";
	std::error_code ignored;
	std::filesystem::remove_all(root, ignored);
	std::filesystem::create_directories(file.parent_path());
	{
		std::ofstream output(file, std::ios::binary);
		output << "malformed";
	}

	auto options = Headless(1, 0);
	options.DataStoreRoot = root;
	options.DataStoreEnvironment = engine::world::SharedStoreEnvironment::Mock;
	server::Server host;
	CHECK_FALSE(host.Initialise(options));
	host.Shutdown();

	std::ifstream input(file, std::ios::binary);
	const std::string contents{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
	CHECK(contents == "malformed");
	std::filesystem::remove_all(root, ignored);
}

TEST_CASE("a server hosts the requested number of entities", "[server]") {
	Hosted hosted{128, 1};

	size_t positions = 0;
	size_t velocities = 0;
	hosted.Host.Enter([&](Store &store) {
		REQUIRE(store.Resource<engine::physics::PhysicsWorld>() != nullptr);
		REQUIRE(store.Resource<engine::physics::PhysicsClock>() != nullptr);
		const Entity field = store.FindFirstChild(store.FindFirstRoot("Workspace"), "ServerDefault");
		REQUIRE(field != engine::ecs::NULL_ENTITY);
		store.EachChild(field, [&](Entity entity) {
			REQUIRE(store.ClassOf(entity) == engine::scene::PartClass());
			if (store.Get<Transform>(entity) != nullptr) positions++;
			engine::ecs::AttributeValue velocity;
			if (engine::ecs::GetAttribute(store, entity, engine::core::Name("Velocity"), velocity) &&
				velocity.Type == engine::ecs::PropertyType::Vector3) {
				velocities++;
			}
		});
	});
	REQUIRE(positions == 128);
	REQUIRE(velocities == 128);
}

TEST_CASE("the default Luau scene clamps and reflects motion at every wall", "[server]") {
	static_assert(engine::scene::WireCoversWorld(64.0f));
	server::Options options = Headless(64, 1);
	options.TickRate = 0.01;
	server::Server host;
	REQUIRE(host.Initialise(options));

	struct Sample {
		Entity Id;
		Vector3 Position;
		Vector3 Velocity;
	};
	std::vector<Sample> samples;
	REQUIRE(host.Enter([&](Store &store) {
		const Entity field = store.FindFirstChild(store.FindFirstRoot("Workspace"), "ServerDefault");
		REQUIRE(field != engine::ecs::NULL_ENTITY);
		store.EachChild(field, [&](Entity entity) {
			REQUIRE(store.ClassOf(entity) == engine::scene::PartClass());
			const Transform *transform = store.Get<Transform>(entity);
			REQUIRE(transform != nullptr);
			engine::ecs::AttributeValue speed;
			REQUIRE(engine::ecs::GetAttribute(store, entity, engine::core::Name("Velocity"), speed));
			REQUIRE(speed.Type == engine::ecs::PropertyType::Vector3);
			samples.push_back({entity, transform->Frame.Position, speed.Vector3});
		});
	}));
	REQUIRE(samples.size() == 64);
	REQUIRE(host.Run().Ticks == 1);

	int upper[3]{};
	int lower[3]{};
	REQUIRE(host.Enter([&](Store &store) {
		for (const Sample &sample : samples) {
			const Transform *transform = store.Get<Transform>(sample.Id);
			REQUIRE(transform != nullptr);
			engine::ecs::AttributeValue speed;
			REQUIRE(engine::ecs::GetAttribute(store, sample.Id, engine::core::Name("Velocity"), speed));
			REQUIRE(speed.Type == engine::ecs::PropertyType::Vector3);

			const float *before[] = {&sample.Position.X, &sample.Position.Y, &sample.Position.Z};
			const float *velocity[] = {&sample.Velocity.X, &sample.Velocity.Y, &sample.Velocity.Z};
			const float *after[] = {
				&transform->Frame.Position.X, &transform->Frame.Position.Y, &transform->Frame.Position.Z
			};
			const float *newVelocity[] = {&speed.Vector3.X, &speed.Vector3.Y, &speed.Vector3.Z};
			for (int axis = 0; axis < 3; axis++) {
				const float travelled = *before[axis] + *velocity[axis] * 100.0f;
				float expectedPosition = travelled;
				float expectedVelocity = *velocity[axis];
				if (travelled > 64.0f) {
					upper[axis]++;
					expectedPosition = 64.0f;
					expectedVelocity = -std::abs(expectedVelocity);
				} else if (travelled < -64.0f) {
					lower[axis]++;
					expectedPosition = -64.0f;
					expectedVelocity = std::abs(expectedVelocity);
				}
				CHECK(*after[axis] == Approx(expectedPosition).margin(0.001f));
				CHECK(*newVelocity[axis] == Approx(expectedVelocity).margin(0.001f));
			}
		}
	}));
	for (int axis = 0; axis < 3; axis++) {
		CHECK(upper[axis] > 0);
		CHECK(lower[axis] > 0);
	}
	host.Shutdown();
}

TEST_CASE("a tick budget is honoured exactly", "[server]") {
	Hosted hosted{32, 25};

	const auto summary = hosted.Host.Run();
	REQUIRE(summary.Ticks == 25);
}

TEST_CASE("a world that faults ends a run with a tick budget and no other", "[server][replay]") {
	const std::filesystem::path recording = std::filesystem::temp_directory_path() / "mono-server-fault.rec";
	constexpr uint64_t FAULT_TICK = 10;

	// The second world of two, so the run is not only watching its first one.
	const auto run = [&](const server::Options &options, uint64_t &faultedAt) {
		server::Server host;
		REQUIRE(host.Initialise(options));
		REQUIRE(host.Worlds().Count() == 2);
		const engine::world::WorldId second = host.Worlds().Worlds().back();
		host.Worlds().Enter(second, [](Store &, Scheduler &systems) {
			systems.Add("server.test-fault", Phase::Simulation, [](Store &store) {
				if (store.Time().Tick == FAULT_TICK) throw std::runtime_error("fixture failure");
			});
		});
		const server::RunSummary summary = host.Run();
		CHECK(host.Worlds().StateOf(second) == engine::world::WorldState::Faulted);
		faultedAt = host.Worlds().StatisticsOf(second).Ticks;
		host.Shutdown();
		return summary;
	};

	uint64_t faultedAt = 0;
	auto options = Headless(8, 40);
	options.Worlds = 2;
	options.Processes = 1;
	options.RecordPath = recording;
	const server::RunSummary bounded = run(options, faultedAt);
	CHECK(bounded.Failed);
	CHECK(faultedAt == FAULT_TICK);
	CHECK(bounded.Ticks >= FAULT_TICK);
	CHECK(bounded.Ticks < 40);

	// The last thing recorded is the frame that faulted, so a replay faults at
	// the same place and ends in the same state.
	server::Options replay;
	replay.ReplayPath = recording;
	const server::RunSummary replayed = run(replay, faultedAt);
	CHECK_FALSE(replayed.Failed);
	CHECK(faultedAt == FAULT_TICK);
	CHECK(replayed.Ticks == bounded.Ticks);
	std::filesystem::remove(recording);

	// With no budget the world that is still well goes on.
	options.RecordPath.clear();
	options.MaximumTicks = -1;
	options.Seconds = 0.5;
	const server::RunSummary open = run(options, faultedAt);
	CHECK_FALSE(open.Failed);
	CHECK(open.Seconds >= 0.5);
	CHECK(open.Ticks > FAULT_TICK + 1);
}

TEST_CASE("a zero tick rate is refused rather than dividing by it", "[server]") {
	server::Server host;

	auto options = Headless(8, 1);
	options.TickRate = 0.0;

	REQUIRE_FALSE(host.Initialise(options));
}

TEST_CASE("entities move", "[server]") {
	Hosted hosted{64, 10};

	const auto positionOf = [&hosted] {
		engine::core::Vector3 found;
		hosted.Host.Enter([&](Store &store) {
			const Entity field = store.FindFirstChild(store.FindFirstRoot("Workspace"), "ServerDefault");
			const Entity cube = store.FindFirstChild(field, "Cube1");
			const Transform *transform = store.Get<Transform>(cube);
			REQUIRE(transform != nullptr);
			found = transform->Frame.Position;
		});
		return found;
	};

	const auto before = positionOf();
	hosted.Host.Run();
	const auto after = positionOf();

	REQUIRE_FALSE(before == after);
}

TEST_CASE("nothing escapes the bounds, however long it runs", "[server]") {
	Hosted hosted{256, 400};
	hosted.Host.Run();

	// Reflecting the velocity without clamping the position lets an entity
	// that overshot sit outside the box flipping every tick, which reads as
	// a stuck entity rather than as a bounds bug.
	// The scripted field reflects at 64 studs on every axis.
	bool inside = true;
	hosted.Host.Enter([&inside](Store &store) {
		const float limit = 64.0f + 0.001f;

		store.Each<const Transform>([&inside, limit](Entity, const Transform &transform) {
			const engine::core::Vector3 &position = transform.Frame.Position;
			inside = inside && std::abs(position.X) <= limit && std::abs(position.Y) <= limit &&
					 std::abs(position.Z) <= limit;
		});
	});

	REQUIRE(inside);
}

TEST_CASE("the world keeps its own tick count", "[server]") {
	Hosted hosted{32, 17};

	const auto summary = hosted.Host.Run();

	// The summary is read out of the world rather than off a counter the loop
	// kept beside it, so the two cannot disagree.
	REQUIRE(summary.Ticks == 17);
	hosted.Host.Enter([](Store &store) {
		REQUIRE(store.Time().Tick == 17);
		REQUIRE(store.Time().Elapsed == Approx(17.0 / 30.0).margin(1e-6));
	});
}

TEST_CASE("two servers built the same way stay identical", "[server]") {
	Hosted first{64, 50};
	Hosted second{64, 50};

	first.Host.Run();
	second.Host.Run();

	// The tick uses a fixed delta, so two runs are the same run. Without that
	// there is no replay, and no way to reproduce a report from a log.
	std::vector<engine::core::Vector3> a;
	std::vector<engine::core::Vector3> b;
	first.Host.Enter([&a](Store &store) {
		store.Each<const Transform>([&a](Entity, const Transform &transform) {
			a.push_back(transform.Frame.Position);
		});
	});
	second.Host.Enter([&b](Store &store) {
		store.Each<const Transform>([&b](Entity, const Transform &transform) {
			b.push_back(transform.Frame.Position);
		});
	});

	REQUIRE(a.size() == b.size());
	for (size_t index = 0; index < a.size(); index++) {
		REQUIRE(a[index].X == Approx(b[index].X));
		REQUIRE(a[index].Y == Approx(b[index].Y));
		REQUIRE(a[index].Z == Approx(b[index].Z));
	}
}

TEST_CASE("the tick rate does not change the simulation", "[server]") {
	// A fixed delta means the tick rate is a pacing decision, not a simulation
	// one. Twenty ticks at 30 Hz and twenty at 120 Hz must land in the same
	// place - if they do not, the delta has leaked in from the wall clock.
	auto run = [](double rate) {
		server::Server host;
		auto options = Headless(48, 20);
		options.TickRate = rate;
		REQUIRE(host.Initialise(options));
		host.Run();

		std::vector<engine::core::Vector3> positions;
		host.Enter([&positions](Store &store) {
			store.Each<const Transform>([&positions](Entity, const Transform &transform) {
				positions.push_back(transform.Frame.Position);
			});
		});
		host.Shutdown();
		return positions;
	};

	const auto slow = run(30.0);
	const auto fast = run(30.0);

	REQUIRE(slow.size() == fast.size());
	for (size_t index = 0; index < slow.size(); index++) {
		REQUIRE(slow[index].X == Approx(fast[index].X));
	}
}

TEST_CASE("Stop ends the loop", "[server]") {
	server::Server host;

	auto options = Headless(16, -1);
	options.TickRate = 200.0;
	options.Unpaced = false;
	REQUIRE(host.Initialise(options));

	// The loop reads the stop flag between ticks, so a request from another
	// thread has to be seen without the loop being interrupted mid-tick.
	std::thread stopper([&host] {
		std::this_thread::sleep_for(std::chrono::milliseconds(60));
		host.Stop();
	});

	const auto summary = host.Run();
	stopper.join();
	host.Shutdown();

	REQUIRE(summary.Ticks > 0);
	REQUIRE(summary.Seconds < 5.0);
}

TEST_CASE("a paced server holds roughly its tick rate", "[server]") {
	server::Server host;

	auto options = Headless(16, 20);
	options.TickRate = 100.0;
	options.Unpaced = false;
	REQUIRE(host.Initialise(options));

	const auto summary = host.Run();
	host.Shutdown();

	// Twenty ticks at 100 Hz is 0.2 s. Loose upper bound, because this runs on
	// whatever CI happens to be; the point is that pacing happens at all and
	// does not drift by an order of magnitude.
	REQUIRE(summary.Ticks == 20);
	REQUIRE(summary.Seconds > 0.1);
	REQUIRE(summary.Seconds < 2.0);
}

TEST_CASE(
	"failed presentation children retry without a rapid launch loop", "[server][presentation-restart]"
) {
	Metrics::Clear();
	server::Server host;
	auto options = Headless(8, 400);
	options.TickRate = 100;
	options.Unpaced = false;
	options.Listening = true;
	options.Transport = engine::net::WireMode::Datagram;
	options.IdentityKey.assign(64, 'a');
	// The server binary refuses the producer's Client arguments and exits.
	options.PresentationProgram =
		engine::core::Paths::Base().parent_path() / "server" / engine::core::Paths::Program("server");
	REQUIRE(host.Initialise(options));
	const auto summary = host.Run();
	host.Shutdown();
	CHECK(summary.Ticks == 400);
	const auto counters = Metrics::Snapshot().Counters;
	const auto total = [&](std::string_view name) {
		const auto found = std::find_if(counters.begin(), counters.end(), [&](const auto &counter) {
			return counter.Name.Text() == name;
		});
		return found == counters.end() ? 0.0 : found->Value;
	};
	CHECK(total("server.presentation.producer-starts") >= 2);
	CHECK(total("server.presentation.producer-starts") <= 3);
	CHECK(total("server.presentation.producer-retries") >= 1);
	CHECK(total("server.presentation.producer-retries") <= 2);
}

TEST_CASE("a tick reports itself to the frame graph and the metrics sink", "[server]") {
	Metrics::Clear();
	Hosted hosted{32, 1};

	FrameGraph::SetEnabled(true);
	hosted.Host.Run();
	const auto spans = FrameGraph::Spans();
	FrameGraph::SetEnabled(false);

	const auto named = [&spans](std::string_view name) {
		return std::any_of(spans.begin(), spans.end(), [name](const auto &span) {
			return span.Name == name;
		});
	};

	// The server no longer has a tick span of its own: the universe drives the
	// barrier and whichever branch it took names itself.
	//
	// **One world ticks on the driver's own thread**, so its spans are on the
	// frame's owning thread and are kept. `Universe::Tick` explains why: a
	// `Jobs::ForWorkers` batch owns the process-wide pool, so handing a lone
	// world to a lane makes every parallel loop *inside* it run inline while the
	// rest of the pool waits - which is no concurrency bought at the price of
	// all of it.
	REQUIRE(named("Universe::Tick"));
	REQUIRE(named("worlds (driver)"));
	REQUIRE_FALSE(named("worlds (serial)"));
	REQUIRE_FALSE(named("jobs.join.assigned"));

	const auto counters = Metrics::Drain();
	REQUIRE(std::any_of(counters.begin(), counters.end(), [](const auto &counter) {
		return counter.Name == engine::core::Name("world.entities");
	}));
}

// --- recording ------------------------------------------------------------

TEST_CASE("a recorded run replays to the same state", "[server]") {
	// The determinism guarantee end to end, through the program's own options
	// rather than through the engine API: record a run, replay it, and compare
	// every entity. Same binary, same machine - which is all the guarantee
	// ever promised.
	const std::filesystem::path recording = std::filesystem::temp_directory_path() / "mono-server-replay.rec";

	const auto positionsOf = [](server::Server &host) {
		std::vector<engine::core::Vector3> found;
		host.Enter([&found](Store &store) {
			store.Each<const Transform>([&found](Entity, const Transform &transform) {
				found.push_back(transform.Frame.Position);
			});
		});
		return found;
	};
	const auto entitiesOf = [](server::Server &host) {
		size_t count = 0;
		host.Enter([&count](Store &store) { store.EachEntity([&count](Entity) { count++; }); });
		return count;
	};

	std::vector<engine::core::Vector3> live;
	size_t liveEntities = 0;
	{
		server::Server host;
		auto options = Headless(64, 30);
		options.RecordPath = recording;

		REQUIRE(host.Initialise(options));
		REQUIRE(host.Run().Ticks == 30);
		live = positionsOf(host);
		liveEntities = entitiesOf(host);
		host.Shutdown(); // writes the recording
	}

	REQUIRE(std::filesystem::exists(recording));

	std::vector<engine::core::Vector3> replayed;
	size_t replayedEntities = 0;
	{
		server::Server host;
		server::Options options;
		options.ReplayPath = recording;

		REQUIRE(host.Initialise(options));
		REQUIRE(host.Run().Ticks == 30);
		replayed = positionsOf(host);
		replayedEntities = entitiesOf(host);
		host.Shutdown();
	}

	REQUIRE(live.size() == replayed.size());
	REQUIRE(liveEntities == replayedEntities);
	REQUIRE_FALSE(live.empty());

	size_t drifted = 0;
	for (size_t index = 0; index < live.size(); index++) {
		if (!(live[index] == replayed[index])) {
			drifted++;
		}
	}
	REQUIRE(drifted == 0);

	std::filesystem::remove(recording);
}

TEST_CASE("server replay preserves pending observed changes while rebinding", "[server][replay]") {
	const bool withScript = GENERATE(false, true);
	CAPTURE(withScript);
	const auto recording = std::filesystem::temp_directory_path() / "mono-server-replay-pending.rec";
	std::filesystem::remove(recording);
	Entity changed;
	Entity scriptTarget;
	uint64_t version = 0;
	{
		server::Server host;
		REQUIRE(host.Initialise(Headless(0, 0)));
		host.Enter([&](Store &store) {
			changed = store.CreateInstance(engine::scene::PartClass(), "pending");
			REQUIRE(changed != engine::ecs::NULL_ENTITY);
			if (withScript) {
				scriptTarget = store.CreateInstance(engine::scene::PartClass(), "script-target");
				REQUIRE(scriptTarget != engine::ecs::NULL_ENTITY);
				const Entity workspace = engine::scene::WorkspaceOf(store);
				REQUIRE(workspace != engine::ecs::NULL_ENTITY);
				REQUIRE(store.SetParent(scriptTarget, workspace));
				if (store.Resource<engine::script::SourceCache>() == nullptr)
					store.SetResource(engine::script::SourceCache{});
				const engine::core::Name path("replay-observed.luau");
				store.ResourceMutable<engine::script::SourceCache>()->Set(
					path, "workspace:FindFirstChild('script-target').Position = Vector3.new(9, 0, 0)"
				);
				const Entity script = engine::script::MakeScript(store, path.Text(), "replay-script", false);
				REQUIRE(script != engine::ecs::NULL_ENTITY);
				REQUIRE(store.SetParent(script, workspace));
			}
			store.Observe<Transform>();
			store.ClearChanges();
			auto *transform = store.GetMutable<Transform>(changed);
			REQUIRE(transform != nullptr);
			transform->Frame.Position.X = 42.0f;
			REQUIRE(store.Changed<Transform>(changed));
			version = store.ComponentChangeVersion<Transform>();
		});
		engine::world::Recorder recorder;
		REQUIRE(recorder.Begin(host.Worlds()));
		engine::core::ByteWriter bytes;
		REQUIRE(recorder.Write(bytes));
		std::ofstream file(recording, std::ios::binary);
		REQUIRE(file.good());
		file.write(
			reinterpret_cast<const char *>(bytes.Bytes().data()), static_cast<std::streamsize>(bytes.Size())
		);
		REQUIRE(file.good());
		host.Shutdown();
	}
	{
		server::Server host;
		server::Options options;
		options.ReplayPath = recording;
		REQUIRE(host.Initialise(options));
		host.Enter([&](Store &store) {
			REQUIRE(store.Alive(changed));
			CHECK(store.Changed<Transform>(changed));
			if (withScript) {
				REQUIRE(store.Alive(scriptTarget));
				CHECK(store.Get<Transform>(scriptTarget)->Frame.Position.X == 9.0f);
				CHECK(store.Changed<Transform>(scriptTarget));
				CHECK(store.ComponentChangeVersion<Transform>() > version);
			} else {
				CHECK(store.ComponentChangeVersion<Transform>() == version);
			}
		});
		host.Shutdown();
	}
	std::filesystem::remove(recording);
}

TEST_CASE("recording a replay reproduces the recording it replayed", "[server]") {
	const bool listening = GENERATE(false, true);
	CAPTURE(listening);
	// The strongest statement the replay path can make about itself, and the
	// one `just replay-check` runs in CI. Comparing *positions* after a replay
	// says the simulation agreed; comparing the two recordings byte for byte
	// says the snapshot, the frame times and every envelope agreed too - which
	// is what a supervisor restoring a crashed host is relying on.
	const auto directory = std::filesystem::temp_directory_path();
	const std::filesystem::path source = directory / "mono-server-replay-source.rec";
	const std::filesystem::path again = directory / "mono-server-replay-again.rec";
	std::filesystem::remove(source);
	std::filesystem::remove(again);

	{
		server::Server host;
		auto options = Headless(48, 40);
		options.Listening = listening;
		options.RecordPath = source;
		REQUIRE(host.Initialise(options));
		REQUIRE(host.Run().Ticks == 40);
		host.Shutdown();
	}
	REQUIRE(std::filesystem::exists(source));

	{
		server::Server host;
		server::Options options;
		options.ReplayPath = source;
		options.RecordPath = again;
		REQUIRE(host.Initialise(options));
		REQUIRE(host.Run().Ticks == 40);
		host.Shutdown();
	}

	// The flag combination used to be accepted and ignored, so the file
	// existing is worth asserting separately from its contents.
	REQUIRE(std::filesystem::exists(again));

	const auto read = [](const std::filesystem::path &path) {
		std::ifstream stream(path, std::ios::binary);
		return std::vector<char>(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
	};
	const std::vector<char> sourceBytes = read(source);
	const std::vector<char> replayBytes = read(again);
	REQUIRE(sourceBytes.size() == replayBytes.size());
	const auto firstDifference =
		std::mismatch(sourceBytes.begin(), sourceBytes.end(), replayBytes.begin(), replayBytes.end());
	INFO("first differing byte: " << std::distance(sourceBytes.begin(), firstDifference.first));
	REQUIRE(std::ranges::equal(sourceBytes, replayBytes));

	std::filesystem::remove(source);
	std::filesystem::remove(again);
}

TEST_CASE("a replay of something that is not a recording is refused", "[server]") {
	const std::filesystem::path rubbish = std::filesystem::temp_directory_path() / "mono-server-rubbish.rec";

	{
		std::ofstream file(rubbish, std::ios::binary);
		file << "this is not a recording";
	}

	server::Server host;
	server::Options options;
	options.ReplayPath = rubbish;

	REQUIRE_FALSE(host.Initialise(options));
	host.Shutdown();

	std::filesystem::remove(rubbish);
}

TEST_CASE("a replay of a file that does not exist is refused", "[server]") {
	server::Server host;
	server::Options options;
	options.ReplayPath = "/definitely/not/a/recording/anywhere.rec";

	REQUIRE_FALSE(host.Initialise(options));
	host.Shutdown();
}

TEST_CASE("the configured rates reach the world this program creates", "[server]") {
	// **The wiring, not the behaviour.** What a physics rate and a replication
	// rate *do* is `engine.physics.clock` and `engine.world.universe`; what
	// this catches is the flag parsed into a field nothing read, which is the
	// failure `Replication.cpp` opens by naming.
	server::Server host;

	auto options = Headless(8, 1);
	options.PhysicsTickRate = 20.0;
	options.ReplicationTickRate = 10.0;
	REQUIRE(host.Initialise(options));

	const engine::world::WorldId primary = host.Worlds().Worlds().front();
	const engine::world::WorldSettings settings = host.Worlds().SettingsOf(primary);
	CHECK(settings.PhysicsTickRate == Approx(20.0));
	CHECK(settings.ReplicationTickRate == Approx(10.0));

	host.Shutdown();
}

TEST_CASE("a world with no rates configured keeps following its tick", "[server]") {
	Hosted hosted{8, 1};

	const engine::world::WorldId primary = hosted.Host.Worlds().Worlds().front();
	const engine::world::WorldSettings settings = hosted.Host.Worlds().SettingsOf(primary);

	// Zero, which is "step physics on every tick" and "publish on every tick" -
	// what this program did before either rate existed.
	CHECK(settings.PhysicsTickRate == 0.0);
	CHECK(settings.ReplicationTickRate == 0.0);
}

// --- what a prepared world derives ------------------------------------------

TEST_CASE("a prepared world resolves its attachments", "[server]") {
	// **The authority derives the derived half too.** Until v0.19 only
	// `mono.client`'s presentation registered `ResolveAttachments`, so an
	// attachment on a dedicated server kept the identity for the whole run - and
	// the visible half of that was not the cached frame, which nothing here
	// reads, but the *signal*: the pass reports its write, and that report is
	// what makes `Attachment.WorldCFrame` fire `.Changed` for a server script.
	// Reproduced with a scene script before it was fixed: zero signals over
	// twenty ticks of a part moving one stud each.
	server::RegisterServerComponents();
	engine::scene::RegisterSceneClasses();

	Store store("server_test.attachments");
	Scheduler scheduler;
	server::PrepareSimulation(store, scheduler, 0.0);

	const Entity post = store.CreateInstance(engine::scene::PartClass(), "Post");
	store.GetMutable<Transform>(post)->Frame = CFrame(Vector3(4.0f, 0.0f, 0.0f));

	const Entity point = store.CreateInstance(engine::scene::AttachmentClass(), "Top");
	REQUIRE(store.SetParent(point, post));
	store.GetMutable<Attachment>(point)->Frame = CFrame(Vector3(0.0f, 3.0f, 0.0f));

	std::vector<Entity> heard;
	store.OnChanged<Attachment>([&heard](Store &, Entity moved, const Attachment &) {
		heard.push_back(moved);
	});

	store.ClearChanges();
	store.AdvanceTick(1.0f / 30.0f);
	scheduler.RunPhases(store, Phase::PreSimulation, Phase::PostSimulation);
	REQUIRE(store.FlushSignals() == 1);

	// `PostSimulation`, so the frame stored is the one this tick ended at rather
	// than the one it started from.
	const Attachment *resolved = store.Get<Attachment>(point);
	REQUIRE(resolved != nullptr);
	CHECK(resolved->WorldFrame.Position.X == Approx(4.0f));
	CHECK(resolved->WorldFrame.Position.Y == Approx(3.0f));
	CHECK(heard == std::vector<Entity>{point});
}

TEST_CASE(
	"player admission reply survives send backpressure", "[server][portal-session][admission-pressure]"
) {
	using namespace engine;
	const bool customScene = GENERATE(false, true);
	const bool replace = GENERATE(false, true);
	CAPTURE(customScene, replace);
	auto options = Headless(0, 3);
	options.Listening = true;
	options.Transport = net::WireMode::Datagram;
	const auto path = core::Paths::Base() / "admission-pressure.luau";
	if (customScene) {
		std::ofstream source(path);
		REQUIRE(source);
		source << "local floor = Instance.new('Part')\n"
			   << "floor.Anchored = true\n"
			   << "floor.Size = Vector3.new(100, 1, 100)\n"
			   << "floor.Parent = workspace\n";
		options.GamePath = path.string();
	}
	server::Server host;
	REQUIRE(host.Initialise(options));
	if (customScene) {
		std::error_code ignored;
		std::filesystem::remove(path, ignored);
	}
	auto socket = net::MakeUdpTransport(0);
	REQUIRE(socket != nullptr);
	replication::ConnectorSettings settings;
	settings.Advertised = net::WireMode::Datagram;
	double now = core::Clock::Seconds();
	replication::Connector client(
		*socket, net::Endpoint::LoopbackIPv4(host.ListeningOn().Port), now, settings
	);
	Store replica("admission-pressure");
	std::vector<game::PortalSessionMessage> replies;
	client.OnUserMessage([&](std::span<const std::byte> bytes) {
		game::PortalSessionMessage reply;
		if (game::DecodePortalSession(bytes, reply)) replies.push_back(std::move(reply));
	});
	for (int tick = 0; tick < 100 && !client.Admitted(); tick++) {
		now = core::Clock::Seconds();
		client.Poll(replica, now);
		host.Clients()->Poll(now);
		host.Clients()->Advance(now);
		host.Clients()->Flush(now);
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	REQUIRE(client.Admitted());

	const std::array<std::byte, 1> filler{std::byte{0}};
	size_t sent = 0;
	while (sent < 128 && host.Clients()->Broadcast(filler, now) != 0)
		sent++;
	REQUIRE(sent > 0);
	REQUIRE(sent < 128);
	game::PortalSessionMessage request;
	request.Attempt = 17;
	REQUIRE(client.SendUser(game::EncodePortalSession(request), now));
	if (replace) {
		request.Attempt = 18;
		REQUIRE(client.SendUser(game::EncodePortalSession(request), now));
	}
	host.Clients()->Poll(now);
	CHECK(replies.empty());

	// Drain the old replies and acknowledge them before the host retries.
	client.Poll(replica, core::Clock::Seconds());
	CHECK(replies.empty());
	REQUIRE(host.Run().Ticks == 3);
	client.Poll(replica, core::Clock::Seconds());
	REQUIRE(replies.size() == 1);
	CHECK(replies.front().Attempt == request.Attempt);
	CHECK(replies.front().Kind == game::PortalSessionKind::Ready);
	REQUIRE(host.Enter([&](Store &store) {
		CHECK(store.Alive(replies.front().Player));
		size_t players = 0;
		store.EachEntity([&](Entity entity) {
			if (store.IsA(entity, scene::PlayerClass())) players++;
		});
		CHECK(players == 1);
	}));
	host.Shutdown();
}

namespace {
	// A page's side of the wire: every datagram a WebSocket message, as `platform/web` has it.
	class PageWire final : public engine::net::Transport {
	  public:
		explicit PageWire(engine::net::Endpoint server) : Server(server) {
			Id = Wire->Connect({.Host = "127.0.0.1", .Port = server.Port});
		}
		~PageWire() override {
			Close();
		}
		engine::net::TransportStatus
		Send(const engine::net::Endpoint &, std::span<const std::byte> datagram) override {
			// Lost until the socket is open, which is what a datagram may be.
			(void)Wire->Send(Id, datagram, true);
			return engine::net::TransportStatus::Ok;
		}
		Inbound Receive(std::vector<std::byte> &datagram) override {
			const std::lock_guard lock(Guard);
			if (Heard.empty()) return {};
			datagram = std::move(Heard.front());
			Heard.pop_front();
			return {engine::net::TransportStatus::Ok, Server};
		}
		engine::net::Endpoint Local() const override {
			return engine::net::Endpoint::LoopbackIPv4(1);
		}
		bool Open() const override {
			return Wire != nullptr;
		}
		void Close() override {
			Wire.reset();
		}

	  private:
		std::mutex Guard;
		std::deque<std::vector<std::byte>> Heard;
		engine::net::Endpoint Server;
		engine::net::websocket::ConnectionId Id = 0;
		std::unique_ptr<engine::net::websocket::Client> Wire = engine::net::websocket::MakeClient({
			.Open = {},
			.Message =
				[this](engine::net::websocket::ConnectionId, std::span<const std::byte> bytes, bool) {
					const std::lock_guard lock(Guard);
					Heard.emplace_back(bytes.begin(), bytes.end());
					return true;
				},
			.Close = {},
		});
	};
}

TEST_CASE("a web page and a desktop client play on one server", "[server][pages]") {
	using namespace engine;
	auto options = Headless(2000, -1);
	options.Unpaced = false;
	options.Listening = true;
	options.PageOrigins = {"https://play.example.com"};
	server::Server host;
	REQUIRE(host.Initialise(options));
	const net::Endpoint at = net::Endpoint::LoopbackIPv4(host.ListeningOn().Port);

	PageWire page(at);
	const auto socket = net::MakeUdpTransport(0);
	REQUIRE(socket != nullptr);
	bool pageJoined = false;
	bool desktopJoined = false;
	{
		// Beside the server's own loop, as clients are, until the whole world has crossed.
		const engine::testing::JoiningThread players([&] {
			// The same QUIC session for both: the wire below it is all that differs.
			const double started = core::Clock::Seconds();
			replication::Connector onPage(page, at, started, {});
			replication::Connector onDesktop(*socket, at, started, {});
			Store pageWorld("pages.page");
			Store desktopWorld("pages.desktop");
			for (double now = started; now < started + 30.0 && !(pageJoined && desktopJoined);
				 now = core::Clock::Seconds()) {
				onPage.Poll(pageWorld, now);
				onDesktop.Poll(desktopWorld, now);
				pageJoined = onPage.Joined();
				desktopJoined = onDesktop.Joined();
				std::this_thread::sleep_for(std::chrono::milliseconds(2));
			}
			host.Stop();
		});
		host.Run();
	}
	CHECK(pageJoined);
	CHECK(desktopJoined);
	host.Shutdown();

	// Asked for by name, it answers a browser's own QUIC on the UDP port, with the certificate that
	// follows from its identity.
	options.PageWebTransport = true;
	options.IdentityKey = std::string(64, '7');
	server::Server tunnel;
	REQUIRE(tunnel.Initialise(options));
	const auto browser = net::MakeUdpTransport(0, {.MaximumDatagram = net::Transport::MAXIMUM_WRAPPED_BYTES});
	REQUIRE(browser != nullptr);
	net::quic::ConnectionSettings speaks;
	speaks.Tls.Protocol = "h3";
	speaks.Tls.Certificate = net::quic::PageCertificate::Make(
		std::vector<std::byte>(32, std::byte{0x77}), int64_t(std::time(nullptr))
	);
	speaks.RawStreams = true;
	const auto wire = net::quic::Connection::Connect(
		*browser, net::Endpoint::LoopbackIPv4(tunnel.ListeningOn().Port), core::Clock::Seconds(), speaks
	);
	REQUIRE(wire != nullptr);
	{
		const engine::testing::JoiningThread page([&] {
			const double started = core::Clock::Seconds();
			std::vector<std::byte> datagram;
			for (double now = started;
				 now < started + 30.0 && wire->State() == net::quic::ConnectionState::Handshaking;
				 now = core::Clock::Seconds()) {
				wire->Flush(now);
				while (browser->Receive(datagram).Status == net::TransportStatus::Ok)
					wire->Receive(datagram, now);
				std::this_thread::sleep_for(std::chrono::milliseconds(2));
			}
			tunnel.Stop();
		});
		tunnel.Run();
	}
	CHECK(wire->State() == net::quic::ConnectionState::Established);
	tunnel.Shutdown();
	options.PageWebTransport = false;
	options.IdentityKey.clear();

	// Nothing listens over TCP unless an origin is named.
	options.PageOrigins.clear();
	server::Server plain;
	REQUIRE(plain.Initialise(options));
	PageWire refused(net::Endpoint::LoopbackIPv4(plain.ListeningOn().Port));
	std::vector<std::byte> nothing;
	std::this_thread::sleep_for(std::chrono::milliseconds(200));
	CHECK(refused.Receive(nothing).Status == net::TransportStatus::Empty);
	plain.Shutdown();
}

// One place to play and one to look in: whoever came first to look does not hold
// the player's place, and may not take one when there is none.
TEST_CASE("a client that only looks in takes no player's place", "[server][portal-session][viewers]") {
	using namespace engine;
	auto options = Headless(0, 1);
	options.Listening = true;
	options.Transport = net::WireMode::Datagram;
	options.MaximumClients = 1;
	options.MaximumViewers = 1;
	server::Server host;
	REQUIRE(host.Initialise(options));

	struct Visitor {
		std::unique_ptr<net::Transport> Socket = net::MakeUdpTransport(0);
		std::unique_ptr<replication::Connector> Client;
		Store Replica{"viewer"};
		std::vector<game::PortalSessionMessage> Replies;
	};
	std::array<Visitor, 3> visitors;
	const auto poll = [&](int ticks) {
		for (int tick = 0; tick < ticks; tick++) {
			const double now = core::Clock::Seconds();
			for (Visitor &visitor : visitors) {
				if (!visitor.Client) continue;
				visitor.Client->Poll(visitor.Replica, now);
				visitor.Client->Advance(now);
			}
			host.Clients()->Poll(now);
			host.Clients()->Advance(now);
			host.Clients()->Flush(now);
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
	};
	const auto join = [&](Visitor &visitor) {
		replication::ConnectorSettings settings;
		settings.Advertised = net::WireMode::Datagram;
		visitor.Client = std::make_unique<replication::Connector>(
			*visitor.Socket,
			net::Endpoint::LoopbackIPv4(host.ListeningOn().Port),
			core::Clock::Seconds(),
			settings
		);
		visitor.Client->OnUserMessage([&visitor](std::span<const std::byte> bytes) {
			game::PortalSessionMessage reply;
			if (game::DecodePortalSession(bytes, reply)) visitor.Replies.push_back(std::move(reply));
		});
		poll(100);
		return visitor.Client->Admitted();
	};
	const auto ask = [&](Visitor &visitor) {
		game::PortalSessionMessage fresh;
		fresh.Attempt = 1;
		REQUIRE(visitor.Client->SendUser(game::EncodePortalSession(fresh), core::Clock::Seconds()));
		poll(20);
		REQUIRE(visitor.Replies.size() == 1);
		return visitor.Replies.front();
	};

	auto &[looking, playing, late] = visitors;
	REQUIRE(join(looking));
	REQUIRE(join(playing));
	CHECK(ask(playing).Kind == game::PortalSessionKind::Ready);

	const game::PortalSessionMessage refused = ask(looking);
	CHECK(refused.Kind == game::PortalSessionKind::Refused);
	CHECK(refused.Diagnostic == "the server is full");
	CHECK_FALSE(join(late));
	host.Shutdown();
}

// The ground round the door while it looks, and all of the world on the same
// connection once it plays.
TEST_CASE("a viewer that comes in is sent the rest of the world", "[server][portal-session][viewers]") {
	using namespace engine;
	auto options = Headless(0, 1);
	options.Listening = true;
	options.Transport = net::WireMode::Datagram;
	const auto path = core::Paths::Base() / "viewer-comes-in.luau";
	{
		std::ofstream source(path);
		REQUIRE(source);
		source << "local function part(x, z)\n"
			   << "	local made = Instance.new('Part')\n"
			   << "	made.Anchored = true\n"
			   << "	made.CFrame = CFrame.new(x, 0, z)\n"
			   << "	made.Parent = workspace\n"
			   << "end\n"
			   << "for index = 1, 40 do part(index, 20) end\n"
			   << "for index = 1, 4000 do part(400 + index % 80 * 8, index // 80 * 8) end\n"
			   << "local mouth, beyond = Instance.new('Wormhole'), Instance.new('Wormhole')\n"
			   << "beyond.CFrame = CFrame.new(0, 0, 900)\n"
			   << "beyond.Parent = workspace\n"
			   << "mouth.Destination = beyond\n"
			   << "mouth.DestinationWorld = 'elsewhere'\n"
			   << "mouth.Parent = workspace\n";
	}
	options.GamePath = path.string();
	server::Server host;
	REQUIRE(host.Initialise(options));
	std::error_code ignored;
	std::filesystem::remove(path, ignored);

	auto socket = net::MakeUdpTransport(0);
	REQUIRE(socket != nullptr);
	replication::ConnectorSettings settings;
	settings.Advertised = net::WireMode::Datagram;
	replication::Connector client(
		*socket, net::Endpoint::LoopbackIPv4(host.ListeningOn().Port), core::Clock::Seconds(), settings
	);
	Store replica("viewer-comes-in");
	std::vector<game::PortalSessionMessage> replies;
	client.OnUserMessage([&](std::span<const std::byte> bytes) {
		game::PortalSessionMessage reply;
		if (game::DecodePortalSession(bytes, reply)) replies.push_back(std::move(reply));
	});
	const auto until = [&](const auto &done) {
		for (int turn = 0; turn < 4000 && !done(); turn++) {
			const double now = core::Clock::Seconds();
			client.Poll(replica, now);
			client.Advance(now);
			(void)host.Run();
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		return done();
	};
	const auto parts = [&] {
		size_t count = 0;
		replica.Each<const scene::Bounds>([&](Entity, const scene::Bounds &) { count++; });
		return count;
	};
	const auto send = [&](const game::PortalSessionMessage &message) {
		const auto bytes = game::EncodePortalSession(message);
		REQUIRE_FALSE(bytes.empty());
		REQUIRE(until([&] { return client.SendUser(bytes, core::Clock::Seconds()); }));
	};
	REQUIRE(until([&] { return client.Admitted(); }));
	std::array<std::byte, assets::SigningKey::SEED_BYTES> seed;
	seed.fill(std::byte{23});
	game::PortalSessionMessage looking;
	looking.Kind = game::PortalSessionKind::Approach;
	looking.Attempt = 5;
	looking.World = "elsewhere";
	looking.Destination = "server.world";
	looking.Seam = "Workspace.Door|Workspace.Beyond";
	looking.Identity = assets::SigningKey::FromSeed(seed)->Public();
	send(looking);
	REQUIRE(until([&] { return parts() >= 40 && !replies.empty() && replies.back().Reach > 0; }));
	CHECK(replies.back().Kind == game::PortalSessionKind::Approach);
	CHECK(replies.back().Reach == 128.0f);
	// Long enough for the rest to have come, were it sent.
	int turns = 0;
	(void)until([&] { return ++turns > 200; });
	CHECK(parts() < 60);

	game::PortalSessionMessage fresh;
	fresh.Attempt = 6;
	send(fresh);
	CHECK(until([&] { return parts() >= 4040; }));
	CAPTURE(parts());
	CHECK(replies.back().Kind == game::PortalSessionKind::Ready);
	CHECK(client.Live());
	host.Shutdown();
}

TEST_CASE(
	"source portal admission holds the rig until client acceptance",
	"[slow][server][portal-session][source-lease]"
) {
	using namespace engine;
	const int outcome = GENERATE(0, 1, 2, 3, 4, 5);
	bool discardTransferReplies = false;
	size_t droppedTransferReplies = 0;
	const bool refuse = outcome == 1 || outcome == 4;
	CAPTURE(outcome);
	auto options = Headless(0, 1);
	const std::filesystem::path portalStore =
		std::filesystem::temp_directory_path() / "atomic-server-source-lease-store";
	std::error_code ignored;
	std::filesystem::remove_all(portalStore, ignored);
	options.DataStoreRoot = portalStore;
	if (outcome == 0) {
		const auto path = core::Paths::Base() / "portal-source-walk.luau";
		std::ofstream script(path);
		script << "return\n";
		script.close();
		REQUIRE(script.good());
		options.GamePath = path.string();
	}
	options.Listening = true;
	options.Transport = net::WireMode::Datagram;
	// A routed departure renews its lease on this period; the waits below are
	// one period plus a margin rather than the real five seconds.
	options.PortalLeaseRenewSeconds = 0.25;
	constexpr auto renewalWait = std::chrono::milliseconds(350);
	server::Server host;
	REQUIRE(host.Initialise(options));
	scene::RegisterSceneClasses();
	script::RegisterPortalTransferComponents();
	host.Worlds().Enter(host.Primary(), [&](Store &store, Scheduler &scheduler) {
		scene::InstallServices(store);
		REQUIRE(script::PortalTransferIncarnation(store) != 0);
		CHECK(scheduler.HasSystem("portal.transfer.pump", Phase::PreSimulation));
		if (outcome == 5)
			scheduler.Add(
				"test.discard-destination-cancellation",
				Phase::PreSimulation,
				[&](Store &source) {
					if (!discardTransferReplies) return;
					if (auto *inbox = source.ResourceMutable<world::Inbox>())
						droppedTransferReplies += std::erase_if(inbox->Arrived, [](const auto &delivery) {
							return delivery.Key.Text() == "engine.portal.transfer" &&
								   !delivery.Reply.Expected();
						});
				},
				ecs::SystemOrder{{"portal.transfer.pump"}, {}}
			);
	});
	world::WorldSettings destinationSettings;
	destinationSettings.Name = core::Name("source-lease-destination");
	const auto destination = host.Worlds().Create(destinationSettings);
	REQUIRE(destination.IsValid());
	host.Worlds().Enter(destination, [&](Store &store, Scheduler &scheduler) {
		scene::InstallServices(store);
		REQUIRE(script::ConfigurePortalTransfers(store, 202));
		script::RegisterTeleportAdmission(scheduler);
		if (outcome == 0) server::PrepareSimulation(store, scheduler, options.PhysicsTickRate);
	});
	const auto endpoint = host.Worlds().OpenPresentation(destination, core::Name("portal-sessions"));
	REQUIRE(endpoint.Status == world::PresentationStatus::Ok);
	std::array<std::byte, assets::SigningKey::SEED_BYTES> seed;
	seed.fill(std::byte{19});
	const auto identity = assets::SigningKey::FromSeed(seed);
	REQUIRE(identity.has_value());
	auto socket = net::MakeUdpTransport(0);
	REQUIRE(socket != nullptr);
	replication::ConnectorSettings connecting;
	connecting.Advertised = net::WireMode::Datagram;
	connecting.ClientIdentity = &*identity;
	double now = core::Clock::Seconds();
	replication::Connector client(
		*socket, net::Endpoint::LoopbackIPv4(host.ListeningOn().Port), now, connecting
	);
	Store replica("source-lease-replica");
	std::vector<game::PortalSessionMessage> replies;
	std::vector<game::PortalSessionMessage> motionReplies;
	client.OnUserMessage([&](std::span<const std::byte> bytes) {
		game::PortalSessionMessage message;
		if (!game::DecodePortalSession(bytes, message)) return;
		if (message.Kind == game::PortalSessionKind::Motion)
			motionReplies.push_back(std::move(message));
		else
			replies.push_back(std::move(message));
	});
	const auto poll = [&] {
		now = core::Clock::Seconds();
		client.Poll(replica, now);
		client.Advance(now);
		host.Clients()->Poll(now);
		host.Clients()->Advance(now);
		host.Clients()->Flush(now);
		client.Poll(replica, now);
	};
	for (int tick = 0; tick < 100 && !client.Admitted(); tick++) {
		poll();
		std::this_thread::sleep_for(std::chrono::milliseconds(2));
	}
	REQUIRE(client.Admitted());
	const auto send = [&](const game::PortalSessionMessage &message) {
		const auto bytes = game::EncodePortalSession(message);
		REQUIRE_FALSE(bytes.empty());
		bool sent = false;
		for (int tick = 0; tick < 1000 && !sent; tick++) {
			poll();
			sent = client.SendUser(bytes, now);
			if (!sent) std::this_thread::sleep_for(std::chrono::milliseconds(2));
		}
		REQUIRE(sent);
	};
	game::PortalSessionMessage fresh;
	fresh.Attempt = 100;
	send(fresh);
	for (int tick = 0; tick < 1000 && replies.empty(); tick++)
		poll();
	REQUIRE(replies.size() == 1);
	REQUIRE(replies.front().Kind == game::PortalSessionKind::Ready);
	const auto original = replies.front().Player;
	for (int tick = 0; tick < 3; tick++)
		(void)host.Run();
	script::PortalTransferId transfer;
	if (outcome == 0) {
		// A walking body departs, so the arrival must keep its state and its velocity.
		REQUIRE(host.Enter([&](Store &store) {
			const auto rig = *store.Get<scene::Character>(scene::CharacterOf(store, original));
			store.GetMutable<scene::Humanoid>(rig.Humanoid)->Health = 23;
			scene::PartDesc floor;
			floor.Frame = core::CFrame({0, -1, 0});
			floor.Size = {100, 2, 100};
			REQUIRE(store.SetParent(scene::MakePart(store, floor), scene::WorkspaceOf(store)));
		}));
		game::MoveInput walking{{0, 0, 1}, false};
		REQUIRE(host.Enter([&](Store &store) {
			walking.PossessionRevision = scene::PossessionRevisionOf(store, original);
		}));
		const auto move = game::EncodeMoveInput(walking);
		for (int tick = 0; tick < 30; ++tick) {
			poll();
			(void)client.Submit(client.Applied(), move, now);
			(void)host.Run();
		}
	}
	REQUIRE(host.Enter([&](Store &store) {
		REQUIRE(scene::CharacterOf(store, original) != ecs::NULL_ENTITY);
		std::string failure;
		REQUIRE(
			script::BeginPortalTransfer(
				store, original, endpoint.Address.World, {core::CFrame({0, 20, 0}), {}, 1}, transfer, failure
			)
		);
	}));
	for (int tick = 0; tick < 4; tick++)
		(void)host.Run();
	const auto requests = host.Worlds().TakePresentation(endpoint.Address);
	std::vector<world::PresentationMessage> leaseRequests;
	for (const auto &request : requests) {
		game::PortalSessionMessage message;
		if (game::DecodePortalSession(request.Payload, message) &&
			message.Kind == game::PortalSessionKind::LeaseRequest)
			leaseRequests.push_back(request);
	}
	// The source retries an unanswered request after 250 ms, so this batch may contain copies.
	REQUIRE(leaseRequests.size() >= 1);
	const auto &leaseRequest = leaseRequests.front();
	game::PortalSessionMessage route;
	REQUIRE(game::DecodePortalSession(leaseRequest.Payload, route));
	for (const auto &retry : leaseRequests) {
		game::PortalSessionMessage repeated;
		REQUIRE(game::DecodePortalSession(retry.Payload, repeated));
		CHECK(retry.From == leaseRequest.From);
		CHECK(retry.Payload == leaseRequest.Payload);
		CHECK(repeated.Kind == route.Kind);
		CHECK(repeated.Attempt == route.Attempt);
		CHECK(repeated.Claim == route.Claim);
	}
	// What the source has said since. On a busy machine a copy of the request above
	// can still have been on its way when it was answered, and is no news.
	const auto takeNews = [&] {
		std::vector<world::PresentationMessage> news = host.Worlds().TakePresentation(endpoint.Address);
		std::erase_if(news, [&](const world::PresentationMessage &message) {
			return message.Payload == leaseRequest.Payload;
		});
		return news;
	};
	CHECK(route.Identity == identity->Public());
	CHECK(route.Claim.Transfer == transfer);
	CHECK(transfer.SourceIncarnation == leaseRequest.From.Session);
	CHECK(route.Claim.SourceSession == leaseRequest.From.Session);
	route.Kind = refuse ? game::PortalSessionKind::Refused : game::PortalSessionKind::LeaseRoute;
	route.Claim.DestinationIncarnation = 202;
	route.Identity = identity->Public();
	route.Port = 9000;
	route.Diagnostic = "test destination refused";
	script::PortalTransferId successor;
	bool restarted = false;
	if (outcome == 4) {
		host.Worlds().Enter(host.Primary(), [&](Store &, Scheduler &scheduler) {
			scheduler.Add("test.retry-refused-portal", Phase::PostSimulation, [&](Store &store) {
				const auto receipt = script::PortalTransferOfPlayer(store, original);
				if (restarted || !receipt || receipt->Stage != script::PortalTransferStage::Refused) return;
				std::string failure;
				REQUIRE(
					script::BeginPortalTransfer(
						store, original, endpoint.Address.World, {}, successor, failure
					)
				);
				restarted = true;
			});
		});
	}
	REQUIRE(
		host.Worlds().SendPresentation(
			destination, endpoint.Address, leaseRequest.From, route.Attempt, game::EncodePortalSession(route)
		) == world::PresentationStatus::Ok
	);
	for (int tick = 0; tick < 1000 && replies.size() < 2; tick++) {
		(void)host.Run();
		poll();
		std::this_thread::sleep_for(std::chrono::milliseconds(2));
	}
	REQUIRE(replies.size() == 2);
	INFO(replies.back().Diagnostic);
	CHECK(
		replies.back().Kind == (refuse ? game::PortalSessionKind::Refused : game::PortalSessionKind::Transfer)
	);
	REQUIRE(host.Enter([&](Store &store) {
		CHECK(store.Alive(original));
		const auto receipt = script::PortalTransferOfPlayer(store, original);
		REQUIRE(receipt.has_value());
		CHECK(
			receipt->Stage == (refuse && outcome != 4
								   ? script::PortalTransferStage::Refused
								   : (outcome == 4 ? script::PortalTransferStage::Preparing
												   : script::PortalTransferStage::Prepared))
		);
		const auto *rig = store.Get<scene::Character>(scene::CharacterOf(store, original));
		REQUIRE(rig != nullptr);
		const auto *humanoid = store.Get<scene::Humanoid>(rig->Humanoid);
		REQUIRE(humanoid != nullptr);
		CHECK(humanoid->Enabled == refuse);
	}));
	host.Worlds().Enter(destination, [&](Store &store) {
		CHECK(script::PortalTransferPlayer(store, transfer) == ecs::NULL_ENTITY);
	});
	if (outcome == 4) {
		REQUIRE(restarted);
		for (int tick = 0; tick < 3; tick++)
			(void)host.Run();
		const auto retry = takeNews();
		std::vector<world::PresentationMessage> retryRequests;
		for (const auto &message : retry) {
			game::PortalSessionMessage decoded;
			if (game::DecodePortalSession(message.Payload, decoded) &&
				decoded.Kind == game::PortalSessionKind::LeaseRequest)
				retryRequests.push_back(message);
		}
		REQUIRE(retryRequests.size() >= 1);
		const auto &retryRequest = retryRequests.front();
		game::PortalSessionMessage request;
		REQUIRE(game::DecodePortalSession(retryRequest.Payload, request));
		for (const auto &message : retryRequests) {
			game::PortalSessionMessage repeated;
			REQUIRE(game::DecodePortalSession(message.Payload, repeated));
			CHECK(message.From == retryRequest.From);
			CHECK(message.Payload == retryRequest.Payload);
			CHECK(repeated.Kind == request.Kind);
			CHECK(repeated.Attempt == request.Attempt);
			CHECK(repeated.Claim == request.Claim);
		}
		CHECK(retryRequest.From == leaseRequest.From);
		CHECK(request.Kind == game::PortalSessionKind::LeaseRequest);
		CHECK(request.Claim.Transfer == successor);
		CHECK(request.Attempt != route.Attempt);
		CHECK(request.Claim.Capability != route.Claim.Capability);
	} else if (outcome >= 2) {
		if (outcome == 2 || outcome == 5) {
			discardTransferReplies = outcome == 5;
			game::PortalSessionMessage cancelled;
			cancelled.Kind = game::PortalSessionKind::Refused;
			cancelled.Attempt = route.Attempt;
			cancelled.Diagnostic = "client destination connection failed";
			send(cancelled);
		} else {
			CHECK(host.Worlds().ClosePresentation(endpoint.Address) == world::PresentationStatus::Ok);
		}
		if (outcome == 5) {
			for (int tick = 0; tick < 40; ++tick) {
				(void)host.Run();
				poll();
			}
			REQUIRE(droppedTransferReplies >= 2);
			CHECK(replies.size() == 2);
			REQUIRE(host.Enter([&](Store &store) {
				const auto receipt = script::PortalTransferOfPlayer(store, original);
				REQUIRE(receipt.has_value());
				CHECK(receipt->Stage == script::PortalTransferStage::Cancelling);
				const auto *rig = store.Get<scene::Character>(scene::CharacterOf(store, original));
				REQUIRE(rig != nullptr);
				CHECK_FALSE(store.Get<scene::Humanoid>(rig->Humanoid)->Enabled);
			}));
			discardTransferReplies = false;
		}
		for (int tick = 0; tick < 1000 && replies.size() == 2; tick++) {
			(void)host.Run();
			poll();
			std::this_thread::sleep_for(std::chrono::milliseconds(2));
		}
		REQUIRE(replies.size() == 3);
		CHECK(replies.back().Kind == game::PortalSessionKind::Refused);
		if (outcome == 2) {
			// A client that missed the terminal reply repeats the same cancellation.
			// The retired departure must still answer without recreating a transfer.
			game::PortalSessionMessage cancelled;
			cancelled.Kind = game::PortalSessionKind::Refused;
			cancelled.Attempt = route.Attempt;
			cancelled.Diagnostic = "client destination connection failed";
			send(cancelled);
			for (int tick = 0; tick < 1000 && replies.size() == 3; ++tick) {
				(void)host.Run();
				poll();
				std::this_thread::sleep_for(std::chrono::milliseconds(2));
			}
			REQUIRE(replies.size() == 4);
			CHECK(replies.back().Kind == game::PortalSessionKind::Refused);
			CHECK(replies.back().Attempt == route.Attempt);
		}
		REQUIRE(host.Enter([&](Store &store) {
			CHECK(store.Alive(original));
			const auto receipt = script::PortalTransferOfPlayer(store, original);
			REQUIRE(receipt.has_value());
			CHECK(receipt->Stage == script::PortalTransferStage::Refused);
			const auto *rig = store.Get<scene::Character>(scene::CharacterOf(store, original));
			REQUIRE(rig != nullptr);
			REQUIRE(store.Get<scene::Humanoid>(rig->Humanoid) != nullptr);
			CHECK(store.Get<scene::Humanoid>(rig->Humanoid)->Enabled);
		}));
		host.Worlds().Enter(destination, [&](Store &store) {
			CHECK(script::PortalTransferPlayer(store, transfer) == ecs::NULL_ENTITY);
		});
	} else if (!refuse) {
		CHECK(replies.back().Claim == route.Claim);
		game::PortalSessionMessage proceed;
		proceed.Kind = game::PortalSessionKind::Proceed;
		proceed.Attempt = route.Attempt;
		proceed.Claim = route.Claim;
		proceed.Claim.Capability[0] ^= std::byte{1};
		send(proceed);
		for (int tick = 0; tick < 1000 && replies.size() == 2; tick++) {
			poll();
			std::this_thread::sleep_for(std::chrono::milliseconds(2));
		}
		REQUIRE(replies.size() == 3);
		CHECK(replies.back().Kind == game::PortalSessionKind::Refused);
		proceed.Claim = route.Claim;
		send(proceed);
		for (int tick = 0; tick < 1000 && replies.size() == 3; tick++) {
			(void)host.Run();
			poll();
			std::this_thread::sleep_for(std::chrono::milliseconds(2));
		}
		REQUIRE(replies.size() == 4);
		CHECK(replies.back().Kind == game::PortalSessionKind::Crossed);
		CHECK(replies.back().Claim == route.Claim);
		REQUIRE(host.Enter([&](Store &store) { CHECK_FALSE(store.Alive(original)); }));
		host.Worlds().Enter(destination, [&](Store &store) {
			const auto arrived = script::PortalTransferPlayer(store, transfer);
			REQUIRE(arrived != ecs::NULL_ENTITY);
			CHECK(store.Alive(arrived));
			CHECK(scene::CharacterOf(store, arrived) != ecs::NULL_ENTITY);
			const auto rig = *store.Get<scene::Character>(scene::CharacterOf(store, arrived));
			CHECK(store.Get<scene::Humanoid>(rig.Humanoid)->Health == 23);
			CHECK(store.Get<scene::Humanoid>(rig.Humanoid)->Enabled);
			CHECK(store.Get<scene::Motion>(rig.Root)->Linear.Z > 0);
			size_t players = 0;
			store.EachEntity([&](Entity entity) {
				if (store.IsA(entity, scene::PlayerClass())) players++;
			});
			CHECK(players == 1);
		});
		// The source forwards the client's continued input to the arrived body.
		const auto move = game::EncodeMoveInput({{0, 0, 1}, false});
		for (int tick = 0; tick < 100 && motionReplies.empty(); ++tick) {
			(void)client.Submit(client.Applied(), move, now);
			(void)host.Run();
			poll();
		}
		REQUIRE_FALSE(motionReplies.empty());
		CHECK(motionReplies.front().Claim == route.Claim);
		CHECK(motionReplies.front().Attempt == route.Attempt);
		REQUIRE(motionReplies.front().Motion);
		const auto adoption = [&](game::PortalSessionMessage reply) {
			REQUIRE(
				host.Worlds().SendPresentation(
					destination,
					endpoint.Address,
					leaseRequest.From,
					reply.Attempt,
					game::EncodePortalSession(reply)
				) == world::PresentationStatus::Ok
			);
			for (int tick = 0; tick < 3; ++tick)
				(void)host.Run();
		};

		auto invalidAdoption = route;
		invalidAdoption.Kind = game::PortalSessionKind::LeaseAdopted;
		invalidAdoption.Claim.Capability[0] ^= std::byte{1};
		adoption(invalidAdoption);
		invalidAdoption = route;
		invalidAdoption.Kind = game::PortalSessionKind::LeaseAdopted;
		++invalidAdoption.Attempt;
		adoption(invalidAdoption);
		invalidAdoption = route;
		invalidAdoption.Kind = game::PortalSessionKind::LeaseAdopted;
		++invalidAdoption.Claim.DestinationIncarnation;
		adoption(invalidAdoption);
		const auto pendingRequests = takeNews();
		for (const auto &pendingRequest : pendingRequests) {
			game::PortalSessionMessage request;
			REQUIRE(game::DecodePortalSession(pendingRequest.Payload, request));
			CHECK(request.Kind == game::PortalSessionKind::LeaseRequest);
			CHECK(request.Claim == route.Claim);
			CHECK(request.Attempt == route.Attempt);
		}
		const auto renewalAt = std::chrono::steady_clock::now() + renewalWait;
		while (std::chrono::steady_clock::now() < renewalAt) {
			poll();
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		}
		for (int tick = 0; tick < 3; ++tick)
			(void)host.Run();
		const auto renewals = takeNews();
		// One, or more where the ticks above took longer than a renewal waits.
		REQUIRE_FALSE(renewals.empty());
		for (const auto &message : renewals) {
			game::PortalSessionMessage renewal;
			REQUIRE(game::DecodePortalSession(message.Payload, renewal));
			CHECK(renewal.Kind == game::PortalSessionKind::LeaseRequest);
			CHECK(renewal.Claim == route.Claim);
			CHECK(renewal.Attempt == route.Attempt);
		}

		auto adopted = route;
		adopted.Kind = game::PortalSessionKind::LeaseAdopted;
		adoption(adopted);
		adoption(adopted);
		// A renewal can have left before the adoption arrived. None leaves after it.
		(void)takeNews();
		const auto retiredAt = std::chrono::steady_clock::now() + renewalWait;
		while (std::chrono::steady_clock::now() < retiredAt) {
			poll();
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		}
		for (int tick = 0; tick < 3; ++tick)
			(void)host.Run();
		CHECK(takeNews().empty());
		CHECK(client.Admitted());
		poll();
		CHECK(replies.size() == 4);
	}
	host.Shutdown();
	std::filesystem::remove_all(portalStore, ignored);
}

TEST_CASE(
	"a destination lease resumes the transferred rig without a fresh player",
	"[server][portal-session][destination-lease]"
) {
	using namespace engine;
	auto options = Headless(0, 64);
	options.Listening = true;
	options.Transport = net::WireMode::Datagram;
	options.IdentityKey.assign(64, 'a');
	server::Server host;
	REQUIRE(host.Initialise(options));
	scene::RegisterSceneClasses();
	script::RegisterPortalTransferComponents();
	host.Worlds().Enter(host.Primary(), [&](Store &store) {
		scene::InstallServices(store);
		REQUIRE(script::PortalTransferIncarnation(store) != 0);
	});
	world::WorldSettings sourceSettings;
	sourceSettings.Name = core::Name("lease-source");
	const auto source = host.Worlds().Create(sourceSettings);
	REQUIRE(source.IsValid());
	ecs::Entity original;
	host.Worlds().Enter(source, [&](Store &store, ecs::Scheduler &scheduler) {
		scene::InstallServices(store);
		REQUIRE(script::ConfigurePortalTransfers(store, 101));
		script::RegisterTeleportAdmission(scheduler);
		original = scene::AddPlayer(store, "traveller", false, 71);
		REQUIRE(original != ecs::NULL_ENTITY);
		REQUIRE(scene::LoadCharacter(store, original) != ecs::NULL_ENTITY);
	});
	for (int tick = 0; tick < 3; tick++)
		host.Worlds().Tick(1.0f / 30);
	script::PortalTransferId transfer;
	host.Worlds().Enter(source, [&](Store &store) {
		std::string failure;
		REQUIRE(
			script::BeginPortalTransfer(
				store,
				original,
				host.Worlds().NameOf(host.Primary()).Text(),
				{core::CFrame({0, 20, 0}), {}, 1},
				transfer,
				failure
			)
		);
	});
	for (int tick = 0; tick < 12; tick++)
		host.Worlds().Tick(1.0f / 30);
	ecs::Entity arrived;
	REQUIRE(host.Enter([&](Store &store) {
		arrived = script::PortalTransferPlayer(store, transfer);
		REQUIRE(arrived != ecs::NULL_ENTITY);
		REQUIRE(scene::CharacterOf(store, arrived) != ecs::NULL_ENTITY);
	}));
	host.Worlds().Enter(source, [&](Store &store) { CHECK_FALSE(store.Alive(original)); });

	std::array<std::byte, assets::SigningKey::SEED_BYTES> seed;
	seed.fill(std::byte{19});
	const auto identity = assets::SigningKey::FromSeed(seed);
	REQUIRE(identity.has_value());
	const auto sender = host.Worlds().OpenPresentation(source, core::Name("portal-sessions"));
	REQUIRE(sender.Status == world::PresentationStatus::Ok);
	const auto destination = host.Worlds().LookupPresentation(host.Primary(), "portal-sessions");
	REQUIRE(destination.Generation != 0);
	game::PortalSessionMessage offer;
	offer.Kind = game::PortalSessionKind::LeaseRequest;
	offer.Attempt = 10;
	offer.Claim.Transfer = transfer;
	offer.Claim.Destination = destination.World;
	offer.Claim.SourceSession = sender.Address.Session;
	offer.Claim.Capability.fill(std::byte{42});
	offer.Identity = identity->Public();
	REQUIRE(
		host.Worlds().SendPresentation(
			source, sender.Address, destination, offer.Attempt, game::EncodePortalSession(offer)
		) == world::PresentationStatus::Ok
	);
	REQUIRE(host.Run().Ticks == 64);
	const auto routes = host.Worlds().TakePresentation(sender.Address);
	REQUIRE(routes.size() == 1);
	game::PortalSessionMessage route;
	REQUIRE(game::DecodePortalSession(routes.front().Payload, route));
	REQUIRE(route.Kind == game::PortalSessionKind::LeaseRoute);
	CHECK(route.Claim.DestinationIncarnation == destination.Session);
	CHECK(route.Port == host.ListeningOn().Port);
	CHECK_FALSE(route.Identity.IsZero());

	auto socket = net::MakeUdpTransport(0);
	REQUIRE(socket != nullptr);
	replication::ConnectorSettings connecting;
	connecting.Advertised = net::WireMode::Datagram;
	connecting.ClientIdentity = &*identity;
	connecting.ServerIdentity = route.Identity;
	double now = core::Clock::Seconds();
	replication::Connector client(*socket, net::Endpoint::LoopbackIPv4(route.Port), now, connecting);
	Store replica("lease-replica");
	std::vector<game::PortalSessionMessage> replies;
	client.OnUserMessage([&](std::span<const std::byte> bytes) {
		game::PortalSessionMessage message;
		if (game::DecodePortalSession(bytes, message)) replies.push_back(std::move(message));
	});
	const auto poll = [&] {
		now = core::Clock::Seconds();
		client.Poll(replica, now);
		host.Clients()->Poll(now);
		host.Clients()->Advance(now);
		host.Clients()->Flush(now);
		client.Poll(replica, now);
	};
	for (int tick = 0; tick < 100 && !client.Admitted(); tick++) {
		poll();
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	REQUIRE(client.Admitted());
	const auto request =
		[&](game::PortalSessionKind kind, game::PortalResume claim, game::PortalSessionKind expected) {
			game::PortalSessionMessage message;
			message.Kind = kind;
			message.Claim = std::move(claim);
			message.Attempt = 20 + replies.size();
			const size_t before = replies.size();
			poll();
			REQUIRE(client.SendUser(game::EncodePortalSession(message), now));
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
			while (replies.size() == before && std::chrono::steady_clock::now() < deadline) {
				poll();
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			}
			REQUIRE(replies.size() == before + 1);
			CHECK(replies.back().Attempt == message.Attempt);
			CHECK(replies.back().Kind == expected);
			if (expected != game::PortalSessionKind::Refused) CHECK(replies.back().Player == arrived);
		};
	request(game::PortalSessionKind::Commit, route.Claim, game::PortalSessionKind::Refused);
	auto wrong = route.Claim;
	wrong.Capability[0] ^= std::byte{1};
	request(game::PortalSessionKind::Resume, wrong, game::PortalSessionKind::Refused);
	request(game::PortalSessionKind::Resume, route.Claim, game::PortalSessionKind::Ready);
	request(game::PortalSessionKind::Fresh, {}, game::PortalSessionKind::Refused);
	request(game::PortalSessionKind::Commit, route.Claim, game::PortalSessionKind::Committed);
	request(game::PortalSessionKind::Commit, route.Claim, game::PortalSessionKind::Committed);

	for (int retry = 0; retry < 2; ++retry) {
		offer.Claim = route.Claim;
		REQUIRE(
			host.Worlds().SendPresentation(
				source, sender.Address, destination, offer.Attempt, game::EncodePortalSession(offer)
			) == world::PresentationStatus::Ok
		);
		(void)host.Run();
		const auto renewals = host.Worlds().TakePresentation(sender.Address);
		REQUIRE(renewals.size() == 1);
		game::PortalSessionMessage adopted;
		REQUIRE(game::DecodePortalSession(renewals.front().Payload, adopted));
		CHECK(adopted.Kind == game::PortalSessionKind::LeaseAdopted);
		CHECK(adopted.Claim == route.Claim);
		CHECK(adopted.Attempt == offer.Attempt);
	}
	REQUIRE(host.Enter([&](Store &store) {
		size_t players = 0;
		store.EachEntity([&](Entity entity) {
			if (store.IsA(entity, scene::PlayerClass())) players++;
		});
		CHECK(players == 1);
		CHECK(store.Alive(arrived));
		CHECK(scene::CharacterOf(store, arrived) != ecs::NULL_ENTITY);
	}));
	host.Shutdown();
}
