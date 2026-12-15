#include "CellInterest.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/replication/Authority.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/streaming/PortalInterest.hpp>
#include <engine/scene/streaming/StreamingLeases.hpp>

#include <algorithm>
#include <array>
#include <utility>

namespace server {

	using engine::core::Vector3;
	using engine::ecs::Entity;
	using engine::ecs::NULL_ENTITY;
	using engine::ecs::Store;
	using engine::replication::SpatialGroup;
	using engine::replication::SpatialRow;

	void CellInterest::Regroup(const Store &store) {
		ENGINE_PROFILE_CAT("Server::GroupCells", engine::core::ProfileCategory::Network);
		Space = Regions.Space;
		engine::scene::CollectStreamedSubtrees(store, Subtrees);
		std::vector<SpatialGroup> groups;
		std::vector<SpatialRow> rows;
		groups.reserve(Subtrees.size());
		Movers.clear();
		Contents.clear();
		for (const engine::scene::StreamedSubtree &subtree : Subtrees) {
			const auto home = Space.OwnerOf(subtree.Pivot);
			// Somewhere no cell is has no range to be in, so everybody has it.
			if (!home) continue;
			SpatialGroup group{*home, {*home, *home}, subtree.Withheld};
			if (subtree.Coverage && subtree.Coverage->Contains(*home)) group.Reach = *subtree.Coverage;
			const auto index = static_cast<uint32_t>(groups.size());
			groups.push_back(group);
			if (const auto *region = Regions.Of(*home); region != nullptr && !subtree.Withheld)
				Contents[region->Settings.Number].push_back(subtree.Root);
			rows.push_back({subtree.Root.Id, index});
			store.EachDescendant(subtree.Root, [&](Entity below) { rows.push_back({below.Id, index}); });
			if (subtree.Lead == NULL_ENTITY) continue;
			const Vector3 at = store.Get<engine::scene::Transform>(subtree.Lead)->Frame.Position;
			Movers.emplace(subtree.Lead.Id, Mover{index, subtree.Pivot - at});
		}
		std::sort(rows.begin(), rows.end(), [](const SpatialRow &left, const SpatialRow &right) {
			return left.Entity < right.Entity;
		});
		Spatial.Regroup(Space, std::move(groups), std::move(rows));
	}

	void CellInterest::FollowMoves(const Store &store) {
		using engine::scene::Transform;
		const uint64_t version = store.ComponentChangeVersion<Transform>();
		if (version != 0 && version == TransformVersion) return;
		const auto follow = [&](Entity lead, const Mover &mover) {
			if (const Transform *placed = store.Get<Transform>(lead))
				Spatial.Move(mover.Group, placed->Frame.Position + mover.Offset);
		};
		// The list of what moved since the last clear is enough only when nothing
		// was cleared unseen.
		if (version != 0 && store.ComponentClearedChangeVersion<Transform>() <= TransformVersion) {
			for (const Entity moved : store.ChangedEntitiesOf<Transform>())
				if (const auto found = Movers.find(moved.Id); found != Movers.end())
					follow(moved, found->second);
		} else {
			for (const auto &[lead, mover] : Movers)
				follow(Entity{lead}, mover);
		}
		TransformVersion = version;
	}

