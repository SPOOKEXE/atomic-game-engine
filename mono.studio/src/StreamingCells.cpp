#include "StreamingCells.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/game/Values.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/world/CellState.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <studio/Commands.hpp>

namespace studio {
	namespace {
		using engine::core::Name;
		using engine::ecs::Entity;
		using engine::ecs::NULL_ENTITY;
		using engine::ecs::Store;
		using engine::world::CellCoordinate;

		// `Each` walks with a cache it may build, which is the only thing a
		// const store would forbid. The rows are only read.
		Store &Readable(const Store &store) {
			return const_cast<Store &>(store);
		}

		// Subtrees and instances by home cell.
		struct CellHomes {
			std::map<CellCoordinate, std::pair<uint32_t, uint32_t>> Cells;
			uint32_t Members = 0;
		};

		CellHomes CellHomesOf(const Store &store) {
			CellHomes homes;
			Readable(store).Each<const engine::scene::CellMember>(
				[&](Entity root, const engine::scene::CellMember &member) {
					auto &[subtrees, instances] = homes.Cells[member.Home];
					uint32_t count = 1;
					store.EachDescendant(root, [&](Entity) { count++; });
					subtrees++;
					instances += count;
					homes.Members++;
				}
			);
			return homes;
		}

		std::vector<Entity> CellDeclarationsOf(const Store &store) {
			std::vector<Entity> rows;
			const Entity service = engine::scene::WorldStreamingServiceOf(store);
			if (service == NULL_ENTITY) return rows;
			store.EachChild(service, [&](Entity child) {
				if (store.Has<engine::scene::StreamingCellDeclaration>(child)) rows.push_back(child);
			});
			return rows;
		}
	}

	void
	ReadStreamingCells(const Store &store, std::vector<StreamingCellRow> &rows, StreamingCounters &counters) {
		rows.clear();
		counters = {};
		engine::scene::StreamingIndex index;
		engine::scene::BuildStreamingIndex(store, index);
		const CellHomes homes = CellHomesOf(store);
		const auto *activities = store.Resource<engine::scene::CellActivities>();
		std::vector<engine::scene::StreamedSubtree> subtrees;
		engine::scene::CollectStreamedSubtrees(store, subtrees);
		counters.Members = homes.Members;
		counters.Unplaced = static_cast<uint32_t>(std::count_if(
			subtrees.begin(), subtrees.end(), [&](const engine::scene::StreamedSubtree &subtree) {
				return !store.Has<engine::scene::CellMember>(subtree.Root);
			}
		));
		rows.reserve(index.Rows.size());
		for (size_t at = 0; at < index.Rows.size(); at++) {
			const Entity row = index.Rows[at];
			StreamingCellRow cell;
			cell.Row = row;
			cell.Name = index.Names[at];
			cell.Declaration = *store.Get<engine::scene::StreamingCellDeclaration>(row);
			cell.Bounds = index.Grid.BoundsOf(cell.Declaration.Coordinate);
			if (const auto home = homes.Cells.find(cell.Declaration.Coordinate); home != homes.Cells.end()) {
				cell.Members = home->second.first;
				cell.Instances = home->second.second;
			}
			if (const auto *residency = store.Get<engine::scene::CellResidency>(row)) {
				cell.Live = true;
				cell.Residency = *residency;
				using engine::world::CellState;
				switch (residency->Life.State) {
				case CellState::Requested:
					counters.Requested++;
					break;
				case CellState::Preparing:
				case CellState::Staged:
					counters.Preparing++;
					break;
				case CellState::Active:
					counters.Active++;
					break;
				case CellState::Cooling:
				case CellState::Evicting:
					counters.Cooling++;
					break;
				case CellState::Failed:
					counters.Failed++;
					break;
				case CellState::Absent:
					break;
				}
				counters.Pinned += residency->Pinned ? 1 : 0;
				counters.Bytes += residency->Bytes;
			}
			if (activities != nullptr)
				if (const auto *activity = activities->Find(cell.Declaration.Coordinate)) {
					cell.Ring = engine::scene::Describe(activity->Ring);
					counters.Running += activity->Ring == engine::scene::CellRing::Running ? 1 : 0;
					counters.Resting += activity->Ring == engine::scene::CellRing::Resting ? 1 : 0;
					counters.Stored += activity->Ring == engine::scene::CellRing::Stored ? 1 : 0;
				}
			counters.Declared++;
			counters.Baked += cell.Declaration.IsBaked() ? 1 : 0;
			counters.AlwaysLoaded +=
				cell.Declaration.Policy == engine::world::CellPolicy::AlwaysLoaded ? 1 : 0;
			rows.push_back(std::move(cell));
		}
	}

