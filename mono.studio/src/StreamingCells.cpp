#include "StreamingCells.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/game/CellBake.hpp>
#include <engine/game/CellProxies.hpp>
#include <engine/game/Values.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Teams.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/portals/Wormhole.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/scene/streaming/StreamingLeases.hpp>
#include <engine/scene/streaming/WorldOrigin.hpp>
#include <engine/world/CellState.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <set>
#include <studio/Commands.hpp>

namespace studio {
	namespace {
		using engine::core::Name;
		using engine::core::Vector3;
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

		// Writes one property as an author would, and records it.
		//
		// @return False when it holds that already or will not take it.
		bool WriteRecorded(
			Store &store,
			engine::world::WorldId world,
			Entity instance,
			std::string_view name,
			const engine::game::PropertyValue &after,
			const char *description,
			CommandLog &commands
		) {
			const Name key(name);
			const engine::ecs::PropertyDescriptor *property = nullptr;
			for (const auto &candidate : store.PropertiesOf(instance))
				if (candidate.Name == key) property = &candidate;
			engine::game::PropertyValue before;
			if (property == nullptr || !engine::game::ReadProperty(store, instance, *property, before) ||
				engine::game::ValuesEqual(before, after) ||
				!engine::game::WriteAuthoredProperty(store, instance, *property, after))
				return false;
			commands.RecordProperty(world, instance, key, before, after, description);
			return true;
		}

		engine::game::PropertyValue ReferenceValue(Entity target) {
			engine::game::PropertyValue value;
			value.Type = engine::ecs::PropertyType::Reference;
			value.Reference = target;
			return value;
		}

		// What a player standing at `at` asks for.
		engine::world::InterestSource
		PlayerAt(const engine::scene::StreamingSettings &settings, const Vector3 &at) {
			engine::world::InterestSource body;
			body.Name = Name("preview");
			body.Kind = engine::world::InterestKind::Character;
			body.Class = engine::world::CellPriority::Gameplay;
			body.Position = at;
			body.NearRange = settings.NearRange;
			body.EnterRange = settings.StreamingRange;
			body.LeaveRange = settings.LeaveRange;
			return body;
		}

		// What an author may set on a cell, which a split and a merge keep.
		struct CellChoices {
			engine::world::CellPolicy Policy = engine::world::CellPolicy::Streamed;
			engine::world::CellSimulation Simulation = engine::world::CellSimulation::Automatic;
			float PriorityBias = 0.0f;
			Entity Placeholder;
			Entity FarPlaceholder;

			static CellChoices Of(const engine::scene::StreamingCellDeclaration &cell) {
				return {
					cell.Policy, cell.Simulation, cell.PriorityBias, cell.Placeholder, cell.FarPlaceholder
				};
			}
			bool operator==(const CellChoices &) const = default;
		};

		std::set<CellCoordinate> OccupiedCellsOf(const Store &store) {
			std::set<CellCoordinate> occupied;
			// A group is a cell before anything is in it.
			const engine::world::CellSpace space = engine::scene::StreamingSpaceOf(store);
			for (const engine::world::CellGroup &group : space.Groups())
				occupied.insert(engine::world::GroupCell(group.Number));
			Readable(store).Each<const engine::scene::CellMember>(
				[&](Entity, const engine::scene::CellMember &member) { occupied.insert(member.Home); }
			);
			return occupied;
		}