	void CellInterest::Prepare(const Store &store, std::span<const CellViewer> viewers, uint64_t tick) {
		Settings = engine::scene::StreamingSettingsOf(store);
		Streaming = Settings.Enabled;
		if (!Streaming) {
			Taken = {};
			return;
		}
		ENGINE_PROFILE_CAT("Server::PrepareCells", engine::core::ProfileCategory::Network);
		const Key now{
			.Identity = store.Identity(),
			.Layout = store.LayoutRevision(),
			.Parents = store.ComponentMutationVersion(engine::ecs::Components::Of<engine::ecs::Hierarchy>()),
			.Members =
				store.ComponentMutationVersion(engine::ecs::Components::Of<engine::scene::CellMember>()),
			.Coverage =
				store.ComponentMutationVersion(engine::ecs::Components::Of<engine::scene::CellCoverage>()),
			.Overrides = store.ComponentMutationVersion(
				engine::ecs::Components::Of<engine::scene::StreamingOverride>()
			),
			.Declarations = engine::scene::StreamingDeclarationVersion(store),
		};
		const uint32_t refused = Regions.Refused;
		Regions = engine::scene::StreamingRegionsOf(store);
		if (Regions.Refused > refused)
			ENGINE_WARN(
				"streaming: {} regions do nothing: a world has {} at most, and one inside something that "
				"streams itself does not count",
				Regions.Refused,
				engine::world::cell_limits::REGIONS
			);
		if (now != Taken || !(Space == Regions.Space)) {
			Regroup(store);
			TransformVersion = store.ComponentChangeVersion<engine::scene::Transform>();
			Taken = now;
		} else {
			FollowMoves(store);
		}

		const engine::world::WorldOrigin origin = engine::world::WorldOriginOf(store);
		engine::scene::PortalClosure portals;
		for (const CellViewer &viewer : viewers) {
			Standing &standing = Bodies[viewer.Client.Index];
			if (standing.Generation != viewer.Client.Generation)
				standing = {viewer.Client.Generation, {}, {}, {}};
			Sources.clear();
			engine::scene::AppendCharacterInterest(store, Settings, viewer.Player, Sources, &portals);
			if (!Sources.empty()) {
				standing.Body = Sources;
				standing.Origin = origin;
				// A body that is gone has stopped moving.
				for (engine::world::InterestSource &source : standing.Body)
					source.Velocity = {};
			} else if (!standing.Body.empty()) {
				const Vector3 moved = engine::world::MoveBetween(standing.Origin, origin).value_or(Vector3{});
				for (engine::world::InterestSource &source : standing.Body)
					source.Position = source.Position + moved;
				standing.Origin = origin;
				Sources = standing.Body;
			} else {
				// Nobody has seen this player yet, so the world around the spawn
				// is what it will need first.
				engine::scene::AppendSpawnInterest(store, Settings, viewer.Player, Sources);
			}
			engine::scene::AppendLeaseInterest(store, viewer.Player, false, Sources);
			engine::scene::AppendLeaseInterest(store, NULL_ENTITY, false, Sources);
			Holds.clear();
			engine::scene::AppendRegionHolds(store, Regions, Sources, viewer.Player, standing.Held, Holds);
			Spatial.Observe(
				viewer.Client, Sources, viewer.Behind, Holds, engine::scene::CharacterOf(store, viewer.Player)
			);
		}
		// A client that is not in the list has left.
		std::erase_if(Bodies, [&](const auto &entry) {
			const bool here = std::any_of(viewers.begin(), viewers.end(), [&](const CellViewer &viewer) {
				return viewer.Client.Index == entry.first &&
					   viewer.Client.Generation == entry.second.Generation;
			});
			if (!here) Spatial.Forget({entry.first, entry.second.Generation});
			return !here;
		});
		Sources.clear();
		engine::scene::AppendWindowInterest(store, Settings, Sources, &portals);
		Holds.clear();
		engine::scene::AppendRegionHolds(store, Regions, Sources, NULL_ENTITY, WindowHeld, Holds);
		Spatial.Observe(VISITOR, Sources, false, Holds);
		Spatial.Freeze(tick);

		const engine::replication::SpatialInterestCounters &counted = Spatial.Counters();
		engine::core::Metrics::SetGauge("server.cells.occupied", static_cast<double>(counted.OccupiedCells));
		engine::core::Metrics::SetGauge("server.cells.held", static_cast<double>(counted.HeldCells));
		engine::core::Metrics::SetGauge("server.cells.shortened", static_cast<double>(counted.Shortened));
		engine::core::Metrics::SetGauge("server.cells.portal.views", portals.Views);
		engine::core::Metrics::SetGauge("server.cells.portal.arrivals", portals.Arrivals);
		engine::core::Metrics::SetGauge("server.cells.portal.clipped", portals.Clipped);
		engine::core::Metrics::Count("server.cells.entered", static_cast<double>(counted.Entered));
		engine::core::Metrics::Count("server.cells.left", static_cast<double>(counted.Left));
	}

