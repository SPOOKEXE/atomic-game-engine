// What a border with a thousand moving bodies on one side of it costs in a tick: the
// owner's answer, and writing the copies in the other shard.
//
// Both are done here as the tick exchange does them, without the links between. The
// plan allows them one millisecond.

#include <engine/core/Metrics.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/game/WorldShard.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/streaming/ShardGhosts.hpp>
#include <engine/scene/streaming/StreamingRegions.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/testing/Bench.hpp>
#include <engine/world/TickExchange.hpp>

#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.game.bench.shardghosts")

namespace shardghosts_bench {
	using namespace engine;
	using core::Name;
	using core::Vector3;
	using ecs::Entity;

	constexpr int BODIES = 1'000;

	[[noreturn]] void Refuse(const std::string &why) {
		std::cerr << "shard ghosts bench: " << why << '\n';
		std::abort();
	}

	struct Border {
		ecs::Store Home{"Town"};
		ecs::Store Other{"Town~1"};
		std::vector<Entity> Bodies;
		// Nothing runs in them but the clock.
		ecs::Scheduler Clock;
		world::TickExchangeReply Reply;
		uint64_t Tick = 0;

		Border() {
			game::RegisterGameClasses();
			const auto table = *world::CellTable::Create(Name("Town"), *world::ParseCellSplit("x:0"));
			uint32_t shard = 0;
			for (ecs::Store *store : {&Home, &Other}) {
				(void)scene::InstallServices(*store);
				const Entity service = scene::WorldStreamingServiceOf(*store);
				const Vector3 size{20.0f, 20.0f, 20.0f};
				const bool on = true;
				(void)store->SetProperty(service, Name("CellSize"), &size, sizeof(size));
				(void)store->SetProperty(service, Name("Enabled"), &on, sizeof(on));
				Bodies.clear();
				for (int at = 0; at < BODIES; at++) {
					const Entity body = store->CreateInstance(ecs::Classes::Find(Name("Part")), "body");
					(void)store->SetParent(body, scene::WorkspaceOf(*store));
					store->Set(
						body,
						scene::Transform{core::CFrame(
							Vector3{
								1.5f + static_cast<float>(at % 50), 5.0f, static_cast<float>(at / 50) * 2.0f
							}
						)}
					);
					store->Set(body, scene::Motion{});
					Bodies.push_back(body);
				}
				(void)scene::AssignCells(*store);
				std::string error;
				if (!game::OpenWorldShard(*store, table, shard, shard + 1, error)) Refuse(error);
				shard++;
			}
			// All of them are shown once before anything is timed.
			for (int tick = 0; tick < 8; tick++) {
				Serve();
				Apply();
			}
			if (Ghosts() != BODIES) Refuse(std::to_string(Ghosts()) + " bodies are shown");
			Move();
			Serve();
			std::cerr << "shard ghosts bench: " << Reply.Payload.size() << " bytes for " << BODIES
					  << " bodies\n";
			Apply();
		}

		int Ghosts() {
			int ghosts = 0;
			Home.Each<const scene::ShardGhost>([&](Entity, const scene::ShardGhost &) { ghosts++; });
			return ghosts;
		}
		// Carries all bodies out of range or back, and ticks until the other shard shows that.
		void Carry(float by) {
			for (const Entity body : Bodies) {
				scene::Transform placed = *Other.Get<scene::Transform>(body);
				placed.Frame.Position.X += by;
				Other.Set(body, placed);
			}
			const int goal = by > 0.0f ? 0 : BODIES;
			for (int tick = 0; Ghosts() != goal; tick++) {
				if (tick == 64) Refuse(std::to_string(Ghosts()) + " bodies are shown after 64 ticks");
				Serve();
				Apply();
			}
		}
		// Every body goes on a bit.
		void Move() {
			Tick++;
			for (const Entity body : Bodies) {
				scene::Transform placed = *Other.Get<scene::Transform>(body);
				placed.Frame.Position.Y = 5.0f + static_cast<float>(Tick % 64) * 0.01f;
				Other.Set(body, placed);
			}
		}
		void Serve() {
			Clock.Tick(Home, 1.0f / 60.0f);
			Clock.Tick(Other, 1.0f / 60.0f);
			std::vector<world::TickExchangeRequest> asked;
			if (!world::CollectTickExchanges(Home, "Town", asked) || asked.size() != 1)
				Refuse("nothing was asked");
			Reply = world::ServeTickExchange(Other, asked.front());
			if (Reply.Status != world::TickExchangeStatus::Complete) Refuse("it was not answered");
		}
		void Apply() {
			if (!world::ApplyTickExchanges(Home, {&Reply, 1})) Refuse("the answer was not taken");
		}
	};

	Border &Town() {
		static Border *town = new Border();
		return *town;
	}
}

BENCH("ghosts - 1,000 bodies moved, answered and written", 20) {
	auto &town = shardghosts_bench::Town();
	for (int tick = 0; tick < 20; tick++) {
		town.Move();
		town.Serve();
		town.Apply();
	}
}
BENCH("ghosts - 1,000 bodies that stand still", 20) {
	auto &town = shardghosts_bench::Town();
	for (int tick = 0; tick < 20; tick++) {
		town.Serve();
		town.Apply();
	}
}
BENCH("ghosts - 1,000 bodies that go out of sight and are shown anew", 1) {
	auto &town = shardghosts_bench::Town();
	town.Carry(10'000.0f);
	town.Carry(-10'000.0f);
}
