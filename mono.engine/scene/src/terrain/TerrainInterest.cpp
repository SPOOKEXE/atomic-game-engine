// See `TerrainInterest` in `engine/scene/terrain/TerrainEdits.hpp`.

#include "EditedGround.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/streaming/PortalInterest.hpp>
#include <engine/scene/streaming/StreamingLeases.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/world/CellDemand.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <optional>

namespace engine::scene {
	namespace {
		// How far past its reach a patch is still sent to somebody who has it.
		constexpr double INTEREST_LETS_GO = 1.25;
		// Voxels somebody may go before what is near is looked for again, and how many so that
		// it cannot wait for a turn.
		constexpr double MOVED_VOXELS = 32.0;
		constexpr double JUMPED_VOXELS = 512.0;
		// Cubes of patches looked at in one call for those that can wait.
		constexpr size_t INTEREST_CUBES = 4096;
		// Regions somebody new is shown at first, one client in each call after that, and all
		// clients together. Packing them for the wire is work of the server's tick, some 0.1 ms each.
		constexpr size_t FIRST_REGIONS = 128;
		constexpr size_t MORE_REGIONS = 16;
		constexpr size_t ALL_REGIONS = 64;
		// Regions close to somebody that go out in one call, whoever they are for: what a crowd
		// that came somewhere waits for.
		constexpr size_t CLOSE_REGIONS = 256;

		// How far the furthest of some places is from where it was, or no number for others.
		double MovedBetween(
			const std::vector<std::array<double, 3>> &before, const std::vector<std::array<double, 3>> &now
		) {
			if (before.size() != now.size()) return JUMPED_VOXELS;
			double most = 0.0;
			for (size_t index = 0; index < now.size(); ++index)
				most = std::max(
					most,
					std::hypot(
						now[index][0] - before[index][0],
						now[index][1] - before[index][1],
						now[index][2] - before[index][2]
					)
				);
			return most;
		}
	}

	namespace {
		// A world without such ground asks nobody to wait for it.
		void ForgetAround(ecs::Store &store) {
			if (store.CountMatching<EditsAround>() == 0 || store.AdoptOnly()) return;
			std::vector<ecs::Entity> rows;
			store.Each<const EditsAround>([&](ecs::Entity row, const EditsAround &) { rows.push_back(row); });
			for (const ecs::Entity row : rows)
				store.Remove<EditsAround>(row);
		}
	}

