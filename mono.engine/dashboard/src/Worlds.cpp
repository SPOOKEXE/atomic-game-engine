#include <engine/core/Profiling.hpp>
#include <engine/dashboard/Dashboard.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/world/Universe.hpp>

namespace engine::dashboard {
	namespace {
		std::string_view StateName(world::WorldState state) {
			switch (state) {
			case world::WorldState::Active:
				return "active";
			case world::WorldState::Idle:
				return "idle";
			case world::WorldState::Suspended:
				return "suspended";
			case world::WorldState::Faulted:
				return "faulted";
			case world::WorldState::Remote:
				return "remote";
			}
			return "?";
		}

		double TargetRate(const world::WorldSettings &settings, world::WorldState state) {
			switch (state) {
			case world::WorldState::Active:
			case world::WorldState::Remote:
				return settings.TickRate;
			case world::WorldState::Idle:
				return settings.IdleTickRate;
			case world::WorldState::Suspended:
			case world::WorldState::Faulted:
				break;
			}
			return 0.0;
		}
	}

	std::vector<WorldRow> ReadWorlds(world::Universe &worlds, bool details) {
		ENGINE_PROFILE("dashboard.worlds");
		std::vector<WorldRow> rows;
		worlds.EachWorld([&](world::WorldId id) {
			WorldRow row;
			const world::WorldState state = worlds.StateOf(id);
			const world::WorldStatistics statistics = worlds.StatisticsOf(id);
			row.Name = std::string(worlds.NameOf(id).Text());
			row.State = StateName(state);
			row.TargetRate = TargetRate(worlds.SettingsOf(id), state);
			row.Ticks = statistics.Ticks;
			row.DroppedTicks = statistics.DroppedTicks;
			row.Faults = statistics.Faults;
			row.LastTickMilliseconds = statistics.LastTickMilliseconds;
			row.SlowestTickMilliseconds = statistics.SlowestTickMilliseconds;
			if (worlds.IsRemote(id)) {
				// Its storage is in another process, which has a page of its own.
				row.Host = std::string(worlds.HostOf(id).Text());
				rows.push_back(std::move(row));
				return;
			}
			(void)worlds.Enter(id, [&](ecs::Store &store, ecs::Scheduler &scheduler) {
				row.Entities = store.EntityCount();
				row.Tables = store.TableCount();
				row.Bytes = store.ResidentStorageBytes();
				if (!details) return;
				for (const auto &usage : store.ComponentUsages())
					row.Components.push_back(
						{std::string(ecs::Components::Describe(usage.Component).Name.Text()),
						 usage.Rows,
						 usage.ResidentBytes}
					);
				for (const auto &timing : scheduler.Timings())
					row.Systems.push_back({std::string(timing.Name), timing.Milliseconds});
			});
			rows.push_back(std::move(row));
		});
		return rows;
	}
}