	void CellInterest::Welcome(Store &store, Entity player) {
		if (engine::scene::StreamingSettingsOf(store).Enabled)
			store.Set(player, engine::scene::RegionPasses{});
	}

	CellInterest::Ground CellInterest::GroundOf(const Store &store, uint32_t number) const {
		using engine::scene::Transform;
		const auto byId = [](Entity left, Entity right) { return left.Id < right.Id; };
		const auto changed = store.ChangedEntitiesOf<Transform>();
		std::vector<Entity> moved(changed.begin(), changed.end());
		std::sort(moved.begin(), moved.end(), byId);
		Ground ground;
		const auto look = [&](Entity part) {
			if (!store.Has<engine::scene::Collider>(part) || store.Has<engine::scene::Simulated>(part))
				return;
			(std::binary_search(moved.begin(), moved.end(), part, byId) ? ground.Moved : ground.Still)
				.push_back(part);
		};
		if (const auto found = Contents.find(number); found != Contents.end())
			for (const Entity root : found->second) {
				if (!store.Alive(root) || store.Has<engine::scene::Character>(root)) continue;
				look(root);
				store.EachDescendant(root, look);
			}
		return ground;
	}

	void CellInterest::WritePasses(
		Store &store, std::span<const CellViewer> viewers, const engine::replication::Authority &authority
	) {
		using engine::scene::MAXIMUM_REGION_PASSES;
		using engine::scene::RegionPasses;
		if (!Streaming) return;
		static const std::array WHERE{
			engine::core::Name("scene.Bounds"),
			engine::core::Name("scene.Collider"),
			engine::core::Name("scene.Transform")
		};
		// Worked out for the first viewer who asks.
		std::map<uint32_t, Ground> grounds;

		for (const CellViewer &viewer : viewers) {
			if (!store.Alive(viewer.Player)) continue;
			const auto *held = store.Get<RegionPasses>(viewer.Player);
			const auto standing = Bodies.find(viewer.Client.Index);
			std::vector<std::pair<float, uint32_t>> open;
			if (standing != Bodies.end())
				for (const uint32_t number : standing->second.Held) {
					const engine::scene::StreamingRegions::Row *region = Regions.Find(number);
					if (region == nullptr || !region->Settings.Group ||
						!engine::scene::IsRegionOpen(store, *region, NULL_ENTITY))
						continue;
					const bool had =
						held != nullptr &&
						std::find(held->Numbers.begin(), held->Numbers.end(), number) != held->Numbers.end();
					if (!had) {
						auto [ground, fresh] = grounds.try_emplace(number);
						if (fresh) ground->second = GroundOf(store, number);
						if (!authority.Delivered(viewer.Client, ground->second.Still, WHERE) ||
							!authority.Delivered(
								viewer.Client, ground->second.Moved, std::span(WHERE).first(2)
							))
							continue;
					}
					float nearest = 0.0f;
					if (const auto *rig = store.Get<engine::scene::Character>(
							engine::scene::CharacterOf(store, viewer.Player)
						))
						if (const auto *placed = store.Get<engine::scene::Transform>(rig->Root))
							nearest = region->Volume.DistanceTo(placed->Frame.Position);
					open.emplace_back(nearest, number);
				}
			// The nearest ones, when there are more than a row holds.
			std::sort(open.begin(), open.end());
			if (open.size() > MAXIMUM_REGION_PASSES) open.resize(MAXIMUM_REGION_PASSES);
			RegionPasses passes;
			for (size_t at = 0; at < open.size(); at++)
				passes.Numbers[at] = open[at].second;
			std::sort(
				passes.Numbers.begin(), passes.Numbers.begin() + static_cast<std::ptrdiff_t>(open.size())
			);
			if (held == nullptr || *held != passes) store.Set(viewer.Player, passes);
		}
	}
}
