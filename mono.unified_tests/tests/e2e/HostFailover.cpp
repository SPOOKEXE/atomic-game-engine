// Players on bad networks while the machine their world runs on dies.
//
// A driver in this process and its hosts as separate server processes, as
// `server.e2e.hostloss` stands them up, with virtual clients of the load test on
// both. It asks what those players see: the ones in another world play on, and
// the ones in the lost world join it again where it left off.

#include <engine/core/Clock.hpp>
#include <engine/core/Paths.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Process.hpp>
#include <engine/scene/Services.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <loadtest/Session.hpp>
#include <memory>
#include <server/Server.hpp>
#include <string>
#include <vector>

TEST_SUITE_ID("unified.e2e.hostfailover")
TEST_TIER("e2e")
TEST_DEPENDS("server.e2e.hostloss")
TEST_DEPENDS("unified.networklab")

using engine::core::Name;

namespace {
	// The hosted world counts its beats on `workspace`, which a checkpoint
	// carries and a client sees.
	constexpr const char *SCENE = R"(
local floor = workspace:FindFirstChild("Floor")
if floor == nil then
	floor = Instance.new("Part")
	floor.Name = "Floor"
	floor.Size = Vector3.new(400, 4, 400)
	floor.Position = Vector3.new(0, -2, 0)
	floor.Anchored = true
	floor.Parent = workspace
end
if game.JobId == "server.world" then
	return
end
local count = workspace:GetAttribute("Count") or 0
workspace:SetAttribute("Resumed", count)
game:GetService("RunService").Heartbeat:Connect(function()
	count += 1
	workspace:SetAttribute("Count", count)
end)
)";

	const std::string KEY(64, 'a');

	std::filesystem::path ServerProgram() {
		return engine::core::Paths::Base().parent_path() / "server" / engine::core::Paths::Program("server");
	}

	double Attribute(const engine::ecs::Store &store, const char *name) {
		engine::ecs::AttributeValue value;
		(void)engine::ecs::GetAttribute(store, engine::scene::WorkspaceOf(store), Name(name), value);
		return value.Double;
	}

	struct Fleet {
		server::Server Driver;
		std::vector<std::unique_ptr<loadtest::Session>> Clients;
		uint64_t Beat = 0;

		// Runs the driver and every client until something is so.
		bool Until(double seconds, const std::function<bool()> &so) {
			const double deadline = engine::core::Clock::Seconds() + seconds;
			while (!so()) {
				if (engine::core::Clock::Seconds() >= deadline) return false;
				(void)Driver.Run();
				Beat++;
				for (auto &client : Clients)
					client->Tick(engine::core::Clock::Seconds(), Beat);
			}
			return true;
		}

		// The one hosted world: who runs it, and where it answers.
		engine::world::HostStatus Arena() {
			for (const engine::world::HostStatus &host : Driver.Hosts()->Hosts().Hosts())
				if (host.Ready && host.Port != 0 && std::ranges::count(host.Worlds, Name("arena")) != 0)
					return host;
			return {};
		}

		void Dial(uint16_t port, const engine::net::NetworkProfile &network) {
			loadtest::SessionSettings settings;
			settings.Server = engine::net::Endpoint::Parse("127.0.0.1:" + std::to_string(port)).value();
			settings.Network = network;
			settings.NetworkSeed = 100 + static_cast<uint32_t>(Clients.size());
			settings.SessionOrdinal = static_cast<uint32_t>(Clients.size());
			Clients.push_back(std::make_unique<loadtest::Session>(settings, engine::core::Clock::Seconds()));
		}

		void Join(engine::parallel::Process &host, const char *name, const std::filesystem::path &scene) {
			REQUIRE(host.Start(
				ServerProgram(),
				{"--join",
				 "127.0.0.1:" + std::to_string(Driver.AcceptingHostsOn()),
				 "--host",
				 name,
				 "--host-key",
				 KEY,
				 "--game",
				 scene.string(),
				 "--listen",
				 "0",
				 "--worlds-per-host",
				 "1"}
			));
		}
	};

	bool Playing(const loadtest::Session &client) {
		return client.Phase() == loadtest::Stage::Playing && client.Player() != engine::ecs::NULL_ENTITY;
	}
}

