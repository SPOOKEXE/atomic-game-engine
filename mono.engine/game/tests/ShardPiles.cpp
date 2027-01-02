// A pile over a border: one shard solves it, nothing of it is lost or made twice, and
// it comes to rest.

#include "ShardHalves.hpp"

#include <engine/core/types/Vector3.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/streaming/ShardGhosts.hpp>
#include <engine/scene/streaming/ShardPiles.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <map>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.game.shardpiles")
TEST_DEPENDS("engine.game.shardghosts")

using namespace shard_halves;

namespace {
	constexpr int CRATES = 30;

	struct Crate {
		size_t Owner = 0;
		Vector3 At;
		Vector3 Speed;
		float Mass = 0.0f;
		bool Guest = false;
	};

	// Every crate each shard has at the end of its tick. Between two ticks one that crosses
	// is in nobody's world.
	struct Counted {
		using Crates = std::map<std::string, Crate>;
		std::vector<Crates> Shards;

		explicit Counted(Halves &town) : Shards(town.Ids.size()) {
			for (size_t shard = 0; shard < Shards.size(); shard++)
				(void)town.Machine.Worlds().Enter(town.Ids[shard], [&](Store &, ecs::Scheduler &systems) {
					systems.Add("test.crates", ecs::Phase::Replication, [this, shard](Store &store) {
						Shards[shard] = CratesOf(store, shard);
					});
				});
		}

		static Crates CratesOf(const Store &store, size_t shard) {
			Crates out;
			store.EachChild(scene::WorkspaceOf(store), [&](Entity row) {
				const std::string name(store.InstanceNameOf(row).Text());
				if (!name.starts_with("crate") || scene::IsGhost(store, row)) return;
				// It has none before its first step.
				const auto *motion = store.Get<scene::Motion>(row);
				out[name] = Crate{
					shard,
					store.Get<scene::Transform>(row)->Frame.Position,
					motion == nullptr ? Vector3{} : motion->Linear,
					scene::MassOf(
						*store.Get<scene::Collider>(row),
						*store.Get<scene::RigidBody>(row),
						store.Get<scene::PhysicsProperties>(row)
					),
					store.Has<scene::ShardGuest>(row),
				};
			});
			return out;
		}

		// @param twice Counts those that are in two shards.
		Crates All(int &twice) const {
			Crates out;
			for (const Crates &shard : Shards)
				for (const auto &[name, crate] : shard)
					if (!out.emplace(name, crate).second) twice++;
			return out;
		}
	};
}

TEST_CASE("a pile dropped on a border comes to rest in one shard, whole", "[game][shards][piles]") {
	Halves town([](Store &store) {
		(void)Block(store, "floorwest", {-20.0f, 0.0f, 10.0f}, {40.0f, 1.0f, 40.0f}, true);
		(void)Block(store, "flooreast", {20.0f, 0.0f, 10.0f}, {40.0f, 1.0f, 40.0f}, true);
		// Five layers of six, each over the border by a different amount.
		for (int at = 0; at < CRATES; at++) {
			const int layer = at / 6, column = at % 6;
			(void)Block(
				store,
				"crate" + std::to_string(at),
				{-5.0f + column * 2.0f + (layer % 2) * 0.9f, 2.0f + layer * 2.2f, 10.0f},
				{1.9f, 1.9f, 1.9f},
				false
			);
		}
	});
	int twice = 0;
	size_t fewest = CRATES, most = 0;
	int moves = 0, changed = 0;
	Counted counted(town);
	town.Tick();
	std::map<std::string, Crate> last = counted.All(twice);
	REQUIRE(last.size() == CRATES);
	const auto weigh = [](const std::map<std::string, Crate> &crates) {
		float mass = 0.0f;
		for (const auto &[name, crate] : crates)
			mass += crate.Mass;
		return mass;
	};
	const float whole = weigh(last);
	REQUIRE(whole > 0.0f);
	for (int tick = 0; tick < 900; tick++) {
		town.Tick();
		auto now = counted.All(twice);
		fewest = std::min(fewest, now.size());
		most = std::max(most, now.size());
		// By name, so the sum is made in the same order every time.
		changed += weigh(now) == whole ? 0 : 1;
		if (tick >= 600)
			for (const auto &[name, crate] : now)
				moves += last.contains(name) && last.at(name).Owner != crate.Owner ? 1 : 0;
		last = std::move(now);
	}
	CHECK(twice == 0);
	CHECK(fewest == CRATES);
	CHECK(most == CRATES);
	CHECK(changed == 0);
	// Nobody passes it to and fro.
	CHECK(moves == 0);

	bool guests = false;
	for (const auto &[name, crate] : last) {
		INFO(name << " in " << crate.Owner << " at " << crate.At.X << ", " << crate.At.Y);
		CHECK(crate.At.Y > 1.0f);
		CHECK(crate.Speed.Magnitude() < 0.05f);
		guests |= crate.Guest;
		// Whatever it touches is in the same shard.
		for (const auto &[other, beside] : last) {
			if (name >= other) continue;
			const Vector3 apart = crate.At - beside.At;
			const bool touches = std::max({std::abs(apart.X), std::abs(apart.Y), std::abs(apart.Z)}) < 1.9f;
			if (touches) {
				INFO("touches " << other << " in " << beside.Owner);
				CHECK(crate.Owner == beside.Owner);
			}
		}
	}
	CHECK(guests);
}

TEST_CASE("a guest goes home when the pile is gone", "[game][shards][piles]") {
	Halves town([](Store &store) {
		(void)Block(store, "floorwest", {-20.0f, 0.0f, 10.0f}, {40.0f, 1.0f, 40.0f}, true);
		(void)Block(store, "flooreast", {20.0f, 0.0f, 10.0f}, {40.0f, 1.0f, 40.0f}, true);
		// One of the east leans on two of the west.
		(void)Block(store, "crate0", {-2.9f, 1.5f, 10.0f}, {1.9f, 1.9f, 1.9f}, false);
		(void)Block(store, "crate1", {-2.9f, 3.45f, 10.0f}, {1.9f, 1.9f, 1.9f}, false);
		(void)Block(store, "crate2", {2.0f, 6.0f, 10.0f}, {11.0f, 1.0f, 1.9f}, false);
	});
	Counted counted(town);
	int twice = 0;
	bool visited = false;
	for (int tick = 0; tick < 240 && !visited; tick++) {
		town.Tick();
		const auto crates = counted.All(twice);
		REQUIRE(crates.size() == 3);
		visited = crates.at("crate2").Owner == 0 && crates.at("crate2").Guest;
	}
	REQUIRE(visited);
	// What it leaned on goes away.
	(void)town.In(0, [](Store &store) {
		for (const char *name : {"crate0", "crate1"})
			store.DestroyInstance(store.FindFirstChild(scene::WorkspaceOf(store), name));
		return true;
	});
	bool home = false;
	for (int tick = 0; tick < 240 && !home; tick++) {
		town.Tick();
		const auto crates = counted.All(twice);
		REQUIRE(crates.size() == 1);
		home = crates.at("crate2").Owner == 1;
	}
	CHECK(home);
	CHECK(twice == 0);
	CHECK_FALSE(counted.All(twice).at("crate2").Guest);
}