	std::vector<std::string> ValidateStreaming(const Store &store) {
		std::vector<std::string> issues;
		const Entity service = engine::scene::WorldStreamingServiceOf(store);
		if (service == NULL_ENTITY) return issues;
		const auto *authored = store.Get<engine::scene::StreamingSettings>(service);
		const engine::scene::StreamingSettings settings = engine::scene::StreamingSettingsOf(store);
		if (authored != nullptr) {
			// What the world says, against what it will be clamped to.
			if (authored->LeaveRange < authored->StreamingRange)
				issues.push_back("LeaveRange is shorter than StreamingRange, so cells leave as they arrive");
			if (authored->SimulationRange > authored->LeaveRange)
				issues.push_back("SimulationRange is past LeaveRange, so a cell would run after it left");
			if (authored->NearRange > authored->StreamingRange)
				issues.push_back("NearRange is past StreamingRange");
			if (!engine::world::CellGrid{authored->CellSize}.IsValid())
				issues.push_back("CellSize is outside the grid's limits");
		}
		engine::scene::StreamingIndex index;
		engine::scene::BuildStreamingIndex(store, index);
		if (index.Refused != 0)
			issues.push_back(
				std::to_string(index.Refused) +
				" cell(s) repeat a coordinate or are past the limit, and are ignored"
			);
		const CellHomes homes = CellHomesOf(store);
		std::set<CellCoordinate> declared;
		for (const engine::world::DeclaredCell &cell : index.Cells)
			declared.insert(cell.Coordinate);
		size_t homeless = 0;
		for (const auto &[coordinate, counts] : homes.Cells)
			homeless += declared.contains(coordinate) ? 0 : counts.first;
		if (homeless != 0)
			issues.push_back(
				std::to_string(homeless) +
				" subtree(s) are in cells nobody declared. Declare cells to stream them"
			);
		if (!settings.Enabled) return issues;
		size_t unbaked = 0;
		for (const Entity row : index.Rows) {
			const auto *cell = store.Get<engine::scene::StreamingCellDeclaration>(row);
			unbaked += cell->Policy != engine::world::CellPolicy::AlwaysLoaded && !cell->IsBaked() ? 1 : 0;
			if (cell->Placeholder != NULL_ENTITY && !store.Alive(cell->Placeholder))
				issues.push_back(std::string(store.InstanceNameOf(row).Text()) + ": its placeholder is gone");
		}
		if (unbaked != 0)
			issues.push_back(
				std::to_string(unbaked) + " streamed cell(s) have no bundle yet. Publishing bakes them"
			);
		return issues;
	}

	DeclaredCells DeclareStreamingCells(Store &store, engine::world::WorldId world, CommandLog &commands) {
		DeclaredCells result;
		if (engine::scene::WorldStreamingServiceOf(store) == NULL_ENTITY) return result;
		// The empty cells nobody set anything on go first, each photographed
		// before it goes, so `DeclareCells` has nothing left to remove unseen.
		(void)engine::scene::AssignCells(store);
		std::set<CellCoordinate> occupied;
		Readable(store).Each<const engine::scene::CellMember>(
			[&](Entity, const engine::scene::CellMember &member) { occupied.insert(member.Home); }
		);
		const std::vector<Entity> before = CellDeclarationsOf(store);
		std::set<uint64_t> kept;
		for (const Entity row : before) {
			const auto &cell = *store.Get<engine::scene::StreamingCellDeclaration>(row);
			if (occupied.contains(cell.Coordinate) || !engine::scene::IsUntouchedCell(cell)) {
				kept.insert(row.Id);
				continue;
			}
			commands.RecordDestroy(store, world, row, "Remove an empty streaming cell");
			if (store.DestroyAuthored(row)) result.Removed++;
		}
		(void)engine::scene::DeclareCells(store);
		for (const Entity row : CellDeclarationsOf(store)) {
			if (kept.contains(row.Id)) continue;
			commands.RecordCreate(store, world, row, "Declare a streaming cell");
			result.Declared++;
		}
		return result;
	}