		// Names the regions that do nothing, and why.
		void CheckRegions(
			const Store &store,
			const engine::scene::StreamingRegions &regions,
			const engine::scene::StreamingSettings &settings,
			std::vector<std::string> &issues
		) {
			std::vector<std::pair<uint64_t, std::string>> found;
			size_t enabled = 0;
			Readable(store).Each<const engine::scene::StreamingRegion>(
				[&](Entity instance, const engine::scene::StreamingRegion &region) {
					if (!region.Enabled || store.Has<engine::scene::OutsideWorld>(instance)) return;
					const std::string name(store.InstanceNameOf(instance).Text());
					enabled++;
					const auto *counted = regions.Find(region.Number);
					if (counted != nullptr && counted->Instance == instance) return;
					const Entity root = engine::scene::StreamedRootOf(store, instance);
					if (!settings.Enabled)
						found.emplace_back(
							instance.Id, name + ": a region does nothing while streaming is off"
						);
					else if (root != NULL_ENTITY)
						found.emplace_back(
							instance.Id,
							name + ": it is in '" + std::string(store.InstanceNameOf(root).Text()) +
								"', which streams itself, so it does nothing. Put it in a folder"
						);
				}
			);
			std::sort(found.begin(), found.end());
			for (auto &[id, issue] : found)
				issues.push_back(std::move(issue));
			if (enabled > engine::world::cell_limits::REGIONS)
				issues.push_back(
					"there are " + std::to_string(enabled) + " regions, and only the first " +
					std::to_string(engine::world::cell_limits::REGIONS) + " count"
				);
		}

