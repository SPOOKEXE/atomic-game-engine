// The edits of a planet on a client: those near it and no others, more as it walks, and the
// ones it left behind let go.

#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/replication/Authority.hpp>
#include <engine/replication/Defaults.hpp>
#include <engine/replication/Replica.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/planets/Planets.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/scene/terrain/TerrainEdits.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.replication.planetedits")
TEST_DEPENDS("engine.replication.stream")
TEST_DEPENDS("engine.scene.planetedits")

using namespace engine;

namespace {
	// The immutable host policy may first be consumed by another suite.
	[[maybe_unused]] const bool EDITS_REGISTERED = [] {
		scene::RegisterSceneClasses();
		return true;
	}();

	constexpr double RADIUS = 500'000.0;
	constexpr uint64_t VIEWER = 7;

	// A planet, its server and one client with a player on it, with the wire between them.
	struct Joining {
		ecs::Store Server{"edits.server"}, Client{"edits.client"};
		scene::TerrainInterest Interest;
		replication::Authority Authority;
		replication::Replica Replica;
		replication::ClientId Handle;
		ecs::Entity Player;
		uint64_t Now = 0;
		size_t Bytes = 0;
		// Bytes a second the link takes, or nought for no limit.
		double Rate = 0.0;

		explicit Joining(bool round) {
			(void)scene::InstallServices(Server);
			const ecs::Entity terrain = scene::TerrainInstanceOf(Server);
			Server.GetMutable<scene::SmoothTerrain>(terrain)->Smooth = true;
			Server.GetMutable<scene::Terrain>(terrain)->Enabled = false;
			if (round) {
				const ecs::Entity planet =
					Server.CreateInstance(ecs::Classes::Find(core::Name("TerrainPlanet")), "Planet");
				Server.GetMutable<scene::TerrainPlanet>(planet)->Radius = float(RADIUS);
				Server.GetMutable<scene::TerrainPlanet>(planet)->Position = {};
				Server.SetParent(planet, terrain);
			}
			Player = scene::AddPlayer(Server, "somebody");
			REQUIRE(scene::LoadCharacter(Server, Player, core::CFrame(At(0.0))) != ecs::NULL_ENTITY);
		}

		// So many metres along the ground from the top of the planet.
		static core::Vector3 At(double metres) {
			const double angle = metres / RADIUS;
			return {float(std::sin(angle) * RADIUS), float(std::cos(angle) * RADIUS), 0.0f};
		}

		void Stand(double metres) {
			const auto *character = Server.Get<scene::Character>(scene::CharacterOf(Server, Player));
			scene::Transform moved = *Server.Get<scene::Transform>(character->Root);
			moved.Frame = core::CFrame(At(metres));
			Server.Set(character->Root, moved);
		}

		void Join() {
			for (const auto &component : replication::DefaultReplicatedComponents())
				Authority.Replicate(core::Name(component.Name), component.Detection, component.Resource);
			Authority.SetInterestBatch([this](
										   replication::ClientId,
										   const ecs::Store &,
										   std::span<const ecs::Entity> candidates,
										   std::span<uint8_t> accepted
									   ) {
				std::ranges::fill(accepted, uint8_t(1));
				Interest.Narrow(VIEWER, candidates, accepted);
			});
			Handle = Authority.Admit();
		}

		// @return The ticks it took until the client had joined, or all of them.
		int Run(int ticks) {
			for (int tick = 0; tick < ticks; tick++) {
				if (Rate > 0.0) Authority.SetAllowance(Handle, size_t(Rate / 60.0), size_t(Rate / 60.0));
				Interest.Prepare(
					Server,
					std::array{
						scene::TerrainInterest::Viewer{VIEWER, Player, Authority.StatusOf(Handle).Streaming}
					}
				);
				Authority.Publish(Server, ++Now);
				for (const auto &message : Authority.Outgoing(Handle)) {
					Bytes += message.size();
					Replica.Receive(Client, message);
				}
				// As a client does with what it is told to forget.
				for (const ecs::Entity gone : Replica.Forgotten())
					Client.Destroy(gone);
				Replica.ClearForgotten();
				const auto answer = Replica.Acknowledge();
				if (!answer.empty()) Authority.Receive(Handle, answer);
				Server.ClearChanges();
			}
			return int(Now);
		}
	};

	// The keys of the regions a machine has.
	std::set<uint64_t> KeysOf(ecs::Store &store) {
		std::set<uint64_t> keys;
		store.Each<const scene::TerrainRegion>([&](ecs::Entity, const scene::TerrainRegion &region) {
			keys.insert(region.Key);
		});
		return keys;
	}

	// Digs `side` by `side` bricks, two deep, round a place so many metres along the ground.
	void Dig(ecs::Store &store, double metres, int32_t side) {
		const core::Vector3 at = Joining::At(metres);
		std::vector<scene::TerrainPlacedBrick> bricks;
		for (int32_t x = 0; x < side; ++x)
			for (int32_t z = 0; z < side; ++z)
				for (int32_t deep = 0; deep < 2; ++deep) {
					const scene::TerrainBrickKey key{
						int32_t(std::floor(at.X / 16.0f)) + x - side / 2,
						int32_t(std::floor(at.Y / 16.0f)) - deep,
						z - side / 2
					};
					auto brick = std::make_shared<scene::TerrainBrick>();
					for (size_t corner = 0; corner < brick->Distance.size(); ++corner)
						brick->Distance[corner] =
							int8_t((corner / 16 % 16 * 9 + size_t(key.X * 5 + key.Z)) & 127);
					bricks.push_back({key, std::move(brick), 0});
				}
		REQUIRE(scene::SetTerrainBricks(store, bricks));
	}
}

