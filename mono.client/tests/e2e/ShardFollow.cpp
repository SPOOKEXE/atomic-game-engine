// A real client whose player walks over the border of a split world, from one server
// process to the other and back, twenty times.
//
// Its own script steers it. The script lives in the client's replica, so its counter
// says whether the replica was kept.

#include <engine/core/Log.hpp>
#include <engine/core/Paths.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/net/Transport.hpp>
#include <engine/parallel/Process.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <spdlog/sinks/callback_sink.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <client/Client.hpp>
#include <client/Options.hpp>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("client.shard-follow")
TEST_TIER("e2e")
TEST_DEPENDS("client.teleport-follow")
TEST_DEPENDS("server.e2e.shardwalk")

namespace {
	using namespace engine;

	constexpr int CROSSINGS = 20;

	// Walks to one side until it sees the mark there and the other one is out of range,
	// turns round, and says each time what it still knows:
	// how often it turned, how often it was started, and what came and went meanwhile.
	constexpr const char *WALK = R"(
local player = game:GetService("Players").LocalPlayer
local side, turns, came, went = 1, 0, 0, 0
workspace.ChildAdded:Connect(function(child)
	if child.Name == "east" or child.Name == "west" then came += 1 end
end)
workspace.ChildRemoved:Connect(function(child)
	if child.Name == "east" or child.Name == "west" then went += 1 end
end)
print("walk-start")
game:GetService("RunService").Heartbeat:Connect(function()
	local character = player.Character
	local root = character and character:FindFirstChild("HumanoidRootPart")
	if not root then return end
	local here = root.Position
	local seen = workspace:FindFirstChild(side > 0 and "east" or "west")
	local other = workspace:FindFirstChild(side > 0 and "west" or "east")
	if here.X * side > 12 and seen and not other then
		side = -side
		turns += 1
		print("walk-turn", turns, came, went)
	end
	local way = Vector3.new(side * 14 - here.X, 0, 10 - here.Z)
	player:Move(way.Magnitude > 0.5 and way.Unit or Vector3.zero, false)
end)
)";

	// Points assets at the build tree's own copy and puts the previous choice back.
	struct BuildAssets {
		std::filesystem::path Previous = core::Paths::Assets();
		BuildAssets() {
			core::Paths::SetAssetsOverride(core::Paths::Base());
		}
		~BuildAssets() {
			core::Paths::SetAssetsOverride(Previous);
		}
	};

	// What the client and its script said.
	struct LogWatch {
		std::atomic<int> Starts{0};
		std::atomic<int> Crossings{0};
		std::atomic<int> Joins{0};
		std::mutex Lock;
		std::vector<std::string> Turns;
		spdlog::sink_ptr Sink;
		LogWatch() {
			Sink = std::make_shared<spdlog::sinks::callback_sink_mt>(
				[this](const spdlog::details::log_msg &entry) {
					const std::string_view message(entry.payload.data(), entry.payload.size());
					const auto says = [&](std::string_view phrase) {
						return message.find(phrase) != std::string_view::npos;
					};
					if (says("walk-start")) Starts++;
					if (says("client: now served")) Crossings++;
					if (says("client: this is player")) Joins++;
					if (const size_t at = message.find("walk-turn"); at != std::string_view::npos) {
						const std::lock_guard lock(Lock);
						Turns.emplace_back(message.substr(at));
					}
				}
			);
			core::Log::Logger().sinks().push_back(Sink);
		}
		~LogWatch() {
			std::erase(core::Log::Logger().sinks(), Sink);
		}
		size_t TurnCount() {
			const std::lock_guard lock(Lock);
			return Turns.size();
		}
	};

	template <class T>
	void Put(ecs::Store &store, ecs::Entity row, std::string_view property, const T &value) {
		REQUIRE(store.SetProperty(row, core::Name(property), &value, sizeof(T)));
	}

	void Block(
		ecs::Store &store, std::string_view kind, std::string_view name, core::Vector3 at, core::Vector3 size
	) {
		const ecs::Entity part = store.CreateInstance(ecs::Classes::Find(core::Name(kind)), name);
		REQUIRE(store.SetParent(part, scene::WorkspaceOf(store)));
		Put(store, part, "Size", size);
		Put(store, part, "Position", at);
		Put(store, part, "Anchored", true);
	}
}

