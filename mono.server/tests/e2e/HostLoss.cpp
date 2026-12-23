// A world outlives the machine it ran on.
//
// A driver and its hosts as separate server processes that meet over TCP, the
// way they would on separate machines. One host is killed, and its world goes
// on from its last copy on a host that joined after it died.

#include <engine/core/Paths.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/parallel/Process.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <server/Server.hpp>
#include <string>
#include <thread>
#include <vector>

TEST_SUITE_ID("server.e2e.hostloss")
TEST_TIER("e2e")
TEST_DEPENDS("engine.world.driver_placement")
TEST_DEPENDS("engine.orchestration.join")
TEST_DEPENDS("server.host")

using engine::core::Name;

namespace {
	// Each hosted world counts its own beats in an attribute, which is state a
	// checkpoint carries, and tells the driver's world where it is.
	constexpr const char *SCENE = R"(
local MessagingService = game:GetService("MessagingService")
local RunService = game:GetService("RunService")

if game.JobId == "server.world" then
	MessagingService:SubscribeAsync("progress", function(message: any)
		for _, name in { "Count", "Starts", "Resumed", "Markers" } do
			workspace:SetAttribute(message.World .. name, message[name])
		end
	end)
	return
end

local count = workspace:GetAttribute("Count") or 0
local starts = (workspace:GetAttribute("Starts") or 0) + 1
local resumed = count
workspace:SetAttribute("Starts", starts)

-- What a script has to do to be started twice in one world.
if workspace:FindFirstChild("Marker") == nil then
	local marker = Instance.new("Part")
	marker.Name = "Marker"
	marker.Anchored = true
	marker.Parent = workspace
end

RunService.Heartbeat:Connect(function()
	count += 1
	workspace:SetAttribute("Count", count)
	local markers = 0
	for _, child in workspace:GetChildren() do
		if child.Name == "Marker" then
			markers += 1
		end
	end
	MessagingService:PublishAsync("progress", {
		World = game.JobId,
		Count = count,
		Starts = starts,
		Resumed = resumed,
		Markers = markers,
	})
end)
)";

	const std::string KEY(64, 'a');
	const std::string WRONG_KEY(64, 'b');

	std::filesystem::path ServerProgram() {
		return engine::core::Paths::Base().parent_path() / "server" / engine::core::Paths::Program("server");
	}

	struct Fleet {
		server::Server Driver;

		// Runs the driver until something is so, or twenty seconds have gone.
		bool Until(const std::function<bool()> &so) {
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
			while (!so()) {
				if (std::chrono::steady_clock::now() >= deadline) return false;
				Driver.Run();
			}
			return true;
		}

		double Heard(const std::string &world, const char *what) {
			engine::ecs::AttributeValue value;
			Driver.Enter([&](engine::ecs::Store &store) {
				(void)engine::ecs::GetAttribute(
					store, engine::scene::WorkspaceOf(store), Name(world + what), value
				);
			});
			return value.Double;
		}

		engine::world::WorldPlacement Where(const char *world) {
			const auto placed = Driver.Hosts()->Placements();
			const auto found = std::ranges::find(placed, Name(world), &engine::world::WorldPlacement::World);
			REQUIRE(found != placed.end());
			return *found;
		}

		void Join(
			engine::parallel::Process &host,
			const char *name,
			const std::filesystem::path &scene,
			const std::string &key = KEY
		) {
			REQUIRE(host.Start(
				ServerProgram(),
				{"--join",
				 "127.0.0.1:" + std::to_string(Driver.AcceptingHostsOn()),
				 "--host",
				 name,
				 "--host-key",
				 key,
				 "--game",
				 scene.string(),
				 "--worlds-per-host",
				 "1"}
			));
		}
	};
}

