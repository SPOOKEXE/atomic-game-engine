// Crates that go back and forth over the border of a split town, while the hosts of
// both halves are killed one after the other.
//
// Every crate says in each tick where it is. Once they stand still, each has to be
// heard once a tick and from one side only.

#include "../fixtures/ShardTown.hpp"

#include <engine/testing/Suite.hpp>

#include <algorithm>

TEST_SUITE_ID("server.e2e.shardcrossings")
TEST_TIER("e2e")
TEST_DEPENDS("server.e2e.worldshards")
TEST_DEPENDS("engine.game.shardcrossing")

namespace {
	using namespace engine;
	using namespace shard_town;

	constexpr int CRATES = 6;

	// Goes to and fro until it was told to stop, and says so in every tick. What it
	// has to remember is in attributes, as it starts over on each side.
	constexpr const char *CRATE = R"(
local MessagingService = game:GetService("MessagingService")
local crate = script.Parent
local where = if workspace:FindFirstChild("home_only") then "home" else "other"
crate:SetAttribute("Starts", (crate:GetAttribute("Starts") or 0) + 1)
local stop = false
MessagingService:SubscribeAsync("stop", function()
	stop = true
end)
game:GetService("RunService").Heartbeat:Connect(function()
	local way = crate:GetAttribute("Way") or 1
	if crate.Position.X * way > 9 then
		way = -way
		crate:SetAttribute("Way", way)
	end
	crate:SetLinearVelocity(Vector3.new(if stop then 0 else way * 24, 0, 0))
	MessagingService:PublishAsync("crates", { Who = crate.Name, Where = where, Starts = crate:GetAttribute("Starts") })
end)
)";

	constexpr const char *LOBBY = R"(
local MessagingService = game:GetService("MessagingService")
local ticks = 0
MessagingService:SubscribeAsync("crates", function(message: any)
	local said = message.Who .. "_" .. message.Where
	workspace:SetAttribute(said, (workspace:GetAttribute(said) or 0) + 1)
	workspace:SetAttribute(message.Who .. "_Starts", message.Starts)
end)
game:GetService("RunService").Heartbeat:Connect(function()
	ticks += 1
	workspace:SetAttribute("Ticks", ticks)
	if workspace:GetAttribute("Stop") then MessagingService:PublishAsync("stop", {}) end
end)
)";
}

TEST_CASE(
	"crates cross a border whose hosts are killed and none is lost or doubled", "[server][hosts][shards]"
) {
	if (!std::filesystem::exists(ServerProgram())) SKIP("the server program was not built into this preset");
	const auto game = SaveTown(
		"server-e2e-shard-crossings.agame",
		[](Store &store, Entity workspace) {
			// Too far in the west for the other shard to have even a copy.
			(void)Block(store, "home_only", workspace, {-2'000.0f, 10.0f, 10.0f}, {1.0f, 1.0f, 1.0f});
			for (int row = 0; row < CRATES; row++) {
				const float z = static_cast<float>(row) * 20.0f + 10.0f;
				for (const float x : {-10.0f, 10.0f})
					(void)Block(store, "floor", workspace, {x, 1.0f, z}, {19.0f, 1.0f, 18.0f});
				const Entity crate = Block(
					store,
					"crate" + std::to_string(row),
					workspace,
					{row % 2 == 0 ? -8.0f : 8.0f, 2.6f, z},
					{2.0f, 2.0f, 2.0f},
					false
				);
				(void)Script(store, crate, "crate.luau", CRATE);
			}
		},
		LOBBY
	);

	server::Options options = TownOptions(game);
	options.RemoteWorlds = {"Town", "Town~1"};
	options.GatherHosts = 2;
	server::Server driver;
	REQUIRE(driver.Initialise(options));
	std::map<std::string, std::unique_ptr<parallel::Process>> hosts;
	const auto join = [&] {
		const std::string name = "host" + std::to_string(hosts.size());
		hosts[name] = std::make_unique<parallel::Process>();
		Join(*hosts[name], driver, name.c_str(), game);
	};
	join();
	join();

	const auto lobby = [&](const std::string &what) {
		ecs::AttributeValue value;
		(void)driver.Worlds().Enter(driver.Worlds().Find(Name("lobby")), [&](Store &store) {
			(void)ecs::GetAttribute(store, scene::WorkspaceOf(store), Name(what), value);
		});
		return value.Double;
	};
	const auto crossed = [&] { return driver.Hosts()->TransfersOf(Name("Town"))->Sequence(); };
	REQUIRE(Until(driver, {}, [&] { return crossed() >= 20; }, 90));

	for (const size_t shard : {1u, 0u, 1u, 0u}) {
		INFO("shard " << shard);
		join();
		const auto before = driver.Hosts()->Shards()[shard];
		REQUIRE(before.Host.IsValid());
		// In the middle of whatever it was doing.
		hosts.at(std::string(before.Host.Text()))->Kill();
		const uint64_t so_far = crossed();
		REQUIRE(Until(driver, {}, [&] { return driver.Hosts()->Shards()[shard].Run > before.Run; }, 60));
		REQUIRE(Until(driver, {}, [&] { return crossed() >= so_far + 12; }, 90));
	}

	(void)driver.Worlds().Enter(driver.Worlds().Find(Name("lobby")), [](Store &store) {
		ecs::AttributeValue stop;
		stop.Type = ecs::PropertyType::Bool;
		stop.Bool = true;
		REQUIRE(ecs::SetAttribute(store, scene::WorkspaceOf(store), Name("Stop"), stop));
	});
	const auto wait = [&](double ticks) {
		const double from = lobby("Ticks");
		REQUIRE(Until(driver, {}, [&] { return lobby("Ticks") >= from + ticks; }, 60));
	};
	wait(120);
	std::map<std::string, double> heard;
	const auto listen = [&](const std::string &who, const char *where) { return lobby(who + where); };
	const double from = lobby("Ticks");
	const uint64_t still = crossed();
	for (int row = 0; row < CRATES; row++)
		for (const char *where : {"_home", "_other"})
			heard["crate" + std::to_string(row) + where] = listen("crate" + std::to_string(row), where);
	wait(200);
	const double ticks = lobby("Ticks") - from;
	CHECK(crossed() == still);
	for (int row = 0; row < CRATES; row++) {
		const std::string who = "crate" + std::to_string(row);
		INFO(who);
		const double home = listen(who, "_home") - heard[who + "_home"];
		const double other = listen(who, "_other") - heard[who + "_other"];
		CHECK(std::min(home, other) == 0.0);
		CHECK(std::max(home, other) >= ticks - 2.0);
		CHECK(std::max(home, other) <= ticks + 2.0);
		CHECK(listen(who, "_Starts") > 2.0);
	}
	driver.Shutdown();
	for (auto &[name, host] : hosts) {
		host->Kill();
		host->Wait();
	}
	std::error_code ignored;
	std::filesystem::remove(game, ignored);
}