		// Names the mouths that open nothing, and those to a world there is not.
		// Spawns too far apart for one origin, and content it never gets near.
		void CheckOrigin(
			const Store &store,
			const engine::scene::StreamingSettings &settings,
			const engine::scene::StreamingIndex &index,
			std::vector<std::string> &issues
		) {
			std::vector<engine::world::WorldPoint> spawns;
			Readable(store).Each<const engine::scene::SpawnLocation, const engine::scene::Transform>(
				[&](Entity pad,
					const engine::scene::SpawnLocation &,
					const engine::scene::Transform &placement) {
					if (!store.Has<engine::scene::OutsideWorld>(pad))
						spawns.push_back(engine::world::WorldPointOf(store, placement.Frame.Position));
				}
			);
			if (std::string apart = engine::scene::OriginAdviceFor(spawns, "spawns"); !apart.empty())
				issues.push_back(std::move(apart));
			if (settings.OriginDistance > 0.0f) {
				if (const std::string_view feature = engine::world::OriginHeldBy(Readable(store));
					!feature.empty())
					issues.push_back(
						"OriginDistance does nothing while " + std::string(feature) +
						" keeps the origin where it is"
					);
				return;
			}
			double farthest = 0.0;
			const Vector3 size = settings.CellSize;
			for (const engine::world::DeclaredCell &cell : index.Cells)
				farthest = std::max(
					{farthest,
					 std::abs((cell.Coordinate.X + 0.5) * size.X),
					 std::abs((cell.Coordinate.Y + 0.5) * size.Y),
					 std::abs((cell.Coordinate.Z + 0.5) * size.Z)}
				);
			if (farthest > 2.0 * double{engine::world::EXACT_REACH})
				issues.push_back(
					"cells reach " + std::to_string(std::llround(farthest / 1'000.0)) +
					" km from the world's origin, where positions are coarse. Set OriginDistance"
				);
		}

		void CheckMouths(
			const Store &store, const std::function<bool(Name)> &worldExists, std::vector<std::string> &issues
		) {
			std::array<engine::scene::WormholeState, engine::scene::MAX_SCENE_WORMHOLES> pairs;
			const size_t count = engine::scene::ResolveWormholes(store, pairs);
			std::set<uint64_t> open;
			for (size_t at = 0; at < count; at++) {
				open.insert(pairs[at].EntityA);
				open.insert(pairs[at].EntityB);
			}
			std::vector<std::pair<uint64_t, std::string>> found;
			Readable(store).Each<const engine::scene::Wormhole>([&](Entity mouth,
																	const engine::scene::Wormhole &wormhole) {
				if (!wormhole.Enabled || store.Has<engine::scene::OutsideWorld>(mouth)) return;
				const std::string name(store.InstanceNameOf(mouth).Text());
				if (const Name far = wormhole.DestinationWorld;
					far.IsValid() && worldExists && !worldExists(far))
					found.emplace_back(
						mouth.Id,
						name + ": it leads to world '" + std::string(far.Text()) + "', which is not here"
					);
				else if (!open.contains(mouth.Id))
					found.emplace_back(
						mouth.Id,
						count == pairs.size() ? name + ": past the most wormholes a world draws"
											  : name + ": this wormhole leads nowhere"
					);
			});
			std::sort(found.begin(), found.end());
			for (auto &[id, issue] : found)
				issues.push_back(std::move(issue));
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
		const engine::world::CellSpace space = engine::scene::StreamingSpaceOf(store);
		std::vector<engine::scene::StreamedSubtree> subtrees;
		engine::scene::CollectStreamedSubtrees(store, subtrees);
		counters.Members = homes.Members;
		counters.Unplaced = static_cast<uint32_t>(std::count_if(
			subtrees.begin(), subtrees.end(), [&](const engine::scene::StreamedSubtree &subtree) {
				return !store.Has<engine::scene::CellMember>(subtree.Root);
			}
		));
		const Entity proxies = engine::game::CellProxyFolder(store);
		rows.reserve(index.Rows.size());
		for (size_t at = 0; at < index.Rows.size(); at++) {
			const Entity row = index.Rows[at];
			StreamingCellRow cell;
			cell.Row = row;
			cell.Name = index.Names[at];
			cell.Declaration = *store.Get<engine::scene::StreamingCellDeclaration>(row);
			cell.Bounds = space.BoundsOf(cell.Declaration.Coordinate).value_or(engine::core::AABB{});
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
			const auto stands = [&](Entity part) { return part != NULL_ENTITY && store.Alive(part); };
			const Entity near = cell.Declaration.Placeholder;
			if (!stands(near))
				cell.Proxy = "-";
			else
				cell.Proxy = proxies != NULL_ENTITY && store.ParentOf(near) == proxies ? "cell" : "by hand";
			if (stands(cell.Declaration.FarPlaceholder))
				cell.Proxy = stands(near) ? cell.Proxy + ", block" : "block";
			counters.Declared++;
			counters.Baked += cell.Declaration.IsBaked() ? 1 : 0;
			counters.AlwaysLoaded +=
				cell.Declaration.Policy == engine::world::CellPolicy::AlwaysLoaded ? 1 : 0;
			rows.push_back(std::move(cell));
		}
	}

	std::vector<StreamingRegionRow> ReadStreamingRegions(const Store &store) {
		std::vector<StreamingRegionRow> rows;
		const engine::scene::StreamingRegions regions = engine::scene::StreamingRegionsOf(store);
		const auto *activities = store.Resource<engine::scene::CellActivities>();
		const auto *visits = store.Resource<engine::scene::RegionVisits>();
		for (const engine::scene::StreamingRegions::Row &region : regions.Rows) {
			StreamingRegionRow row;
			row.Instance = region.Instance;
			row.Name = std::string(store.InstanceNameOf(region.Instance).Text());
			row.Settings = region.Settings;
			row.Volume = region.Volume;
			row.Asked =
				activities != nullptr && std::ranges::binary_search(activities->Held, region.Settings.Number);
			if (visits != nullptr)
				for (const engine::scene::RegionVisits::Visit &visit : visits->Inside)
					row.Players += visit.Region == region.Settings.Number ? 1 : 0;
			rows.push_back(std::move(row));
		}
		return rows;
	}

	std::vector<std::string> ValidateStreaming(
		Store &store,
		const std::function<bool(Name)> &worldExists,
		const std::function<bool(std::string_view)> &contentExists
	) {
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
		CheckRegions(store, engine::scene::StreamingRegionsOf(store), settings, issues);
		CheckMouths(store, worldExists, issues);
		CheckOrigin(store, settings, index, issues);
		if (!settings.Enabled) return issues;
		size_t unbaked = 0;
		for (const Entity row : index.Rows) {
			const auto *cell = store.Get<engine::scene::StreamingCellDeclaration>(row);
			unbaked += cell->Policy != engine::world::CellPolicy::AlwaysLoaded && !cell->IsBaked() ? 1 : 0;
			if (cell->Placeholder != NULL_ENTITY && !store.Alive(cell->Placeholder))
				issues.push_back(std::string(store.InstanceNameOf(row).Text()) + ": its placeholder is gone");
		}
		if (engine::game::CellProxyFolder(store) != NULL_ENTITY)
			if (const size_t stale = engine::game::StaleCellProxies(store).size(); stale != 0)
				issues.push_back(
					std::to_string(stale) +
					" cell(s) do not look like their proxy any more. Bake the proxies again"
				);
		if (const size_t missing = engine::game::MissingProxyContent(store, contentExists).size();
			missing != 0)
			issues.push_back(
				std::to_string(missing) +
				" file(s) of the proxies are not in the content store. Bake the proxies again"
			);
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
		const std::set<CellCoordinate> occupied = OccupiedCellsOf(store);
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

	ResizedCells
	ResizeStreamingCells(Store &store, engine::world::WorldId world, bool split, CommandLog &commands) {
		namespace limits = engine::world::cell_limits;
		const char *const description = split ? "Split streaming cells" : "Merge streaming cells";
		ResizedCells result;
		const Entity service = engine::scene::WorldStreamingServiceOf(store);
		if (service == NULL_ENTITY) {
			result.Refused = "this world has no WorldStreamingService";
			return result;
		}
		engine::game::PropertyValue size;
		size.Type = engine::ecs::PropertyType::Vector3;
		size.Vector3 = engine::scene::StreamingSettingsOf(store).CellSize * (split ? 0.5f : 2.0f);
		const float shortest = std::min({size.Vector3.X, size.Vector3.Y, size.Vector3.Z});
		const float longest = std::max({size.Vector3.X, size.Vector3.Y, size.Vector3.Z});
		if (shortest < limits::MINIMUM_EDGE || longest > limits::MAXIMUM_EDGE) {
			result.Refused = split ? "a cell edge cannot be shorter than 4 m"
								   : "a cell edge cannot be longer than 16384 m";
			return result;
		}

		// What each new cell is set to. A declared cell with nothing set
		// still stands against a sibling that was set.
		const Entity proxies = engine::game::CellProxyFolder(store);
		const auto ofBake = [&](Entity placeholder) {
			return proxies != NULL_ENTITY && placeholder != NULL_ENTITY && store.Alive(placeholder) &&
				   store.ParentOf(placeholder) == proxies;
		};
		const std::vector<Entity> before = CellDeclarationsOf(store);
		std::map<CellCoordinate, CellChoices> choices;
		for (const Entity row : before) {
			const auto &cell = *store.Get<engine::scene::StreamingCellDeclaration>(row);
			result.WasBaked |= cell.IsBaked();
			const CellCoordinate at = cell.Coordinate;
			CellChoices chosen = CellChoices::Of(cell);
			for (Entity *const standIn : {&chosen.Placeholder, &chosen.FarPlaceholder})
				if (ofBake(*standIn)) {
					*standIn = NULL_ENTITY;
					result.HadProxies = true;
				}
			// A group is not cut from the grid.
			if (engine::world::IsGroup(at)) {
				choices.emplace(at, chosen);
				continue;
			}
			if (split) {
				if (chosen == CellChoices{}) continue;
				for (int corner = 0; corner < 8; corner++)
					choices.emplace(
						CellCoordinate{
							at.X * 2 + (corner & 1), at.Y * 2 + (corner >> 1 & 1), at.Z * 2 + (corner >> 2)
						},
						chosen
					);
			} else if (const auto [whole, fresh] =
						   choices.try_emplace({at.X >> 1, at.Y >> 1, at.Z >> 1}, chosen);
					   !fresh && whole->second != chosen) {
				result.Refused = std::string(store.InstanceNameOf(row).Text()) +
								 " is set differently from a cell it would join. Set them alike first";
				return result;
			}
		}
		std::erase_if(choices, [](const auto &entry) { return entry.second == CellChoices{}; });

		// Where everything lands is known only on the new grid, so it is written
		// and taken back when that is too many cells.
		const Vector3 old = engine::scene::StreamingSettingsOf(store).CellSize;
		const auto write = [&](const Vector3 &edge) {
			engine::scene::StreamingSettings settings = *store.Get<engine::scene::StreamingSettings>(service);
			settings.CellSize = edge;
			store.Set(service, settings);
			return engine::scene::AssignCells(store);
		};
		const engine::scene::CellAssignment was = engine::scene::AssignCells(store);
		const engine::scene::CellAssignment now = write(size.Vector3);
		std::set<CellCoordinate> cells = OccupiedCellsOf(store);
		for (const auto &[coordinate, chosen] : choices)
			cells.insert(coordinate);
		const bool placed = std::all_of(cells.begin(), cells.end(), [](const CellCoordinate &cell) {
			return engine::world::IsValid(cell);
		});
		(void)write(old);
		if (cells.size() > limits::CELLS_PER_WORLD || !placed || now.Unplaced > was.Unplaced) {
			result.Refused = cells.size() > limits::CELLS_PER_WORLD
								 ? "that is " + std::to_string(cells.size()) +
									   " cells, and a world has at most " +
									   std::to_string(limits::CELLS_PER_WORLD)
								 : "something would be past the last cell, or in too many of them";
			return result;
		}

		for (const Entity row : before) {
			// A reference out of a row is not in what is kept of it, so it is an
			// edit of its own, before the row goes and after it comes.
			for (const std::string_view reference : {"Placeholder", "FarPlaceholder"})
				(void)PointRecorded(store, world, row, reference, NULL_ENTITY, description, commands);
			commands.RecordDestroy(store, world, row, description);
			(void)store.DestroyAuthored(row);
		}
		if (proxies != NULL_ENTITY) {
			commands.RecordDestroy(store, world, proxies, description);
			(void)store.DestroyAuthored(proxies);
		}
		(void)WriteRecorded(store, world, service, "CellSize", size, description, commands);
		(void)engine::scene::DeclareCells(store);
		for (const Entity row : CellDeclarationsOf(store))
			cells.erase(store.Get<engine::scene::StreamingCellDeclaration>(row)->Coordinate);
		for (const CellCoordinate &empty : cells)
			(void)engine::scene::DeclareCell(store, empty);
		const std::vector<Entity> after = CellDeclarationsOf(store);
		for (const Entity row : after) {
			engine::scene::StreamingCellDeclaration cell =
				*store.Get<engine::scene::StreamingCellDeclaration>(row);
			const auto chosen = choices.find(cell.Coordinate);
			if (chosen != choices.end()) {
				cell.Policy = chosen->second.Policy;
				cell.Simulation = chosen->second.Simulation;
				cell.PriorityBias = chosen->second.PriorityBias;
				store.Set(row, cell);
			}
			commands.RecordCreate(store, world, row, description);
			if (chosen == choices.end()) continue;
			for (const auto &[reference, standIn] :
				 {std::pair{"Placeholder", chosen->second.Placeholder},
				  std::pair{"FarPlaceholder", chosen->second.FarPlaceholder}})
				if (standIn != NULL_ENTITY)
					(void)PointRecorded(store, world, row, reference, standIn, description, commands);
		}
		result.Before = before.size();
		result.After = after.size();
		return result;
	}

	bool PointRecorded(
		Store &store,
		engine::world::WorldId world,
		Entity instance,
		std::string_view property,
		Entity target,
		const char *description,
		CommandLog &commands
	) {
		return WriteRecorded(store, world, instance, property, ReferenceValue(target), description, commands);
	}

	void ShowStandIns(Store &store, StandInPreview preview) {
		engine::scene::StreamingIndex index;
		engine::scene::BuildStreamingIndex(store, index);
		std::set<CellCoordinate> hidden;
		for (const Entity row : index.Rows) {
			const auto cell = *store.Get<engine::scene::StreamingCellDeclaration>(row);
			const auto stands = [&](Entity part) { return part != NULL_ENTITY && store.Alive(part); };
			const bool far = preview == StandInPreview::Far && stands(cell.FarPlaceholder);
			const bool near = preview != StandInPreview::Cells && !far && stands(cell.Placeholder);
			if (far || near) hidden.insert(cell.Coordinate);
			const auto reveal = [&](Entity root, bool shown) {
				if (!stands(root)) return;
				const auto one = [&](Entity part) {
					const auto *visual = store.Get<engine::scene::Visual>(part);
					if (visual != nullptr && !visual->Visible)
						(void)engine::scene::SetLocalReveal(store, part, shown ? 1.0f : 0.0f);
				};
				one(root);
				std::vector<Entity> below;
				store.EachDescendant(root, [&](Entity part) { below.push_back(part); });
				for (const Entity part : below)
					one(part);
			};
			reveal(cell.Placeholder, near);
			// Every cell of a block says the same of it, unless one has no other.
			reveal(cell.FarPlaceholder, far);
		}
		std::vector<std::pair<Entity, bool>> members;
		store.Each<const engine::scene::CellMember>([&](Entity root,
														const engine::scene::CellMember &member) {
			members.emplace_back(root, hidden.contains(member.Home));
		});
		for (const auto &[root, gone] : members) {
			const float transparency = gone ? 1.0f : 0.0f;
			const auto one = [&](Entity part) {
				if (engine::scene::LocalTransparencyOf(store, part) != transparency)
					(void)engine::scene::SetLocalTransparency(store, part, transparency);
			};
			one(root);
			std::vector<Entity> below;
			store.EachDescendant(root, [&](Entity part) { below.push_back(part); });
			for (const Entity part : below)
				one(part);
		}
	}

	const char *Describe(CellBakeState state) {
		switch (state) {
		case CellBakeState::Same:
			return "same";
		case CellBakeState::Edited:
			return "edited";
		case CellBakeState::New:
			return "new";
		case CellBakeState::Emptied:
			return "emptied";
		case CellBakeState::Refused:
			return "refused";
		}
		return "unknown";
	}

	std::map<CellCoordinate, CellBakeNote>
	CompareBake(const Store &store, const engine::game::CellBakeReport &report) {
		std::map<CellCoordinate, CellBakeNote> notes;
		for (const Entity row : CellDeclarationsOf(store)) {
			const auto &cell = *store.Get<engine::scene::StreamingCellDeclaration>(row);
			if (cell.IsBaked()) notes[cell.Coordinate] = {CellBakeState::Emptied, {}};
		}
		for (const engine::game::BakedCell &cell : report.Cells) {
			const auto *declared = store.Alive(cell.Row)
									   ? store.Get<engine::scene::StreamingCellDeclaration>(cell.Row)
									   : nullptr;
			if (declared == nullptr) continue;
			notes[declared->Coordinate].State = cell.Before == engine::assets::ContentHash{}
													? CellBakeState::New
												: cell.Before == cell.Root ? CellBakeState::Same
																		   : CellBakeState::Edited;
		}
		for (const engine::game::RefusedCell &cell : report.Refused)
			notes[cell.Coordinate] = {CellBakeState::Refused, cell.Why};
		return notes;
	}

	void HoldEditedCells(Store &store, std::span<const Entity> selection, EditedCells &held) {
		constexpr float SECONDS = 4.0f;
		if (held.World != store.Identity()) {
			held = {};
			held.World = store.Identity();
		}
		std::set<CellCoordinate> wanted;
		if (store.HasResource<engine::scene::CellActivities>())
			for (const Entity instance : selection) {
				if (wanted.size() == EditedCells::MAXIMUM) break;
				if (!store.Alive(instance)) continue;
				const Entity root = engine::scene::CellRootOf(store, instance);
				if (const auto *member =
						root == NULL_ENTITY ? nullptr : store.Get<engine::scene::CellMember>(root))
					wanted.insert(member->Home);
			}
		const std::vector<CellCoordinate> cells(wanted.begin(), wanted.end());
		if (cells == held.Cells && (cells.empty() || store.Time().Tick < held.RenewTick)) return;
		for (const uint32_t lease : held.Leases)
			(void)engine::scene::ReleaseStreamingLease(store, lease, NULL_ENTITY);
		held.Leases.clear();
		held.Cells = cells;
		const engine::world::CellSpace space = engine::scene::StreamingSpaceOf(store);
		for (const CellCoordinate &cell : cells) {
			const auto bounds = space.BoundsOf(cell);
			if (!bounds) continue;
			const engine::core::AABB box = *bounds;
			engine::scene::StreamingLease lease;
			if (engine::world::IsGroup(cell)) lease.Region = static_cast<uint32_t>(cell.Y);
			lease.Centre = box.Centre();
			// Short of the faces, so the neighbours are not asked for too.
			lease.HalfExtent = (box.Maximum - box.Minimum) * 0.49f;
			const float longest = std::max({lease.HalfExtent.X, lease.HalfExtent.Y, lease.HalfExtent.Z});
			if (longest > engine::scene::MAXIMUM_LEASE_HALF_EXTENT)
				lease.HalfExtent = lease.HalfExtent * (engine::scene::MAXIMUM_LEASE_HALF_EXTENT / longest);
			lease.Class = engine::world::CellPriority::Gameplay;
			lease.Needs = engine::world::CellNeed::Replication | engine::world::CellNeed::Presentation;
			lease.Purpose = Name("studio edit");
			if (const uint32_t id = engine::scene::TakeStreamingLease(store, lease, SECONDS); id != 0)
				held.Leases.push_back(id);
		}
		const float step = store.Time().Delta > 0.0f ? store.Time().Delta : 1.0f / 60.0f;
		held.RenewTick = store.Time().Tick + static_cast<uint64_t>(SECONDS * 0.5f / step);
	}

	size_t MoveToAlwaysLoaded(
		Store &store, engine::world::WorldId world, std::span<const Entity> instances, CommandLog &commands
	) {
		size_t changed = 0;
		engine::game::PropertyValue after;
		after.Type = engine::ecs::PropertyType::Enum;
		after.Name = Name("AlwaysLoaded");
		for (const Entity instance : instances)
			if (store.Alive(instance) &&
				WriteRecorded(
					store, world, instance, "StreamingMode", after, "Move to always loaded", commands
				))
				changed++;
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
		const engine::scene::StreamingRegions regions = engine::scene::StreamingRegionsOf(store);
		std::vector<uint8_t> touched(index.Cells.size(), 0);
		std::vector<uint8_t> wanted(index.Cells.size(), 0);
		std::vector<uint8_t> previous;
		for (const engine::core::Vector3 &point : path) {
			if (!std::isfinite(point.X) || !std::isfinite(point.Y) || !std::isfinite(point.Z)) continue;
			budget.Points++;
			uint32_t cells = 0;
			uint32_t held = 0;
			uint32_t arrivals = 0;
			std::vector<uint32_t> asked;
			std::vector<engine::world::CellHold> holds;
			const std::array sources{PlayerAt(settings, point)};
			engine::scene::AppendRegionHolds(store, regions, sources, NULL_ENTITY, asked, holds);
			for (size_t at = 0; at < index.Cells.size(); at++) {
				const CellCoordinate &cell = index.Cells[at].Coordinate;
				wanted[at] = index.Cells[at].Policy == engine::world::CellPolicy::AlwaysLoaded ||
							 (!engine::world::IsGroup(cell) &&
							  engine::world::DistanceSquaredTo(index.Grid.BoundsOf(cell), point) <= range) ||
							 std::ranges::any_of(holds, [&](const engine::world::CellHold &hold) {
								 return engine::world::HoldsCell(regions.Space, hold, cell, {cell, cell});
							 });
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

	std::vector<engine::world::InterestSource>
	StreamingSourcesOf(const Store &store, bool running, const engine::core::Vector3 &eye) {
		const engine::scene::StreamingSettings settings = engine::scene::StreamingSettingsOf(store);
		std::vector<engine::world::InterestSource> sources;
		if (running) {
			engine::scene::AppendSimulationInterest(store, settings, true, sources);
		} else {
			sources.push_back(PlayerAt(settings, eye));
			engine::scene::AppendPortalInterest(store, settings, 0, sources);
		}
		return sources;
	}

	StreamingPortalCost PreviewPortalCost(const Store &store, std::span<const engine::core::Vector3> path) {
		using engine::world::DirectDemand;
		StreamingPortalCost cost;
		std::array<engine::scene::WormholeState, engine::scene::MAX_SCENE_WORMHOLES> pairs;
		const size_t count = engine::scene::ResolveWormholes(store, pairs);
		for (size_t at = 0; at < count; at++) {
			if (pairs[at].RemoteSide == engine::scene::WORMHOLE_LOCAL_PAIR)
				cost.Mouths += 2;
			else
				cost.OtherWorlds++;
		}

		const engine::scene::StreamingSettings settings = engine::scene::StreamingSettingsOf(store);
		engine::scene::StreamingIndex index;
		engine::scene::BuildStreamingIndex(store, index);
		const CellHomes homes = CellHomesOf(store);
		const std::vector<uint8_t> cold(index.Cells.size(), 0);
		std::vector<DirectDemand> always;
		for (uint32_t at = 0; at < index.Cells.size(); at++)
			if (index.Cells[at].Policy == engine::world::CellPolicy::AlwaysLoaded)
				always.push_back({.Cell = at});
		engine::world::CellDemandResolver resolver;
		std::vector<DirectDemand> direct;
		const engine::scene::StreamingRegions regions = engine::scene::StreamingRegionsOf(store);
		// The cells some sources want, one byte each.
		const auto resolve = [&](std::span<const engine::world::InterestSource> sources) {
			direct = always;
			engine::world::AppendReachDemand(index.Grid, index.Reaches, sources, cold, 0, direct);
			std::vector<uint32_t> asked;
			std::vector<engine::world::CellHold> holds;
			engine::scene::AppendRegionHolds(store, regions, sources, NULL_ENTITY, asked, holds);
			engine::world::AppendHoldDemand(
				regions.Space, index.ByCoordinate, index.Cells, index.Reaches, holds, direct
			);
			std::vector<engine::world::CellDemand> demands;
			(void)resolver.Resolve(
				index.Grid, index.ByCoordinate, index.Cells, sources, direct, cold, 0, demands
			);
			std::vector<uint8_t> wanted(index.Cells.size(), 0);
			for (const engine::world::CellDemand &demand : demands)
				wanted[demand.Cell] = 1;
			return wanted;
		};

		const size_t points = std::min(path.size(), PORTAL_POINTS);
		for (size_t point = 0; point < points; point++) {
			const engine::core::Vector3 &at = path[point * path.size() / points];
			if (!std::isfinite(at.X) || !std::isfinite(at.Y) || !std::isfinite(at.Z)) continue;
			cost.Points++;
			std::vector<engine::world::InterestSource> sources{PlayerAt(settings, at)};
			engine::scene::PortalClosure closure;
			engine::scene::AppendPortalInterest(store, settings, 0, sources, &closure);
			const std::vector<uint8_t> here = resolve(std::span(sources).first(1));
			const std::vector<uint8_t> all = sources.size() == 1 ? here : resolve(sources);
			uint32_t cells = 0;
			uint32_t extra = 0;
			uint32_t instances = 0;
			for (size_t cell = 0; cell < all.size(); cell++) {
				cells += all[cell];
				if (all[cell] == 0 || here[cell] != 0) continue;
				extra++;
				if (const auto home = homes.Cells.find(index.Cells[cell].Coordinate);
					home != homes.Cells.end())
					instances += home->second.second;
			}
			if (cost.Points == 1 || extra > cost.PeakExtraCells) cost.Where = at;
			cost.PeakCells = std::max(cost.PeakCells, cells);
			cost.PeakExtraCells = std::max(cost.PeakExtraCells, extra);
			cost.PeakExtraInstances = std::max(cost.PeakExtraInstances, instances);
			cost.Worst.Views = std::max(cost.Worst.Views, closure.Views);
			cost.Worst.Arrivals = std::max(cost.Worst.Arrivals, closure.Arrivals);
			cost.Worst.Deepest = std::max(cost.Worst.Deepest, closure.Deepest);
			cost.Worst.Cycles = std::max(cost.Worst.Cycles, closure.Cycles);
			cost.Worst.Hidden = std::max(cost.Worst.Hidden, closure.Hidden);
			cost.Worst.Clipped = std::max(cost.Worst.Clipped, closure.Clipped);
		}
		return cost;
	}
}
