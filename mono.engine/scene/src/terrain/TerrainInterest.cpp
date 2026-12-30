// See `TerrainInterest` in `engine/scene/terrain/TerrainEdits.hpp`.

#include "EditedGround.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/streaming/PortalInterest.hpp>
#include <engine/scene/streaming/StreamingLeases.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/world/CellDemand.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>

namespace engine::scene {
	namespace {
		// How far past its reach a patch is still sent to somebody who has it.
		constexpr double INTEREST_LETS_GO = 1.25;
		// Voxels somebody may go before what is near is looked for again, and how many so that
		// it cannot wait for a turn.
		constexpr double MOVED_VOXELS = 32.0;
		constexpr double JUMPED_VOXELS = 512.0;
		// Cubes of patches looked at in one call for those that can wait.
		constexpr size_t INTEREST_CUBES = 16384;
		// Regions somebody new is shown at first, one client in each call after that, and all
		// clients together. Packing them for the wire is work of the server's tick, some 0.1 ms each.
		constexpr size_t FIRST_REGIONS = 128;
		constexpr size_t MORE_REGIONS = 16;
		constexpr size_t ALL_REGIONS = 64;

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

	void TerrainInterest::Prepare(ecs::Store &store, std::span<const Viewer> viewers) {
		detail::EditedGround &edits = detail::EditedGround::Of(store);
		Flat = !detail::HasRoundGround(store);
		if ((Flat && edits.Packs.empty()) || (edits.Packs.empty() && edits.StandingRegions == 0)) {
			Rows = nullptr;
			Standings.clear();
			return;
		}
		ENGINE_PROFILE_CAT("prepare terrain edits", core::ProfileCategory::Network);
		ENGINE_DELTA("scene.terrain.edits.prepare");
		Rows = edits.Rows();
		if (Flat) {
			Standings.clear();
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

		// Shows more of what is within reach. Close by nothing may be missing, or somebody walks
		// on ground they do not see.
		const double close = TERRAIN_EDITS_NEAR / VoxelSize + MOVED_VOXELS;
		struct Showing {
			Standing *To;
			bool Fresh, Busy;
		};
		size_t left = ALL_REGIONS;
		const auto show = [&](const Showing &showing) {
			Standing &standing = *showing.To;
			size_t regions = 0;
			const size_t most = showing.Busy	? 0
								: showing.Fresh ? FIRST_REGIONS
												: std::min(MORE_REGIONS, left);
			while (!standing.Waiting.empty()) {
				const auto [away, patch] = standing.Waiting.back();
				if (regions >= most && away > close) break;
				standing.Waiting.pop_back();
				if (standing.Near[patch] == 0 || standing.Shown[patch] != 0) continue;
				// One that is packed comes to the list again once it stands.
				const size_t count = edits.At(patch).Standing.size();
				standing.Shown[patch] = uint8_t(count != 0);
				regions += count;
			}
			if (!showing.Fresh) left -= std::min(left, regions);
		};

		for (auto &[id, standing] : Standings)
			standing.Here = false;
		std::vector<Standing *> waiting;
		std::vector<Showing> showing;
		for (const Viewer &viewer : viewers) {
			Standing &standing = Standings[viewer.Id];
			standing.Here = true;
			placesOf(viewer, standing);
			const double moved = MovedBetween(standing.Looked, standing.Places);
			if (!standing.Asked || moved >= JUMPED_VOXELS) {
				showing.push_back({&standing, !standing.Asked, viewer.Busy});
				lookRound(standing);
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
			for (uint64_t at = std::max(standing.Patches, edits.FirstChange); at < edits.NextChange(); ++at) {
				const uint32_t patch = edits.Changes[size_t(at - edits.FirstChange)];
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
		// In turns, so that a crowd that runs costs no more than a few of them.
		for (size_t cubes = 0, count = 0; count < waiting.size() && cubes < INTEREST_CUBES; ++count)
			cubes += lookRound(*waiting[Turn++ % waiting.size()]);
		std::erase_if(showing, [](const Showing &one) { return one.To->Waiting.empty(); });
		for (size_t count = 0; count < showing.size(); ++count)
			show(showing[(Turn + count) % showing.size()]);
		if (waiting.empty()) ++Turn;
		core::Metrics::SetGauge("scene.terrain_edits.waiting", double(waiting.size()));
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