	void TerrainInterest::Prepare(ecs::Store &store, std::span<const Viewer> viewers) {
		detail::EditedGround &edits = detail::EditedGround::Of(store);
		Flat = !detail::HasRoundGround(store);
		if ((Flat && edits.Packs.empty()) || (edits.Packs.empty() && edits.StandingRegions == 0)) {
			Rows = nullptr;
			Standings.clear();
			ForgetAround(store);
			return;
		}
		ENGINE_PROFILE_CAT("prepare terrain edits", core::ProfileCategory::Network);
		ENGINE_DELTA("scene.terrain.edits.prepare");
		Rows = edits.Rows();
		if (Flat) {
			Standings.clear();
			ForgetAround(store);
			return;
		}
		const SmoothTerrain settings = SmoothTerrainSettings(store);
		// Another world gives its patches other numbers.
		if (World != &edits) Standings.clear();
		if (World != &edits || Detail != settings.Detail || VoxelSize != settings.VoxelSize) {
			World = &edits;
			Detail = settings.Detail;
			VoxelSize = settings.VoxelSize;
			for (auto &[id, standing] : Standings)
				standing.Asked = false;
		}
		const double seen = TerrainEditSeenFrom(1.0, Detail);
		const StreamingSettings streaming = StreamingSettingsOf(store);
		const size_t numbers = edits.Tree.Numbers();

		std::vector<world::InterestSource> sources, everybody;
		AppendLeaseInterest(store, ecs::NULL_ENTITY, false, everybody);
		PortalClosure portals;
		const auto placesOf = [&](const Viewer &viewer, Standing &standing) {
			sources.clear();
			if (viewer.Player == ecs::NULL_ENTITY) {
				AppendWindowInterest(store, streaming, sources, &portals);
			} else {
				AppendCharacterInterest(store, streaming, viewer.Player, sources, &portals);
				// Somebody without a body keeps what they were looking at.
				if (sources.empty() && !standing.Places.empty()) return;
				if (sources.empty()) AppendSpawnInterest(store, streaming, viewer.Player, sources);
				AppendLeaseInterest(store, viewer.Player, false, sources);
			}
			sources.insert(sources.end(), everybody.begin(), everybody.end());
			standing.Places.clear();
			for (const world::InterestSource &source : sources) {
				const world::WorldPoint point = world::WorldPointOf(store, source.Position);
				standing.Places.push_back({point.X / VoxelSize, point.Y / VoxelSize, point.Z / VoxelSize});
			}
			std::ranges::sort(standing.Places);
			const auto twice = std::ranges::unique(standing.Places);
			standing.Places.erase(twice.begin(), twice.end());
		};
		// Close by nothing may be missing, or somebody walks on ground they do not see.
		const double close = TERRAIN_EDITS_NEAR / VoxelSize + MOVED_VOXELS;
		const auto lookRound = [&](Standing &standing) {
			std::vector<uint8_t> near(numbers, 0), shown(numbers, 0);
			size_t cubes = 0;
			standing.Waiting.clear();
			for (const auto &place : standing.Places)
				cubes += edits.Tree.EachNear(
					place, seen, INTEREST_LETS_GO, [&](uint32_t patch, double nearness, double away) {
						// A number may be another patch's by now.
						const bool same =
							patch < standing.Near.size() && edits.At(patch).Born < standing.Patches;
						if (nearness >= 1.0 && !(same && standing.Near[patch] != 0)) return;
						near[patch] = 1;
						shown[patch] = same ? standing.Shown[patch] : 0;
						if (shown[patch] == 0) standing.Waiting.emplace_back(away, patch);
					}
				);
			std::ranges::sort(standing.Waiting, std::greater{});
			standing.Near = std::move(near);
			standing.Shown = std::move(shown);
			standing.Looked = standing.Places;
			standing.Patches = edits.NextChange();
			standing.Grades = edits.Grades;
			standing.Asked = true;
			return cubes;
		};

		// Only what is close, for somebody who came from far and whose turn is still to come.
		const auto lookClose = [&](Standing &standing) {
			standing.Near.resize(numbers, 0);
			standing.Shown.resize(numbers, 0);
			standing.Waiting.clear();
			for (const auto &place : standing.Places)
				edits.Tree.EachIn(
					{place[0] - close, place[1] - close, place[2] - close},
					{place[0] + close, place[1] + close, place[2] + close},
					[&](uint32_t patch) {
						const double away = edits.Tree.Away(patch, place);
						if (away > close || edits.Tree.Nearness(patch, place, seen) >= 1.0) return;
						// A number may be another patch's by now.
						if (edits.At(patch).Born >= standing.Patches) standing.Shown[patch] = 0;
						standing.Near[patch] = 1;
						if (standing.Shown[patch] == 0) standing.Waiting.emplace_back(away, patch);
					}
				);
			std::ranges::sort(standing.Waiting, std::greater{});
		};

		struct Showing {
			Standing *To;
			bool Fresh, Busy;
		};
		// Shows the next patch of somebody, or nothing where the next is further than so far.
		//
		// @return The regions of it, none for one that is packed, which comes to the list again
		//         once it stands.
		const auto showNext = [&](Standing &standing, double furthest) -> std::optional<size_t> {
			while (!standing.Waiting.empty()) {
				const auto [away, patch] = standing.Waiting.back();
				if (away > furthest) return std::nullopt;
				standing.Waiting.pop_back();
				if (standing.Near[patch] == 0 || standing.Shown[patch] != 0) continue;
				const size_t count = edits.At(patch).Standing.size();
				standing.Shown[patch] = uint8_t(count != 0);
				return count;
			}
			return std::nullopt;
		};

		// Each patch once, the same list for all who have followed up to the same change.
		uint64_t since = 0;
		std::vector<uint32_t> changed;
		const auto changedSince = [&](uint64_t from) -> const std::vector<uint32_t> & {
			if (since == from) return changed;
			since = from;
			changed.assign(
				edits.Changes.begin() + std::ptrdiff_t(from - edits.FirstChange), edits.Changes.end()
			);
			detail::SortOnce(changed);
			return changed;
		};

		for (auto &[id, standing] : Standings)
			standing.Here = false;
		std::vector<Standing *> waiting, jumped;
		std::vector<Showing> showing;
		for (const Viewer &viewer : viewers) {
			Standing &standing = Standings[viewer.Id];
			standing.Here = true;
			placesOf(viewer, standing);
			WriteAround(store, viewer.Player, standing, seen);
			const double moved = MovedBetween(standing.Looked, standing.Places);
			if (!standing.Asked || moved >= JUMPED_VOXELS) {
				jumped.push_back(&standing);
				showing.push_back({&standing, standing.Patches == 0, viewer.Busy});
				standing.Asked = false;
				lookClose(standing);
				continue;
			}
			if (moved >= MOVED_VOXELS || standing.Grades != edits.Grades ||
				standing.Patches < edits.FirstChange)
				waiting.push_back(&standing);
			standing.Near.resize(numbers, 0);
			standing.Shown.resize(numbers, 0);
			const size_t before = standing.Waiting.size();
			// The patches somebody just edited, came to or put back. One that is gone holds
			// nothing, and its number may be another's by now.
			for (const uint32_t patch : changedSince(std::max(standing.Patches, edits.FirstChange))) {
				const detail::EditedGround::Patch &held = edits.At(patch);
				double nearness = INTEREST_LETS_GO, away = std::numeric_limits<double>::infinity();
				if (!held.Standing.empty() || held.Pack != ecs::NULL_ENTITY)
					for (const auto &place : standing.Places) {
						nearness = std::min(nearness, edits.Tree.Nearness(patch, place, seen));
						away = std::min(away, edits.Tree.Away(patch, place));
					}
				const bool same = held.Born < standing.Patches;
				const bool had = same && standing.Near[patch] != 0;
				standing.Near[patch] = uint8_t(nearness < (had ? INTEREST_LETS_GO : 1.0));
				if (!same || standing.Near[patch] == 0) standing.Shown[patch] = 0;
				if (standing.Near[patch] != 0 && standing.Shown[patch] == 0)
					standing.Waiting.emplace_back(away, patch);
			}
			if (standing.Patches >= edits.FirstChange) standing.Patches = edits.NextChange();
			if (standing.Waiting.size() != before) std::ranges::sort(standing.Waiting, std::greater{});
			showing.push_back({&standing, false, viewer.Busy});
		}
		std::erase_if(Standings, [](const auto &entry) { return !entry.second.Here; });
		// In turns, so that a crowd that runs or jumps costs no more than a few of them.
		size_t cubes = 0, looked = 0;
		for (; looked < jumped.size() && cubes < INTEREST_CUBES; ++looked)
			cubes += lookRound(*jumped[looked]);
		for (size_t count = 0; count < waiting.size() && cubes < INTEREST_CUBES; ++count)
			cubes += lookRound(*waiting[Turn++ % waiting.size()]);
		std::erase_if(showing, [](const Showing &one) { return one.To->Waiting.empty(); });

		// One patch each and round again, so that everybody has what is nearest to them first.
		size_t left = CLOSE_REGIONS;
		for (size_t dry = 0; left != 0 && dry < showing.size();) {
			const auto regions = showNext(*showing[CloseTurn++ % showing.size()].To, close);
			dry = regions ? 0 : dry + 1;
			left -= std::min(left, regions.value_or(0));
		}
		size_t fresh = FIRST_REGIONS * 2, others = ALL_REGIONS;
		for (size_t count = 0; count < showing.size(); ++count) {
			const Showing &one = showing[(Turn + count) % showing.size()];
			size_t &from = one.Fresh ? fresh : others;
			size_t most = one.Busy ? 0 : std::min(one.Fresh ? FIRST_REGIONS : MORE_REGIONS, from);
			from -= most;
			while (most != 0 && (one.To->Waiting.empty() || one.To->Waiting.back().first > close)) {
				const auto regions = showNext(*one.To, std::numeric_limits<double>::infinity());
				if (!regions) break;
				most -= std::min(most, *regions);
			}
			from += most;
		}
		if (waiting.empty()) ++Turn;
		core::Metrics::SetGauge(
			"scene.terrain_edits.waiting", double(waiting.size() + jumped.size() - looked)
		);
	}

