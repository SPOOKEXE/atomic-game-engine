#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/replication/SpatialInterest.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace engine::replication {

	namespace {
		// A row or group every client is sent, and one no client is.
		constexpr uint32_t EVERYWHERE = std::numeric_limits<uint32_t>::max();
		constexpr uint32_t NOWHERE = EVERYWHERE - 1;

		// How far past its cell a moving group has to be before it changes cell,
		// as a share of the cell's shortest edge.
		constexpr float EDGE_SHARE = 1.0f / 16.0f;
		// The same for something that leaves a group region, in metres.
		constexpr float REGION_EDGE = 0.5f;
	}

	const SpatialInterest::ClientState *SpatialInterest::Find(ClientId client) const {
		const auto found = Clients.find(client.Index);
		return found != Clients.end() && found->second.Generation == client.Generation ? &found->second
																					   : nullptr;
	}

	void SpatialRows::Assign(std::vector<SpatialRow> rows) {
		Settled = std::move(rows);
		Fresh.clear();
		const auto byEntity = [](const SpatialRow &left, const SpatialRow &right) {
			return left.Entity < right.Entity;
		};
		if (!std::is_sorted(Settled.begin(), Settled.end(), byEntity))
			std::sort(Settled.begin(), Settled.end(), byEntity);
	}

	namespace {
		// The first row at or past an entity.
		template <class Rows> auto RowAt(Rows &rows, uint64_t entity) {
			return std::lower_bound(
				rows.begin(), rows.end(), entity, [](const SpatialRow &row, uint64_t wanted) {
					return row.Entity < wanted;
				}
			);
		}
	}

	std::optional<uint32_t> SpatialRows::Find(uint64_t entity) const {
		for (const std::vector<SpatialRow> *rows : {&Settled, &Fresh})
			if (const auto at = RowAt(*rows, entity); at != rows->end() && at->Entity == entity)
				return at->Group == GONE ? std::nullopt : std::optional(at->Group);
		return std::nullopt;
	}

	void SpatialRows::Set(uint64_t entity, uint32_t group) {
		if (const auto at = RowAt(Settled, entity); at != Settled.end() && at->Entity == entity) {
			at->Group = group;
			return;
		}
		const auto at = RowAt(Fresh, entity);
		if (at != Fresh.end() && at->Entity == entity) {
			at->Group = group;
			return;
		}
		Fresh.insert(at, {entity, group});
		if (Fresh.size() < std::max<size_t>(1'024, Settled.size() / 128)) return;
		std::vector<SpatialRow> merged;
		merged.reserve(Settled.size() + Fresh.size());
		const auto keep = [&](const SpatialRow &row) {
			if (row.Group != GONE) merged.push_back(row);
		};
		auto fresh = Fresh.begin();
		for (const SpatialRow &row : Settled) {
			for (; fresh != Fresh.end() && fresh->Entity < row.Entity; ++fresh)
				keep(*fresh);
			keep(row);
		}
		for (; fresh != Fresh.end(); ++fresh)
			keep(*fresh);
		Settled = std::move(merged);
		Fresh.clear();
	}

	void SpatialRows::Erase(uint64_t entity) {
		for (std::vector<SpatialRow> *rows : {&Settled, &Fresh})
			if (const auto at = RowAt(*rows, entity); at != rows->end() && at->Entity == entity)
				at->Group = GONE;
	}

	uint32_t SpatialInterest::Occupy(const world::CellCoordinate &cell) {
		if (!world::IsValid(cell)) return EVERYWHERE;
		if (const auto slot = Index.Find(cell)) {
			GroupsIn[*slot]++;
			return *slot;
		}
		const auto emptied = std::find_if(Emptied.begin(), Emptied.end(), [&](uint32_t slot) {
			return Cells[slot].Coordinate == cell;
		});
		const uint32_t slot = emptied != Emptied.end() ? *emptied
							  : !Free.empty()		   ? Free.back()
													   : static_cast<uint32_t>(Cells.size());
		if (!Index.Insert(cell, slot)) return EVERYWHERE;
		if (emptied != Emptied.end()) {
			Emptied.erase(emptied);
		} else if (slot < Cells.size()) {
			Free.pop_back();
		} else {
			Cells.emplace_back();
			GroupsIn.push_back(0);
		}
		Cells[slot].Coordinate = cell;
		GroupsIn[slot] = 1;
		return slot;
	}

	void SpatialInterest::Vacate(uint32_t slot) {
		if (slot >= Cells.size() || --GroupsIn[slot] != 0) return;
		Index.Erase(Cells[slot].Coordinate);
		Emptied.push_back(slot);
	}

	void SpatialInterest::Reach(uint32_t group) {
		const SpatialGroup &placed = Groups[group];
		const bool wide =
			CellOf[group] < Cells.size() && placed.Reach.Contains(placed.Home) && placed.Reach.Count() > 1;
		uint32_t &at = ReachOf[group];
		if (wide) {
			if (at == EVERYWHERE) {
				at = static_cast<uint32_t>(Reaches.size());
				Reaches.emplace_back();
				ReachGroups.push_back(group);
			}
			Reaches[at] = {CellOf[group], placed.Reach};
		} else if (at != EVERYWHERE) {
			Reaches[at] = Reaches.back();
			ReachGroups[at] = ReachGroups.back();
			ReachOf[ReachGroups[at]] = at;
			Reaches.pop_back();
			ReachGroups.pop_back();
			at = EVERYWHERE;
		}
	}

	void SpatialInterest::Regroup(
		const world::CellSpace &space, std::vector<SpatialGroup> groups, std::vector<SpatialRow> rows
	) {
		Space = space;
		Groups = std::move(groups);
		Rows.Assign(std::move(rows));
		Cells.clear();
		Free.clear();
		Emptied.clear();
		Reaches.clear();
		ReachGroups.clear();
		CellOf.assign(Groups.size(), EVERYWHERE);
		ReachOf.assign(Groups.size(), EVERYWHERE);

		std::vector<world::CellCoordinate> occupied;
		occupied.reserve(Groups.size());
		for (const SpatialGroup &group : Groups)
			if (!group.Withheld && world::IsValid(group.Home)) occupied.push_back(group.Home);
		std::sort(occupied.begin(), occupied.end());
		occupied.erase(std::unique(occupied.begin(), occupied.end()), occupied.end());
		if (occupied.size() > world::cell_limits::CELLS_PER_WORLD)
			occupied.resize(world::cell_limits::CELLS_PER_WORLD);
		(void)Index.Build(occupied);
		Cells.reserve(occupied.size());
		for (const world::CellCoordinate &coordinate : occupied)
			Cells.push_back({.Coordinate = coordinate});
		GroupsIn.assign(Cells.size(), 0);
		for (uint32_t group = 0; group < Groups.size(); group++) {
			if (Groups[group].Withheld) {
				CellOf[group] = NOWHERE;
				continue;
			}
			const auto slot = Index.Find(Groups[group].Home);
			if (!slot) continue;
			CellOf[group] = *slot;
			GroupsIn[*slot]++;
			Reach(group);
		}
		for (auto &[number, client] : Clients) {
			client.Seen.assign(Cells.size(), 0);
			for (const world::CellCoordinate &held : client.Held)
				if (const auto slot = Index.Find(held)) client.Seen[*slot] = 1;
		}
	}

	void SpatialInterest::Respace(const world::CellSpace &space) {
		Space = space;
	}

	void SpatialInterest::Put(uint32_t number, const SpatialGroup &group) {
		if (number >= NOWHERE) return;
		if (number >= Groups.size()) {
			Groups.resize(number + 1, {NO_CELL, {}, false});
			CellOf.resize(number + 1, EVERYWHERE);
			ReachOf.resize(number + 1, EVERYWHERE);
		}
		const uint32_t before = CellOf[number];
		// Into the new cell before out of the old one, so staying empties nothing.
		CellOf[number] = group.Withheld ? NOWHERE : Occupy(group.Home);
		Vacate(before);
		Groups[number] = group;
		Reach(number);
	}

	void SpatialInterest::Drop(uint32_t number) {
		if (number < Groups.size()) Put(number, {NO_CELL, {}, false});
	}

	void SpatialInterest::Move(uint32_t group, const core::Vector3 &position) {
		if (group >= Groups.size()) return;
		const SpatialGroup &moving = Groups[group];
		const auto at = Space.OwnerOf(position);
		if (!at || *at == moving.Home) return;
		if (world::IsValid(moving.Home)) {
			const core::Vector3 &size = Space.Grid().Size;
			const float edge =
				world::IsGroup(moving.Home) ? REGION_EDGE : std::min({size.X, size.Y, size.Z}) * EDGE_SHARE;
			if (!world::IsGroup(*at) && Space.DistanceTo(moving.Home, position) < edge) return;
		}
		Put(group, {*at, {*at, *at}, moving.Withheld});
	}

	void SpatialInterest::Observe(
		ClientId client,
		std::span<const world::InterestSource> sources,
		bool behind,
		std::span<const world::CellHold> holds,
		ecs::Entity own
	) {
		if (!client.IsValid()) return;
		ClientState &state = Clients[client.Index];
		if (state.Generation != client.Generation) {
			state = {};
			state.Generation = client.Generation;
		}
		state.Sources.assign(sources.begin(), sources.end());
		state.Holds.assign(holds.begin(), holds.end());
		state.Own = own;
		state.Behind = behind ? state.Behind + 1 : 0;
		state.Keeping = behind ? 0 : state.Keeping + 1;
		if (state.Behind >= Pressure.ShrinkAfter && state.Scale > Pressure.Minimum) {
			state.Scale = std::max(Pressure.Minimum, state.Scale * Pressure.Step);
			state.Behind = 0;
		} else if (state.Keeping >= Pressure.GrowAfter && state.Scale < 1.0f) {
			state.Scale = std::min(1.0f, state.Scale / Pressure.Step);
			state.Keeping = 0;
		}
	}

	void SpatialInterest::Forget(ClientId client) {
		if (Find(client) != nullptr) Clients.erase(client.Index);
	}

	void SpatialInterest::Freeze(uint64_t tick) {
		ENGINE_PROFILE_CAT("SpatialInterest::Freeze", core::ProfileCategory::Network);
		Counted = {};
		ENGINE_DELTA("replication.interest.cells.freeze");
		Counted.OccupiedCells = Index.Size();
		for (auto &[slot, client] : Clients) {
			client.Seen.resize(Cells.size(), 0);
			Scaled.assign(client.Sources.begin(), client.Sources.end());
			if (client.Scale < 1.0f) {
				Counted.Shortened++;
				// What is only a guess goes before what the player is standing in.
				std::erase_if(Scaled, [](const world::InterestSource &source) {
					return source.Class == world::CellPriority::Speculative;
				});
				for (world::InterestSource &source : Scaled) {
					source.HorizonSeconds = 0.0f;
					const float enter = std::max(
						std::min(source.NearRange, source.EnterRange), source.EnterRange * client.Scale
					);
					source.LeaveRange = enter + (source.LeaveRange - source.EnterRange) * client.Scale;
					source.EnterRange = enter;
				}
			}
			Direct.clear();
			world::AppendReachDemand(Space.Grid(), Reaches, Scaled, client.Seen, tick, Direct);
			world::AppendHoldDemand(Space, Index, Cells, Reaches, client.Holds, Direct);
			client.OwnGroup = Rows.Find(client.Own.Id).value_or(EVERYWHERE);
			(void)Resolver.Resolve(Space.Grid(), Index, Cells, Scaled, Direct, client.Seen, tick, Wanted);

			const size_t before = client.Held.size();
			size_t kept = 0;
			std::vector<world::CellCoordinate> held;
			held.reserve(Wanted.size());
			for (const world::CellDemand &demand : Wanted) {
				kept += client.Seen[demand.Cell];
				held.push_back(Cells[demand.Cell].Coordinate);
			}
			std::sort(held.begin(), held.end());
			client.Seen.assign(Cells.size(), 0);
			for (const world::CellDemand &demand : Wanted)
				client.Seen[demand.Cell] = 1;
			client.Held = std::move(held);
			Counted.HeldCells += client.Held.size();
			Counted.Entered += client.Held.size() - kept;
			Counted.Left += before - kept;
		}
		// Nobody has an empty slot marked any more.
		Free.insert(Free.end(), Emptied.begin(), Emptied.end());
		Emptied.clear();
	}

	void SpatialInterest::Narrow(
		ClientId client, std::span<const ecs::Entity> candidates, std::span<uint8_t> accepted
	) const {
		const ClientState *state = Find(client);
		// Copied out, because a write to `accepted` could be to anything.
		const uint32_t *const cells = CellOf.data();
		const size_t groups = CellOf.size();
		const uint8_t *const seen = state == nullptr ? nullptr : state->Seen.data();
		const size_t known = state == nullptr ? 0 : state->Seen.size();
		const uint32_t own = state == nullptr ? EVERYWHERE : state->OwnGroup;
		uint8_t *const answer = accepted.data();
		Rows.Match(
			candidates.first(std::min(candidates.size(), accepted.size())),
			[=](size_t index, uint32_t group) {
				if (group >= groups || group == own) return;
				const uint32_t cell = cells[group];
				// In no cell, so everybody has it.
				if (cell == EVERYWHERE) return;
				if (cell >= known || seen[cell] == 0) answer[index] = 0;
			}
		);
	}

	float SpatialInterest::ScaleOf(ClientId client) const {
		const ClientState *state = Find(client);
		return state != nullptr ? state->Scale : 1.0f;
	}

	bool SpatialInterest::Holds(ClientId client, const world::CellCoordinate &cell) const {
		const ClientState *state = Find(client);
		return state != nullptr && std::binary_search(state->Held.begin(), state->Held.end(), cell);
	}
}
