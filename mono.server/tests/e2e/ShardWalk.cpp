// Players walk over the border of a split town and back, each over a worse network
// than the one before, and keep their world. A crate slides to and fro beside them. The
// floors end exactly at the border, so all of them stand on what another shard owns for
// the last metre before they change shard.

#include "../fixtures/ShardTown.hpp"

#include <engine/scene/streaming/ShardPassenger.hpp>
#include <engine/testing/Suite.hpp>

#include <algorithm>
#include <cmath>
#include <deque>

TEST_SUITE_ID("server.e2e.shardwalk")
TEST_TIER("e2e")
TEST_DEPENDS("server.e2e.shardplayers")
TEST_DEPENDS("engine.net.lossytransport")

namespace {
	using namespace engine;
	using namespace shard_town;

	constexpr int CROSSINGS = 8;
	// The tops of the floors are at 1.5, and a crate that rests on one is at 2.5.
	constexpr double CRATE_RESTS = 2.5;

	// Slides slowly, falls freely, and starts over in each shard.
	constexpr const char *SLIDE = R"(
local crate = script.Parent
crate:SetAttribute("Starts", (crate:GetAttribute("Starts") or 0) + 1)
game:GetService("RunService").Heartbeat:Connect(function()
	local way = crate:GetAttribute("Way") or 1
	if crate.Position.X * way > 3 then
		way = -way
		crate:SetAttribute("Way", way)
	end
	crate:SetLinearVelocity(Vector3.new(way * 3, crate:GetLinearVelocity().Y, 0))
	if crate.Position.Y < (crate:GetAttribute("Lowest") or 100) then
		crate:SetAttribute("Lowest", crate.Position.Y)
		crate:SetAttribute("LowestAt", crate.Position.X)
		crate:SetAttribute("LowestStart", crate:GetAttribute("Starts"))
	end
end)
)";

	net::NetworkProfile Late(double seconds, float loss) {
		net::NetworkProfile profile;
		profile.Name = "late";
		profile.Up.LatencySeconds = profile.Down.LatencySeconds = seconds;
		profile.Up.JitterSeconds = profile.Down.JitterSeconds = seconds / 5.0;
		profile.Up.LossChance = profile.Down.LossChance = loss;
		return profile;
	}

	// One player that goes from one side to the other and back.
	struct Walker {
		Walker(uint16_t port, uint8_t seed, net::NetworkProfile network, float lane)
			: Client(port, seed, std::move(network)), Lane(lane) {}

		Player Client;
		float Lane;
		// Which side it is on its way to, and how often it has changed its mind.
		float Side = 1.0f;
		bool Lonely = false;
		bool Fell = false;
		bool Saw = false;
		bool Blind = false;
		// The lowest it was, so a dip that ends on the next floor counts too.
		float Lowest = 100.0f;
		// The furthest it was along the border, which says how late it steers.
		float Widest = 0.0f;
		bool Done = false;

		std::optional<Vector3> At() const {
			const Entity body = scene::CharacterOf(*Client.Replica, Client.Self);
			const auto *rig = Client.Replica->Get<scene::Character>(body);
			const auto *placed = rig == nullptr ? nullptr : Client.Replica->Get<scene::Transform>(rig->Root);
			return placed == nullptr ? std::nullopt : std::optional<Vector3>(placed->Frame.Position);
		}

		// Whether its replica holds both sides, which are near enough for that.
		bool SeesBothSides() const {
			return Client.Count("west") == 1 && Client.Count("east") == 1 && Client.Count("floor1") == 1 &&
				   Client.Count("floor2") == 1;
		}

		void Step() {
			// It is never without its body, whichever server it hears.
			if (!Client.Stands()) Lonely = true;
			const auto at = At();
			if (!at || Done) return;
			// Once there, it is there for good, whichever shard the client hears.
			Saw = Saw || SeesBothSides();
			if (Saw && !SeesBothSides()) Blind = true;
			if (at->Y < 0.0f) Fell = true;
			Lowest = std::min(Lowest, at->Y);
			Widest = std::max(Widest, std::abs(at->Z));
			const bool arrived = Client.World == (Side > 0.0f ? "Town~1" : "Town") && at->X * Side > 3.0f;
			if (arrived && Saw) {
				if (Client.Crossings >= CROSSINGS && Side < 0.0f) {
					Done = Client.Walk({});
					return;
				}
				Side = -Side;
			}
			const Vector3 way{Side * 5.0f - at->X, 0.0f, Lane - at->Z};
			const float far = way.Magnitude();
			// Three ticks of standing for one of walking, so it is on its neighbour's floor
			// for long enough to fall when that is not there.
			(void)Client.Walk(far > 0.5f && Client.Inputs % 4 == 0 ? way * (1.0f / far) : Vector3{});
		}
	};
}