	void
	TerrainInterest::WriteAround(ecs::Store &store, ecs::Entity player, Standing &standing, double seen) {
		if (player == ecs::NULL_ENTITY || store.AdoptOnly()) return;
		const auto *const rig = store.Get<Character>(CharacterOf(store, player));
		const auto *const placed = rig != nullptr ? store.Get<Transform>(rig->Root) : nullptr;
		if (placed == nullptr) return;
		detail::EditedGround &edits = detail::EditedGround::Of(store);
		const world::WorldPoint point = world::WorldPointOf(store, placed->Frame.Position);
		const std::array<double, 3> voxel{point.X / VoxelSize, point.Y / VoxelSize, point.Z / VoxelSize};
		constexpr double SIDE = double(TERRAIN_PATCH) * TERRAIN_REGION * TERRAIN_BRICK;
		EditsAround around;
		for (size_t axis = 0; axis < 3; ++axis) {
			if (!(std::abs(voxel[axis]) < double(INT32_MAX / 2))) return;
			around.Patch[axis] = int32_t(std::floor(voxel[axis] / SIDE - 0.5));
		}
		uint8_t close = 0;
		for (size_t index = 0; index < around.Regions.size(); ++index) {
			detail::PatchKey key = around.Patch, was{};
			for (size_t axis = 0; axis < 3; ++axis) {
				key[axis] += int32_t(index >> axis & 1);
				was[axis] = key[axis] - standing.Around.Patch[axis];
			}
			size_t regions = 0;
			const bool isClose = detail::AwayFromPatch(key, voxel) * VoxelSize <= TERRAIN_EDITS_NEAR;
			const uint32_t patch = isClose ? edits.Tree.Find(key) : detail::EditedGround::NONE;
			// One that is never sent, or never comes, is waited for by nobody.
			if (patch != detail::EditedGround::NONE && !edits.At(patch).Refused &&
				edits.Tree.Nearness(patch, voxel, seen) < 1.0) {
				const detail::EditedGround::Patch &held = edits.At(patch);
				regions =
					held.Pack != ecs::NULL_ENTITY ? edits.RowsOf(held.Pack).size() : held.Standing.size();
			}
			// What is dug beside somebody comes when it comes, and holds nobody up.
			if (std::ranges::all_of(was, [](int32_t part) { return part == 0 || part == 1; })) {
				const size_t before = size_t(was[0] + was[1] * 2 + was[2] * 4);
				if ((standing.Close >> before & 1) != 0)
					regions = std::min(regions, size_t(standing.Around.Regions[before]));
			}
			close |= uint8_t(isClose) << index;
			around.Regions[index] = uint8_t(std::min<size_t>(regions, UINT8_MAX));
		}
		standing.Around = around;
		standing.Close = close;
		const auto *const held = store.Get<EditsAround>(rig->Root);
		if (std::ranges::all_of(around.Regions, [](uint8_t count) { return count == 0; })) {
			if (held != nullptr) store.Remove<EditsAround>(rig->Root);
		} else if (held == nullptr || *held != around) {
			store.Set(rig->Root, around);
		}
	}