TEST_CASE(
	"[client] a client keeps its world while its player changes shard twenty times", "[client][shards]"
) {
	const auto programs = core::Paths::Base().parent_path();
	const auto serverProgram = programs / "server" / core::Paths::Program("server");
	if (!std::filesystem::exists(serverProgram)) SKIP("the server program was not built");

	BuildAssets assets;
	scene::RegisterSceneClasses();
	world::Universe authored;
	authored.Enter(authored.Create({.Name = core::Name("Town")}), [&](ecs::Store &store) {
		(void)scene::InstallServices(store);
		const ecs::Entity streaming = scene::WorldStreamingServiceOf(store);
		Put(store, streaming, "CellSize", core::Vector3{20.0f, 20.0f, 20.0f});
		// So near that each side is out of range from the other one.
		Put(store, streaming, "StreamingRange", 12.0f);
		Put(store, streaming, "LeaveRange", 12.0f);
		Put(store, streaming, "GraceSeconds", 0.0f);
		Put(store, streaming, "Enabled", true);
		for (int cell = -2; cell < 2; cell++)
			Block(
				store,
				"Part",
				"floor",
				{static_cast<float>(cell) * 20.0f + 10.0f, 1.0f, 10.0f},
				{20.0f, 1.0f, 120.0f}
			);
		Block(store, "SpawnLocation", "pad", {-12.0f, 1.1f, 10.0f}, {4.0f, 1.0f, 4.0f});
		Block(store, "Part", "west", {-30.0f, 4.0f, 2.0f}, {1.0f, 1.0f, 1.0f});
		Block(store, "Part", "east", {30.0f, 4.0f, 2.0f}, {1.0f, 1.0f, 1.0f});
		script::SourceCache sources;
		sources.Set(core::Name("walk.luau"), WALK);
		store.SetResource(sources);
		const ecs::Entity walk = store.CreateInstance(ecs::Classes::Find(core::Name("LocalScript")), "Walk");
		Put(store, walk, "Source", core::Name("walk.luau"));
		REQUIRE(store.SetParent(
			walk, store.FindFirstChild(store.FindFirstRoot("StarterPlayer"), "StarterPlayerScripts")
		));
	});
	const auto scenePath = core::Paths::Base() / "client-shard-follow.agame";
	std::string saveError;
	REQUIRE(game::SaveGame(authored, core::Name("town"), scenePath, saveError));
	const auto configPath = core::Paths::Base() / "client-shard-follow.ini";
	std::ofstream(configPath).close();

	auto reservation = net::MakeUdpTransport(0);
	REQUIRE(reservation);
	const auto port = reservation->Local().Port;
	reservation->Close();
	// It starts a host of its own for the second shard.
	parallel::Process server;
	REQUIRE(server.Start(
		serverProgram,
		{"--listen",
		 std::to_string(port),
		 "--game",
		 scenePath.string(),
		 "--split-world",
		 "Town=x:0",
		 "--remote-world",
		 "Town~1",
		 "--config",
		 configPath.string(),
		 "--mcp-port",
		 "-1"}
	));

	LogWatch watch;
	client::Client player;
	client::Options options;
	options.Headless = true;
	options.Width = 96;
	options.Height = 64;
	options.Uncapped = true;
	options.MaximumFrameRate = 60;
	options.ReconnectAttempts = 0;
	REQUIRE(player.Initialise(options));

	const auto until = [&](const auto &done, std::chrono::seconds limit) {
		const auto deadline = std::chrono::steady_clock::now() + limit;
		while (!done() && std::chrono::steady_clock::now() < deadline)
			player.Step();
		return done();
	};
	// A headless frame waits for its shaders. With no cache on disk they take longer than the server waits
	// for a handshake, so they are built before it connects.
	(void)until([] { return false; }, std::chrono::seconds(1));
	REQUIRE(player.Connect(net::Endpoint::LoopbackIPv4(port).Text()));
	REQUIRE(until([&] { return watch.TurnCount() >= 1; }, std::chrono::seconds(45)));
	const size_t worlds = player.WorldCount();
	CHECK(until([&] { return watch.TurnCount() > CROSSINGS; }, std::chrono::seconds(300)));

	const std::lock_guard lock(watch.Lock);
	INFO("the last turn was '" << (watch.Turns.empty() ? "" : watch.Turns.back()) << "'");
	CHECK(watch.Crossings.load() >= CROSSINGS);
	// The first run of the script goes on, on the replica and the join it began with.
	CHECK(watch.Starts.load() == 1);
	CHECK(watch.Joins.load() == 1);
	CHECK(player.WorldCount() == worlds);
	CHECK(player.Server() != nullptr);
	for (size_t turn = 0; turn < watch.Turns.size(); turn++) {
		int number = 0, came = 0, went = 0;
		REQUIRE(std::sscanf(watch.Turns[turn].c_str(), "walk-turn %d %d %d", &number, &came, &went) == 3);
		CHECK(number == static_cast<int>(turn) + 1);
		// Each time one side came and the other one went.
		CHECK(came >= number);
		CHECK(went >= number);
	}
	player.Shutdown();
}
