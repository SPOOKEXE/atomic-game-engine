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

	bool SpatialInterest::HasRoomFor(const world::CellCoordinate &cell) const {
		return world::IsValid(cell) &&
			   (Occupied.size() < world::cell_limits::CELLS_PER_WORLD || Occupied.contains(cell));
	}

	void SpatialInterest::Occupy(const world::CellCoordinate &cell) {
		if (Occupied[cell]++ == 0) CellsMoved = true;
	}

	void SpatialInterest::Vacate(const world::CellCoordinate &cell) {
		const auto found = Occupied.find(cell);
		if (found == Occupied.end() || --found->second != 0) return;
		Occupied.erase(found);
		CellsMoved = true;
	}

	void SpatialInterest::Regroup(
		const world::CellSpace &space, std::vector<SpatialGroup> groups, std::vector<SpatialRow> rows
	) {
		Space = space;
		Groups = std::move(groups);
		Rows = std::move(rows);
		for (SpatialRow &row : Rows)
			if (row.Group >= Groups.size()) row.Group = EVERYWHERE;
		Occupied.clear();
		for (const SpatialGroup &group : Groups)
			if (!group.Withheld && HasRoomFor(group.Home)) Occupied[group.Home]++;
		CellsMoved = true;
	}

	void SpatialInterest::Move(uint32_t group, const core::Vector3 &position) {
		if (group >= Groups.size()) return;
		SpatialGroup &moving = Groups[group];
		const auto at = Space.OwnerOf(position);
		if (!at || *at == moving.Home || !HasRoomFor(*at)) return;
		const core::Vector3 &size = Space.Grid().Size;
		const float edge =
			world::IsGroup(moving.Home) ? REGION_EDGE : std::min({size.X, size.Y, size.Z}) * EDGE_SHARE;
		if (!world::IsGroup(*at) && Space.DistanceTo(moving.Home, position) < edge) return;
		if (!moving.Withheld) {
			Vacate(moving.Home);
			Occupy(*at);
		}
		moving.Home = *at;
		moving.Reach = {*at, *at};
		if (group < CellOf.size() && !CellsMoved && !moving.Withheld)
			CellOf[group] = Index.Find(*at).value_or(EVERYWHERE);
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

	void SpatialInterest::ListCells() {
		Cells.clear();
		std::vector<world::CellCoordinate> coordinates;
		coordinates.reserve(Occupied.size());
		for (const auto &[coordinate, groups] : Occupied) {
			Cells.push_back({.Coordinate = coordinate});
			coordinates.push_back(coordinate);
		}
		(void)Index.Build(coordinates);
		CellOf.assign(Groups.size(), EVERYWHERE);
		Reaches.clear();
		for (size_t group = 0; group < Groups.size(); group++) {
			const SpatialGroup &placed = Groups[group];
			if (placed.Withheld) {
				CellOf[group] = NOWHERE;
				continue;
			}
			const auto cell = Index.Find(placed.Home);
			if (!cell) continue;
			CellOf[group] = *cell;
			if (placed.Reach.Contains(placed.Home) && placed.Reach.Count() > 1)
				Reaches.push_back({*cell, placed.Reach});
		}
		for (auto &[slot, client] : Clients) {
			client.Seen.assign(Cells.size(), 0);
			for (const world::CellCoordinate &held : client.Held)
				if (const auto cell = Index.Find(held)) client.Seen[*cell] = 1;
		}
		CellsMoved = false;
	}

	void SpatialInterest::Freeze(uint64_t tick) {
		ENGINE_PROFILE_CAT("SpatialInterest::Freeze", core::ProfileCategory::Network);
		Counted = {};
		if (CellsMoved) ListCells();
		Counted.OccupiedCells = Cells.size();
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
			const auto own = std::lower_bound(
				Rows.begin(), Rows.end(), client.Own.Id, [](const SpatialRow &left, uint64_t id) {
					return left.Entity < id;
				}
			);
			client.OwnGroup = own != Rows.end() && own->Entity == client.Own.Id ? own->Group : EVERYWHERE;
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
	}

	void SpatialInterest::Narrow(
		ClientId client, std::span<const ecs::Entity> candidates, std::span<uint8_t> accepted
	) const {
		const ClientState *state = Find(client);
		auto row = Rows.begin();
		for (size_t index = 0; index < candidates.size() && index < accepted.size(); index++) {
			const uint64_t entity = candidates[index].Id;
			if (row != Rows.end() && row->Entity < entity) {
				// Both lists are sorted and nearly the same, so the next row is
				// almost always the one.
				if (++row != Rows.end() && row->Entity < entity)
					row = std::lower_bound(row, Rows.end(), entity, [](const SpatialRow &left, uint64_t id) {
						return left.Entity < id;
					});
			}
			if (row == Rows.end()) return;
			if (row->Entity != entity || row->Group == EVERYWHERE) continue;
			const uint32_t cell = CellOf[row->Group];
			if (cell == EVERYWHERE || (state != nullptr && row->Group == state->OwnGroup)) continue;
			if (cell == NOWHERE || state == nullptr || state->Seen[cell] == 0) accepted[index] = 0;
		}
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