TEST_CASE("players on a poor network outlive the host of a world", "[unified][lab][failover]") {
	if (!std::filesystem::exists(ServerProgram())) SKIP("the server program was not built into this preset");
	loadtest::RegisterReplicaTypes();
	const auto directory = std::filesystem::temp_directory_path() / "unified-e2e-host-failover";
	std::error_code ignored;
	std::filesystem::remove_all(directory, ignored);
	REQUIRE(std::filesystem::create_directories(directory));
	const auto scene = directory / "scene.luau";
	std::ofstream(scene) << SCENE;

	std::string error;
	const auto poor = engine::net::ParseProfileSpec("poor", {}, error);
	REQUIRE(poor);

	Fleet fleet;
	server::Options options;
	options.GamePath = scene.string();
	options.TickRate = 30.0;
	options.Seconds = 0.03;
	options.Listening = true;
	options.RemoteWorlds = {"arena"};
	options.AcceptHostsPort = 0;
	options.HostKey = KEY;
	options.GatherHosts = 1;
	options.CheckpointSeconds = 0.25;
	REQUIRE(fleet.Driver.Initialise(options));

	engine::parallel::Process first, second;
	fleet.Join(first, "first", scene);
	REQUIRE(fleet.Until(30.0, [&] { return fleet.Arena().Port != 0; }));

	// Two at home in the driver's own world, two in the arena.
	const uint16_t before = fleet.Arena().Port;
	const uint16_t home = fleet.Driver.ListeningOn().Port;
	REQUIRE(home != 0);
	for (const uint16_t port : {home, home, before, before})
		fleet.Dial(port, *poor);
	REQUIRE(fleet.Until(60.0, [&] {
		return std::ranges::all_of(fleet.Clients, [](const auto &client) { return Playing(*client); });
	}));
	REQUIRE(fleet.Until(20.0, [&] { return Attribute(fleet.Clients[2]->World(), "Count") > 30.0; }));
	const double seen = Attribute(fleet.Clients[2]->World(), "Count");
	const uint64_t applied = fleet.Clients[0]->Connection()->Applied();

	first.Kill();
	first.Wait();
	fleet.Join(second, "second", scene);
	REQUIRE(fleet.Until(30.0, [&] {
		const auto arena = fleet.Arena();
		return arena.Name == Name("second") && arena.Port != 0;
	}));

	// Nobody at home noticed.
	CHECK(Playing(*fleet.Clients[0]));
	CHECK(Playing(*fleet.Clients[1]));
	CHECK(fleet.Until(20.0, [&] { return fleet.Clients[0]->Connection()->Applied() > applied + 30; }));

	// The arena's players dial where it is now, and it is the world they left.
	const uint16_t after = fleet.Arena().Port;
	fleet.Clients.resize(2);
	fleet.Dial(after, *poor);
	fleet.Dial(after, *poor);
	REQUIRE(fleet.Until(60.0, [&] { return Playing(*fleet.Clients[2]) && Playing(*fleet.Clients[3]); }));
	const engine::ecs::Store &back = fleet.Clients[2]->World();
	INFO("they had seen " << seen << ", it resumed from " << Attribute(back, "Resumed"));
	// The copy is a quarter of a second old at most, and the client was behind
	// the world by a poor network's delay.
	CHECK(Attribute(back, "Resumed") > 0.0);
	CHECK(fleet.Until(20.0, [&] { return Attribute(back, "Count") > seen; }));

	fleet.Clients.clear();
	fleet.Driver.Shutdown();
	second.Kill();
	second.Wait();
	std::filesystem::remove_all(directory, ignored);
}