TEST_CASE("a world whose host dies goes on from its copy on a host that joins later", "[server][hosts]") {
	if (!std::filesystem::exists(ServerProgram())) {
		SKIP("the server program was not built into this preset");
	}
	const auto directory = std::filesystem::temp_directory_path() / "server-e2e-host-loss";
	std::error_code ignored;
	std::filesystem::remove_all(directory, ignored);
	REQUIRE(std::filesystem::create_directories(directory));
	const auto scene = directory / "scene.luau";
	const auto other = directory / "other.luau";
	std::ofstream(scene) << SCENE;
	std::ofstream(other) << "print(1)\n";

	Fleet fleet;
	server::Options options;
	options.GamePath = scene.string();
	options.TickRate = 60.0;
	options.Seconds = 0.1;
	options.RemoteWorlds = {"arena", "lobby"};
	options.AcceptHostsPort = 0;
	options.GatherHosts = 2;
	options.CheckpointSeconds = 0.25;

	// Whoever joins runs the game, so there is no accepting hosts without a key.
	REQUIRE_FALSE(fleet.Driver.Initialise(options));
	fleet.Driver.Shutdown();
	options.HostKey = KEY;
	REQUIRE(fleet.Driver.Initialise(options));
	REQUIRE(fleet.Driver.AcceptingHostsOn() != 0);

	engine::parallel::Process thief, stranger, first, second, third;
	fleet.Join(thief, "thief", scene, WRONG_KEY);
	fleet.Join(stranger, "stranger", other);
	fleet.Join(first, "first", scene);
	fleet.Join(second, "second", scene);

	REQUIRE(fleet.Until([&] {
		return fleet.Heard("arena", "Count") > 0 && fleet.Heard("lobby", "Count") > 0 &&
			   fleet.Where("arena").CheckpointTick > 0;
	}));
	const Name lost = fleet.Where("arena").Host;
	const Name kept = fleet.Where("lobby").Host;
	REQUIRE(lost != kept);
	CHECK(fleet.Heard("arena", "Starts") == 1);

	(lost == Name("first") ? first : second).Kill();
	REQUIRE(fleet.Until([&] { return !fleet.Where("arena").Host.IsValid(); }));

	// The other host is full, so the world waits and the rest play on.
	const double lobby = fleet.Heard("lobby", "Count");
	REQUIRE(fleet.Until([&] { return fleet.Heard("lobby", "Count") > lobby + 20; }));
	CHECK_FALSE(fleet.Where("arena").Host.IsValid());

	const double before = fleet.Heard("arena", "Count");
	fleet.Join(third, "third", scene);
	REQUIRE(fleet.Until([&] { return fleet.Heard("arena", "Starts") == 2; }));
	CHECK(fleet.Where("arena").Host == Name("third"));
	CHECK(fleet.Where("arena").Losses == 1);

	// From the copy: not from nothing, and not from later than it was lost. A copy
	// holds the beat it was taken on, whose message may have died with the host.
	CHECK(fleet.Heard("arena", "Resumed") > 0);
	CHECK(fleet.Heard("arena", "Resumed") <= before + 1);
	CHECK(fleet.Heard("arena", "Markers") == 1);

	// The world that kept its host never noticed.
	CHECK(fleet.Where("lobby").Host == kept);
	CHECK(fleet.Heard("lobby", "Starts") == 1);

	for (const auto &host : fleet.Driver.Hosts()->Hosts().Hosts()) {
		CHECK(host.Name != Name("thief"));
		CHECK(host.Name != Name("stranger"));
	}

	// A host with no driver ends by itself.
	fleet.Driver.Shutdown();
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
	while (third.Poll().Alive() && std::chrono::steady_clock::now() < deadline) {
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}
	CHECK_FALSE(third.Poll().Alive());
	for (auto *host : {&thief, &stranger, &first, &second, &third}) {
		host->Kill();
		host->Wait();
	}
	std::filesystem::remove_all(directory, ignored);
}

TEST_CASE("a world no host joined for is run on the driver's own machine", "[server][hosts]") {
	if (!std::filesystem::exists(ServerProgram())) {
		SKIP("the server program was not built into this preset");
	}
	Fleet fleet;
	server::Options options;
	options.Entities = 16;
	options.Seconds = 0.1;
	options.HostProgram = ServerProgram();
	options.RemoteWorlds = {"arena"};
	options.AcceptHostsPort = 0;
	options.HostKey = KEY;
	options.SpawnHostsAfterSeconds = 0.0;
	options.CheckpointSeconds = 0.25;
	REQUIRE(fleet.Driver.Initialise(options));

	REQUIRE(fleet.Until([&] { return fleet.Where("arena").CheckpointTick > 0; }));
	CHECK(fleet.Where("arena").Running);
	CHECK(fleet.Where("arena").Host == Name("host.local.0"));
	fleet.Driver.Shutdown();
}

TEST_CASE("a host that joins builds the world of a saved project it is given", "[server][hosts]") {
	using namespace engine;
	if (!std::filesystem::exists(ServerProgram())) {
		SKIP("the server program was not built into this preset");
	}
	const auto project = std::filesystem::temp_directory_path() / "server-e2e-host-project.agame";
	scene::RegisterSceneClasses();
	{
		world::Universe authored;
		for (const char *name : {"near", "far"}) {
			authored.Enter(authored.Create({.Name = Name(name)}), [](ecs::Store &store) {
				REQUIRE(store.SetParent(scene::MakePart(store, {}), scene::InstallServices(store)));
			});
		}
		std::string error;
		REQUIRE(game::SaveGame(authored, Name("two places"), project, error));
	}

	Fleet fleet;
	server::Options options;
	options.GamePath = project.string();
	options.Seconds = 0.1;
	options.RemoteWorlds = {"far"};
	options.AcceptHostsPort = 0;
	options.HostKey = KEY;
	options.CheckpointSeconds = 0.25;
	REQUIRE(fleet.Driver.Initialise(options));
	CHECK(fleet.Driver.Worlds().NameOf(fleet.Driver.Primary()) == Name("near"));

	parallel::Process first, second;
	fleet.Join(first, "first", project);
	REQUIRE(fleet.Until([&] { return fleet.Where("far").CheckpointTick > 0; }));
	CHECK(fleet.Where("far").Host == Name("first"));

	// And once more from the copy, by a host that had it as somebody else's.
	fleet.Join(second, "second", project);
	REQUIRE(fleet.Until([&] { return fleet.Driver.Hosts()->Hosts().StatusOf(Name("second")).Linked; }));
	const uint64_t copied = fleet.Where("far").CheckpointTick;
	first.Kill();
	REQUIRE(fleet.Until([&] {
		const auto far = fleet.Where("far");
		return far.Host == Name("second") && far.Running && far.CheckpointTick > copied;
	}));

	fleet.Driver.Shutdown();
	for (auto *host : {&first, &second}) {
		host->Kill();
		host->Wait();
	}
	std::error_code ignored;
	std::filesystem::remove(project, ignored);
}
