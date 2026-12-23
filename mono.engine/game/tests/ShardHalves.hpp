#pragma once

// A town in one process: whole, or as the two, three or four parts as many hosts would run,
// ticked one after the other in each phase by one driver.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/game/WorldShard.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/scene/streaming/ShardCrossing.hpp>
#include <engine/scene/streaming/ShardGhosts.hpp>
#include <engine/scene/streaming/StreamingRegions.hpp>
#include <engine/scene/streaming/WorldShard.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/world/Driver.hpp>
#include <engine/world/ShardTransfer.hpp>
#include <engine/world/TickExchange.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace shard_halves {
	using engine::core::CFrame;
	using engine::core::Name;
	using engine::core::Vector3;
	using engine::ecs::Classes;
	using engine::ecs::Entity;
	using engine::ecs::NULL_ENTITY;
	using engine::ecs::Store;
	using namespace engine;
	using namespace engine::world;

	// Metres past the border that are shown.
	inline constexpr float MARGIN = 40.0f;

	template <class T> void Set(Store &store, Entity row, std::string_view property, const T &value) {
		REQUIRE(store.SetProperty(row, Name(property), &value, sizeof(T)));
	}

	inline Entity Make(Store &store, std::string_view kind, std::string_view name) {
		const Entity made = store.CreateInstance(Classes::Find(Name(kind)), name);
		REQUIRE(store.SetParent(made, scene::WorkspaceOf(store)));
		return made;
	}

	inline Entity Block(Store &store, std::string_view name, Vector3 at, Vector3 size, bool anchored) {
		const Entity part = Make(store, "Part", name);
		Set(store, part, "Size", size);
		Set(store, part, "Position", at);
		Set(store, part, "Anchored", anchored);
		return part;
	}

	struct Halves {
		Driver Machine{[] {
			DriverSettings settings;
			settings.CoordinateHostTicks = true;
			return settings;
		}()};
		std::vector<WorldId> Ids;
		double Now = 1.0;

		// @param halves One for a town that is not split. The third of three is past sixty
		//               metres, and four are cut every forty metres.
		explicit Halves(const std::function<void(Store &)> &fill, uint32_t halves = 2) {
			const CellTable table = *CellTable::Create(
				Name("Town"),
				*ParseCellSplit(
					halves == 4	  ? "x:0,2,4"
					: halves == 3 ? "x:0,3"
								  : "x:0"
				)
			);
			game::RegisterGameClasses();
			physics::RegisterPhysicsComponents();
			uint32_t shard = 0;
			for (const char *name : {"Town", "Town~1", "Town~2", "Town~3"}) {
				if (shard == halves) break;
				WorldSettings settings;
				settings.Name = Name(name);
				settings.TickRate = 60.0;
				Ids.push_back(Machine.Worlds().Create(settings));
				REQUIRE(Ids.back().IsValid());
				(void)Machine.Worlds().Enter(Ids.back(), [&](Store &store, ecs::Scheduler &systems) {
					(void)scene::InstallServices(store);
					const Entity service = scene::WorldStreamingServiceOf(store);
					Set(store, service, "CellSize", Vector3{20.0f, 20.0f, 20.0f});
					Set(store, service, "StreamingRange", MARGIN);
					Set(store, service, "LeaveRange", MARGIN);
					Set(store, service, "Enabled", true);
					physics::PreparePhysicsWorld(store);
					scene::PrepareGravity(store);
					fill(store);
					(void)scene::AssignCells(store);
					scene::RegisterCellSimulationSystem(systems, {});
					scene::RegisterGravitySystem(systems);
					physics::RegisterPhysicsSystems(systems);
					if (halves != 1) (void)Open(store, table, shard, shard + 1);
				});
				shard++;
			}
			if (halves == 1) return;
			REQUIRE(Machine.Distribute(
				table, [this](WorldId world, const CellTable &newer, uint32_t at, uint32_t block) {
					std::optional<uint64_t> authored;
					(void)Machine.Worlds().Enter(world, [&](Store &store) {
						authored = Open(store, newer, at, block);
					});
					return authored;
				}
			));
			Machine.SetShardTransfers(scene::ShardTransfers());
		}

		// Called again with a newer table when a cell has moved.
		static std::optional<uint64_t>
		Open(Store &store, const CellTable &table, uint32_t shard, uint32_t block) {
			std::string error;
			const auto opened = game::OpenWorldShard(store, table, shard, block, error);
			INFO(error);
			REQUIRE(opened.has_value());
			return opened;
		}

		void Tick(int ticks = 1) {
			for (int tick = 0; tick < ticks; tick++) {
				Now += 1.0 / 60.0;
				Machine.Tick(1.0f / 60.0f, Now);
				REQUIRE_FALSE(Machine.Statistics().TickExchangeFailed);
			}
		}
		template <class Body> auto In(size_t shard, const Body &body) {
			decltype(body(std::declval<Store &>())) out{};
			(void)Machine.Worlds().Enter(Ids[shard], [&](Store &store) { out = body(store); });
			return out;
		}
		Entity Find(size_t shard, std::string_view name) {
			return In(shard, [&](Store &store) {
				return store.FindFirstChild(scene::WorkspaceOf(store), name);
			});
		}
		// Where a shard has it, and whether that is the real one.
		struct Place {
			bool Here = false;
			bool Ghost = false;
			Vector3 At;
		};
		Place Of(size_t shard, std::string_view name) {
			return In(shard, [&](Store &store) {
				Place out;
				const Entity row = store.FindFirstChild(scene::WorkspaceOf(store), name);
				if (row == NULL_ENTITY) return out;
				out.Here = true;
				out.Ghost = scene::IsGhost(store, row);
				out.At = store.Get<scene::Transform>(row)->Frame.Position;
				return out;
			});
		}
	};
}
