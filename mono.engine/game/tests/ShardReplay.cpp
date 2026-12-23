// One shard of a split town replays alone from what its host was told, and ends in
// the very state it had: bodies and a cell that came and went, copies of the other
// side, and the tables.

#include "ShardRig.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/scene/streaming/ShardGhosts.hpp>
#include <engine/scene/streaming/StreamingLeases.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/script/Instances.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Recording.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.game.shardreplay")
TEST_DEPENDS("engine.game.shardcells")

using engine::core::ByteReader;
using engine::core::CFrame;
using engine::core::Name;
using engine::core::Vector3;
using engine::ecs::Classes;
using engine::ecs::Entity;
using engine::ecs::Store;
using namespace engine;
using namespace engine::world;
using namespace shard_rig;

namespace {
	constexpr uint64_t AUTHORED = 4;
	constexpr int CRATES = 12;
	constexpr CellUnit SHED{7, 0, 0};

	template <class T> void Set(Store &store, Entity row, std::string_view property, const T &value) {
		REQUIRE(store.SetProperty(row, Name(property), &value, sizeof(T)));
	}

	void BuildTown(Store &store) {
		scene::RegisterSceneComponents();
		scene::RegisterSceneClasses();
		(void)script::ScriptClass();
		(void)scene::InstallServices(store);
		const Entity service = scene::WorldStreamingServiceOf(store);
		Set(store, service, "CellSize", Vector3{10.0f, 10.0f, 10.0f});
		Set(store, service, "Simulation", Name("SuspendWhenEmpty"));
		Set(store, service, "StreamingRange", 12.0f);
		Set(store, service, "LeaveRange", 12.0f);
		Set(store, service, "Enabled", true);
		for (int at = 0; at < CRATES; at++) {
			const Entity crate = store.CreateInstance(Classes::Find(Name("Part")), "crate");
			(void)store.SetParent(crate, scene::WorkspaceOf(store));
			// The last ones stand in the shed, and the others are always on their way.
			const bool stands = at >= CRATES - 3;
			const float x = stands ? 75.0f : static_cast<float>(at * 6 - 24);
			store.Set(crate, scene::Transform{CFrame(Vector3{x, 5.0f, static_cast<float>(at) * 0.5f})});
			scene::Motion motion;
			motion.Linear = {stands ? 0.0f : at % 2 == 0 ? 14.0f : -11.0f, 0.0f, 0.0f};
			store.Set(crate, motion);
			store.Set(crate, scene::BodyIdentity{{AUTHORED, static_cast<uint64_t>(at) + 1}, 1});
		}
		(void)scene::AssignCells(store);
		// Nobody plays, and the middle of the town runs all the same.
		scene::StreamingLease lease;
		lease.Centre = {0.0f, 5.0f, 5.0f};
		lease.HalfExtent = {35.0f, 5.0f, 5.0f};
		lease.Needs = world::CellNeed::Simulation;
		REQUIRE(scene::TakeStreamingLease(store, lease, 600.0f) != 0);
	}

	// To and fro over the border between two walls.
	void Systems(ecs::Scheduler &systems, std::function<void(Store &)> census) {
		scene::RegisterCellSimulationSystem(systems, {});
		systems.Add("test.walk", ecs::Phase::Simulation, [](Store &store) {
			std::vector<Entity> bodies;
			store.Each<const scene::Motion>([&](Entity body, const scene::Motion &) {
				if (!store.Has<scene::Suspended>(body)) bodies.push_back(body);
			});
			for (const Entity body : bodies) {
				scene::Motion motion = *store.Get<scene::Motion>(body);
				scene::Transform placed = *store.Get<scene::Transform>(body);
				placed.Frame.Position.X += motion.Linear.X / 60.0f;
				if (std::abs(placed.Frame.Position.X) > 30.0f)
					motion.Linear.X = std::copysign(motion.Linear.X, -placed.Frame.Position.X);
				store.Set(body, placed);
				store.Set(body, motion);
			}
		});
		systems.Add("test.count", ecs::Phase::PostSimulation, std::move(census));
	}
}

TEST_CASE("one shard replays alone to the state it ended in", "[game][shards][recording]") {
	std::map<std::string, std::vector<std::byte>> recordings;
	uint64_t crossings = 0;
	{
		Rig rig(
			Town{
				BuildTown,
				Systems,
				[](const Store &, Entity, const scene::BodyIdentity &) { return true; },
				AUTHORED,
				CRATES,
			}
		);
		rig.Counted.Records = true;
		rig.RepeatEvery = 7;
		// Those in the shed are out of the world by then, where the rig does not look.
		rig.Tick(60, false);
		std::string reason;
		REQUIRE(rig.Machine.MoveCell(Name("Town"), SHED, 0, reason).has_value());
		rig.Tick(240, false);
		INFO(rig.Wrong);
		REQUIRE(rig.Wrong == "");
		crossings = rig.Crossings();
		CHECK(crossings >= 5);
		REQUIRE_FALSE(rig.Machine.MovesOf(Name("Town"))->Outcomes().empty());
		INFO(rig.Machine.MovesOf(Name("Town"))->Outcomes().back().Reason);
		CHECK(rig.Machine.MovesOf(Name("Town"))->Outcomes().back().Moved);
		rig.Hosts.clear();
		recordings = std::move(rig.Counted.Recordings);
	}

	REQUIRE(recordings.contains("Town"));
	REQUIRE(recordings.contains("Town~1"));
	for (const char *name : {"Town", "Town~1"}) {
		INFO(name);
		const std::vector<std::byte> &bytes = recordings.at(name);
		Replayer replay;
		ByteReader reader(bytes);
		REQUIRE(replay.Load(reader));
		CHECK(replay.OfHost());
		REQUIRE(replay.RecordedEnd().has_value());

		Universe alone;
		TickExchangeHost host(alone);
		host.SetShardOpener([&](WorldId world, const CellTable &table, uint32_t shard, uint32_t block) {
			std::optional<uint64_t> authored;
			(void)alone.Enter(world, [&](Store &store) {
				std::string error;
				authored = game::OpenWorldShard(store, table, shard, block, error);
			});
			return authored;
		});
		host.SetShardTransfers(scene::ShardTransfers());
		REQUIRE(replay.Restore(alone, [](Universe &into, WorldId id) {
			(void)into.Enter(id, [](Store &, ecs::Scheduler &systems) { Systems(systems, [](Store &) {}); });
		}));
		// A universe cannot do it without the host side.
		CHECK_FALSE(replay.Step(alone));
		replay.Rewind();
		size_t frames = 0;
		while (replay.Step(alone, host))
			frames++;
		CHECK_FALSE(replay.Diverged());
		CHECK(frames == replay.Barriers());
		CHECK(FingerprintOf(alone) == replay.RecordedEnd());

		// Cut short anywhere it is refused whole.
		for (size_t size = 0; size < bytes.size(); size += 1 + bytes.size() / 97) {
			ByteReader cut(std::span<const std::byte>(bytes).first(size));
			Replayer broken;
			CHECK_FALSE(broken.Load(cut));
			CHECK(broken.Barriers() == 0);
		}
	}
}