TEST_CASE(
	"a client of a planet is sent the edits near it, and others as it walks", "[replication][terrain]"
) {
	Joining pair(true);
	// Where the player stands, a hut 10 km on, another 200 km on, and a crater of 1 km that is
	// 40 km away.
	Dig(pair.Server, 0.0, 6);
	const std::set<uint64_t> here = KeysOf(pair.Server);
	const auto after = [&](double metres, int32_t side) {
		const std::set<uint64_t> before = KeysOf(pair.Server);
		Dig(pair.Server, metres, side);
		std::set<uint64_t> fresh = KeysOf(pair.Server);
		std::erase_if(fresh, [&](uint64_t key) { return before.contains(key); });
		return fresh;
	};
	const std::set<uint64_t> hut = after(10'000.0, 2), far = after(200'000.0, 2),
							 crater = after(-40'000.0, 64);
	const auto has = [&](const std::set<uint64_t> &wanted) {
		const std::set<uint64_t> held = KeysOf(pair.Client);
		return size_t(std::ranges::count_if(wanted, [&](uint64_t key) { return held.contains(key); }));
	};

	pair.Join();
	int ticks = 0;
	while (ticks < 2000 && (!pair.Replica.Joined() || has(here) + has(crater) < here.size() + crater.size()))
		ticks = pair.Run(1);
	CHECK(ticks < 600);
	CHECK(has(here) == here.size());
	CHECK(has(crater) == crater.size());
	CHECK(has(hut) == 0);
	CHECK(has(far) == 0);
	WARN(
		"the join and " << here.size() + crater.size() << " edited regions took " << ticks << " ticks and "
						<< pair.Bytes / 1024 << " KiB"
	);

	// It walks past the hut and away, and what is dug beside it meanwhile comes at once.
	for (double metres = 0.0; metres <= 9'000.0; metres += 100.0) {
		pair.Stand(metres);
		pair.Run(1);
	}
	pair.Run(30);
	CHECK(has(hut) == hut.size());
	CHECK(has(far) == 0);
	const std::set<uint64_t> fresh = after(9'000.0, 2);
	pair.Run(10);
	CHECK(has(fresh) == fresh.size());
	pair.Stand(199'000.0);
	pair.Run(120);
	CHECK(has(far) == far.size());
	CHECK(has(hut) == 0);
	CHECK(has(here) == 0);
	CHECK(KeysOf(pair.Client) == far);

	// The ground under it is the server's.
	const auto field = scene::TerrainSnapshotOf(pair.Client);
	const scene::TerrainSnapshot truth = scene::TerrainSnapshotOf(pair.Server);
	size_t wrong = 0;
	for (const scene::TerrainPlacedBrick &brick : field.Volume->Bricks()) {
		const scene::TerrainPlacedBrick *const there = truth.Volume->FindPlaced(brick.Key);
		wrong += there == nullptr || there->Signature != brick.Signature ? 1 : 0;
	}
	CHECK(field.Volume->Bricks().size() == 8);
	CHECK(wrong == 0);
}

TEST_CASE(
	"who joins beside a town is in at once, and has the ground nearest them first", "[replication][terrain]"
) {
	Joining pair(true);
	// A town of 1.6 km a side, and a link that takes 20 megabits a second.
	Dig(pair.Server, 0.0, 100);
	const std::set<uint64_t> town = KeysOf(pair.Server);
	pair.Join();
	pair.Rate = 20'000'000.0 / 8.0;
	// Voxels to the nearest region a client lacks, and to the furthest it has.
	const auto reaches = [&] {
		const std::set<uint64_t> held = KeysOf(pair.Client);
		double lacks = 1.0e9, has = 0.0;
		pair.Server.Each<const scene::TerrainRegion>([&](ecs::Entity, const scene::TerrainRegion &region) {
			const double away = std::hypot((region.X + 0.5) * 32.0, (region.Z + 0.5) * 32.0);
			if (held.contains(region.Key))
				has = std::max(has, away);
			else
				lacks = std::min(lacks, away);
		});
		return std::pair(lacks, has);
	};
	int joined = 0;
	while (joined < 600 && !pair.Replica.Joined())
		joined = pair.Run(1);
	CHECK(joined < 60);
	auto [lacks, has] = reaches();
	CHECK(lacks > scene::TERRAIN_EDITS_NEAR);
	CHECK(KeysOf(pair.Client).size() < town.size() / 4);
	size_t out = 0;
	int ticks = joined;
	while (ticks < 6000 && KeysOf(pair.Client).size() < town.size()) {
		ticks = pair.Run(10);
		std::tie(lacks, has) = reaches();
		// A patch is 128 voxels wide, and some are on the way.
		out += lacks + 600.0 < has ? 1 : 0;
	}
	CHECK(out == 0);
	CHECK(KeysOf(pair.Client) == town);
	WARN(
		"joined after " << joined << " ticks, and all " << town.size() << " regions, " << pair.Bytes / 1024
						<< " KiB, after " << ticks
	);
}

TEST_CASE("a client of flat ground is sent every edit of it", "[replication][terrain]") {
	Joining pair(false);
	Dig(pair.Server, 0.0, 4);
	Dig(pair.Server, 100'000.0, 4);
	pair.Join();
	pair.Run(200);
	REQUIRE(pair.Replica.Joined());
	CHECK_FALSE(pair.Interest.Active());
	CHECK(KeysOf(pair.Client) == KeysOf(pair.Server));
}