	size_t MoveToAlwaysLoaded(
		Store &store, engine::world::WorldId world, std::span<const Entity> instances, CommandLog &commands
	) {
		size_t changed = 0;
		engine::game::PropertyValue after;
		after.Type = engine::ecs::PropertyType::Enum;
		after.Name = Name("AlwaysLoaded");
		for (const Entity instance : instances) {
			if (!store.Alive(instance)) continue;
			const engine::ecs::PropertyDescriptor *mode = nullptr;
			for (const auto &property : store.PropertiesOf(instance))
				if (property.Name == Name("StreamingMode")) mode = &property;
			engine::game::PropertyValue before;
			if (mode == nullptr || !engine::game::ReadProperty(store, instance, *mode, before) ||
				engine::game::ValuesEqual(before, after) ||
				!engine::game::WriteAuthoredProperty(store, instance, *mode, after))
				continue;
			commands.RecordProperty(
				world, instance, Name("StreamingMode"), before, after, "Move to always loaded"
			);
			changed++;
		}
		if (changed != 0) (void)engine::scene::AssignCells(store);
		return changed;
	}

	std::vector<Entity> CellMembersOf(const Store &store, const CellCoordinate &cell) {
		std::vector<Entity> roots;
		Readable(store).Each<const engine::scene::CellMember>([&](Entity root,
																  const engine::scene::CellMember &member) {
			if (member.Home == cell) roots.push_back(root);
		});
		std::sort(roots.begin(), roots.end(), [](Entity a, Entity b) { return a.Id < b.Id; });
		return roots;
	}

	StreamingBudget SimulateStreamingBudget(const Store &store, std::span<const engine::core::Vector3> path) {
		StreamingBudget budget;
		const engine::scene::StreamingSettings settings = engine::scene::StreamingSettingsOf(store);
		engine::scene::StreamingIndex index;
		engine::scene::BuildStreamingIndex(store, index);
		const CellHomes homes = CellHomesOf(store);
		std::vector<uint32_t> instances(index.Cells.size(), 0);
		for (size_t at = 0; at < index.Cells.size(); at++)
			if (const auto home = homes.Cells.find(index.Cells[at].Coordinate); home != homes.Cells.end())
				instances[at] = home->second.second;
		const float range = settings.StreamingRange * settings.StreamingRange;
		std::vector<uint8_t> touched(index.Cells.size(), 0);
		std::vector<uint8_t> wanted(index.Cells.size(), 0);
		std::vector<uint8_t> previous;
		for (const engine::core::Vector3 &point : path) {
			if (!std::isfinite(point.X) || !std::isfinite(point.Y) || !std::isfinite(point.Z)) continue;
			budget.Points++;
			uint32_t cells = 0;
			uint32_t held = 0;
			uint32_t arrivals = 0;
			for (size_t at = 0; at < index.Cells.size(); at++) {
				const bool always = index.Cells[at].Policy == engine::world::CellPolicy::AlwaysLoaded;
				wanted[at] = always || engine::world::DistanceSquaredTo(
										   index.Grid.BoundsOf(index.Cells[at].Coordinate), point
									   ) <= range;
				if (wanted[at] == 0) continue;
				cells++;
				held += instances[at];
				touched[at] = 1;
				arrivals += !previous.empty() && previous[at] == 0 ? 1 : 0;
			}
			budget.PeakCells = std::max(budget.PeakCells, cells);
			budget.PeakInstances = std::max(budget.PeakInstances, held);
			budget.PeakArrivals = std::max(budget.PeakArrivals, arrivals);
			budget.OverCells += cells > static_cast<uint32_t>(settings.MaximumActiveCells) ? 1 : 0;
			previous = wanted;
		}
		budget.Touched = static_cast<uint32_t>(std::count(touched.begin(), touched.end(), uint8_t{1}));
		return budget;
	}
}