	bool HasEditsAround(ecs::Store &store, ecs::Entity root) {
		const auto *const asked = store.Get<EditsAround>(root);
		if (asked == nullptr) return true;
		const EditsAround around = *asked;
		detail::EditedGround &edits = detail::EditedGround::Of(store);
		for (size_t index = 0; index < around.Regions.size(); ++index) {
			if (around.Regions[index] == 0) continue;
			detail::PatchKey key = around.Patch;
			// From a server that may say anything.
			for (size_t axis = 0; axis < 3; ++axis)
				key[axis] = int32_t(int64_t(key[axis]) + int64_t(index >> axis & 1));
			const uint32_t patch = edits.Tree.Find(key);
			if (patch == detail::EditedGround::NONE ||
				edits.At(patch).Standing.size() < around.Regions[index])
				return false;
		}
		return true;
	}

	void RegisterEditsAroundComponent() {
		ecs::Components::Register<EditsAround>("scene.EditsAround");
	}

	void TerrainInterest::Narrow(
		uint64_t viewer, std::span<const ecs::Entity> candidates, std::span<uint8_t> accepted
	) const {
		if (Rows == nullptr) return;
		const auto found = Standings.find(viewer);
		const Standing *const standing = found != Standings.end() ? &found->second : nullptr;
		const auto sent = [&](uint32_t patch) {
			if (patch == Row::PACKED) return false;
			if (Flat) return true;
			return standing != nullptr && patch < standing->Shown.size() && standing->Shown[patch] != 0;
		};
		size_t at = 0;
		for (const Row &row : *Rows) {
			if (sent(row.Patch)) continue;
			// The list has all there is in it, so what is looked for is mostly close by.
			if (at < candidates.size() && candidates[at].Id < row.Entity) {
				size_t step = 1;
				while (at + step < candidates.size() && candidates[at + step].Id < row.Entity)
					at += step, step *= 2;
				at = size_t(
					std::ranges::lower_bound(
						candidates.subspan(at, std::min(step + 1, candidates.size() - at)),
						row.Entity,
						{},
						&ecs::Entity::Id
					) -
					candidates.begin()
				);
			}
			for (; at < candidates.size() && candidates[at].Id < row.Entity + row.Count; ++at)
				accepted[at] = 0;
			if (at == candidates.size()) return;
		}
	}
}