TEST_CASE("players walk over the border of a split town and back", "[server][hosts][shards]") {
	if (!std::filesystem::exists(ServerProgram())) SKIP("the server program was not built into this preset");
	const auto game = SaveTown("server-e2e-shard-walk.agame", [](Store &store, Entity workspace) {
		// Each floor is wide, because a walker hears late where it is.
		for (int cell = -2; cell < 2; cell++)
			(void)Block(
				store,
				"floor" + std::to_string(cell + 2),
				workspace,
				{static_cast<float>(cell) * 20.0f + 10.0f, 1.0f, 10.0f},
				{20.0f, 1.0f, 120.0f}
			);
		const Entity pad = Make(store, "SpawnLocation", "pad", workspace);
		Put(store, pad, "Size", Vector3{4.0f, 1.0f, 4.0f});
		Put(store, pad, "Position", Vector3{-12.0f, 1.1f, 10.0f});
		Put(store, pad, "Anchored", true);
		const Entity crate = Block(
			store,
			"crate",
			workspace,
			{-2.0f, static_cast<float>(CRATE_RESTS), 30.0f},
			{2.0f, 2.0f, 2.0f},
			false
		);
		(void)Script(store, crate, "slide.luau", SLIDE);
		(void)Block(store, "west", workspace, {-15.0f, 4.0f, 2.0f}, {1.0f, 1.0f, 1.0f});
		(void)Block(store, "east", workspace, {15.0f, 4.0f, 2.0f}, {1.0f, 1.0f, 1.0f});
	});

	server::Options options = TownOptions(game);
	options.Listening = true;
	options.RemoteWorlds = {"Town~1"};
	server::Server driver;
	REQUIRE(driver.Initialise(options));
	parallel::Process host;
	Join(host, driver, "east", game, true);
	const uint16_t port = driver.ListeningOn().Port;

	std::deque<Walker> walkers;
	walkers.emplace_back(port, uint8_t{61}, net::NetworkProfile{}, 4.0f);
	walkers.emplace_back(port, uint8_t{62}, Late(0.05, 0.0f), 10.0f);
	walkers.emplace_back(port, uint8_t{63}, Late(0.15, 0.01f), 16.0f);

	// At the pace of a real client, or everything on its way is minutes of walking.
	const auto run = [&](const std::function<bool()> &so, const std::function<void()> &each, int seconds) {
		using Clock = std::chrono::steady_clock;
		const auto deadline = Clock::now() + std::chrono::seconds(seconds);
		auto next = Clock::now();
		while (!so()) {
			if (Clock::now() >= deadline) return false;
			for (Walker &walker : walkers)
				walker.Client.Poll();
			each();
			(void)driver.Run();
			next += std::chrono::microseconds(16'667);
			std::this_thread::sleep_until(next);
			next = std::max(next, Clock::now() - std::chrono::milliseconds(100));
		}
		return true;
	};
	const auto passengers = [&] {
		std::map<uint64_t, scene::ShardPassenger> held;
		driver.Enter([&](Store &store) {
			for (const Walker &walker : walkers)
				if (const auto *passenger = store.Get<scene::ShardPassenger>(walker.Client.Self))
					held.emplace(walker.Client.Self.Id, *passenger);
		});
		return held;
	};
	REQUIRE(run(
		[&] {
			return passengers().size() == walkers.size() &&
				   std::ranges::all_of(walkers, [](const Walker &walker) { return walker.Client.Stands(); });
		},
		[] {},
		30
	));

	const bool walked =
		run([&] { return std::ranges::all_of(walkers, [](const Walker &walker) { return walker.Done; }); },
			[&] {
				for (Walker &walker : walkers)
					walker.Step();
			},
			90);
	for (const Walker &walker : walkers) {
		const auto at = walker.At().value_or(Vector3{});
		CAPTURE(
			walker.Client.World,
			walker.Client.Crossings,
			walker.Client.Inputs,
			at.X,
			at.Y,
			at.Z,
			walker.Side,
			walker.Widest
		);
		CAPTURE(walker.Lowest);
		CHECK(walker.Client.Crossings >= CROSSINGS);
		CHECK(walker.Client.Lost == 0);
		CHECK(walker.Client.Unclaimed == 0);
		CHECK_FALSE(walker.Lonely);
		CHECK_FALSE(walker.Fell);
		CHECK_FALSE(walker.Blind);
	}
	// Each of them saw the crate cross and never without a floor.
	for (const Walker &walker : walkers) {
		CAPTURE(
			walker.Client.Attribute("crate", "LowestAt").Double,
			walker.Client.Attribute("crate", "LowestStart").Double
		);
		CHECK(walker.Client.Count("crate") == 1);
		CHECK(walker.Client.Attribute("crate", "Starts").Double >= 4.0);
		CHECK(walker.Client.Attribute("crate", "Lowest").Double > CRATE_RESTS - 0.1);
		CHECK(walker.Lowest > 3.3f);
	}
	REQUIRE(walked);

	// Every input was used once, by whichever shard had the player.
	CHECK(run(
		[&] {
			return std::ranges::all_of(passengers(), [&](const auto &held) {
				return std::ranges::any_of(walkers, [&](const Walker &walker) {
					return walker.Client.Self.Id == held.first &&
						   held.second.InputThrough == walker.Client.Inputs;
				});
			});
		},
		[] {},
		10
	));
	const auto held = passengers();
	REQUIRE(held.size() == walkers.size());
	for (const Walker &walker : walkers)
		CHECK(held.at(walker.Client.Self.Id).InputsTaken == walker.Client.Inputs);
	// The last of them came over a moment ago, and that has to travel.
	CHECK(run(
		[&] {
			return std::ranges::all_of(walkers, [&](const Walker &walker) {
				return scene::PlayerCount(*walker.Client.Replica) == walkers.size();
			});
		},
		[] {},
		10
	));

	driver.Shutdown();
	host.Kill();
	host.Wait();
	std::error_code ignored;
	std::filesystem::remove(game, ignored);
}
