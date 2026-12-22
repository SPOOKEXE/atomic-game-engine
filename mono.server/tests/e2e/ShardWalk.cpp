// Players walk over the border of a split town and back, each over a worse network
// than the one before, and keep their world.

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
		// The furthest it was along the border, which says how late it steers.
		float Widest = 0.0f;
		bool Done = false;

		std::optional<Vector3> At() const {
			const Entity body = scene::CharacterOf(*Client.Replica, Client.Self);
			const auto *rig = Client.Replica->Get<scene::Character>(body);
			const auto *placed = rig == nullptr ? nullptr : Client.Replica->Get<scene::Transform>(rig->Root);
			return placed == nullptr ? std::nullopt : std::optional<Vector3>(placed->Frame.Position);
		}

		// Whether its replica holds the side it is on, and nothing of the other one.
		bool SeesItsSide() const {
			const bool east = Client.World == "Town~1";
			return Client.Count("west") == (east ? 0u : 1u) && Client.Count("east") == (east ? 1u : 0u) &&
				   Client.Count("floor1") == (east ? 0u : 1u) && Client.Count("floor2") == (east ? 1u : 0u);
		}

		void Step() {
			// It is never without its body, whichever server it hears.
			if (!Client.Stands()) Lonely = true;
			const auto at = At();
			if (!at || Done) return;
			if (at->Y < 0.0f) Fell = true;
			Widest = std::max(Widest, std::abs(at->Z));
			const bool arrived = Client.World == (Side > 0.0f ? "Town~1" : "Town") && at->X * Side > 3.0f;
			if (arrived && SeesItsSide()) {
				if (Client.Crossings >= CROSSINGS && Side < 0.0f) {
					Done = Client.Walk({});
					return;
				}
				Side = -Side;
			}
			const Vector3 way{Side * 5.0f - at->X, 0.0f, Lane - at->Z};
			const float far = way.Magnitude();
			(void)Client.Walk(far > 0.5f ? way * (1.0f / far) : Vector3{});
		}
	};
}

TEST_CASE("players walk over the border of a split town and back", "[server][hosts][shards]") {
	if (!std::filesystem::exists(ServerProgram())) SKIP("the server program was not built into this preset");
	const auto game = SaveTown("server-e2e-shard-walk.agame", [](Store &store, Entity workspace) {
		// Each floor reaches past the border, because a body stands on what its own
		// shard holds, and is wide, because a walker hears late where it is.
		for (int cell = -2; cell < 2; cell++)
			(void)Block(
				store,
				"floor" + std::to_string(cell + 2),
				workspace,
				{static_cast<float>(cell) * 20.0f + 10.0f, 1.0f, 10.0f},
				{26.0f, 1.0f, 120.0f}
			);
		const Entity pad = Make(store, "SpawnLocation", "pad", workspace);
		Put(store, pad, "Size", Vector3{4.0f, 1.0f, 4.0f});
		Put(store, pad, "Position", Vector3{-12.0f, 1.1f, 10.0f});
		Put(store, pad, "Anchored", true);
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

	const bool walked = run(
		[&] { return std::ranges::all_of(walkers, [](const Walker &walker) { return walker.Done; }); },
		[&] {
			for (Walker &walker : walkers)
				walker.Step();
		},
		90
	);
	for (const Walker &walker : walkers) {
		const auto at = walker.At().value_or(Vector3{});
		CAPTURE(walker.Client.World, walker.Client.Crossings, walker.Client.Inputs, at.X, at.Y, at.Z, walker.Side, walker.Widest);
		CHECK(walker.Client.Crossings >= CROSSINGS);
		CHECK(walker.Client.Lost == 0);
		CHECK(walker.Client.Unclaimed == 0);
		CHECK_FALSE(walker.Lonely);
		CHECK_FALSE(walker.Fell);
	}
	REQUIRE(walked);

	// Every input was used once, by whichever shard had the player.
	CHECK(run(
		[&] {
			return std::ranges::all_of(passengers(), [&](const auto &held) {
				return std::ranges::any_of(walkers, [&](const Walker &walker) {
					return walker.Client.Self.Id == held.first && held.second.InputThrough == walker.Client.Inputs;
				});
			});
		},
		[] {},
		10
	));
	const auto held = passengers();
	REQUIRE(held.size() == walkers.size());
	for (const Walker &walker : walkers) {
		CHECK(held.at(walker.Client.Self.Id).InputsTaken == walker.Client.Inputs);
		CHECK(scene::PlayerCount(*walker.Client.Replica) == walkers.size());
	}

	driver.Shutdown();
	host.Kill();
	host.Wait();
	std::error_code ignored;
	std::filesystem::remove(game, ignored);
}
