#include "CellInterest.hpp"

#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Teams.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/streaming/PortalInterest.hpp>
#include <engine/scene/streaming/StreamingLeases.hpp>

#include <algorithm>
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
		const engine::world::CellGrid grid = engine::scene::StreamingGridOf(store);
		engine::scene::CollectStreamedSubtrees(store, Subtrees);
		std::vector<SpatialGroup> groups;
		std::vector<SpatialRow> rows;
		groups.reserve(Subtrees.size());
		Movers.clear();
		for (const engine::scene::StreamedSubtree &subtree : Subtrees) {
			const auto home = grid.CoordinateOf(subtree.Pivot);
			// Somewhere no cell is has no range to be in, so everybody has it.
			if (!home) continue;
			SpatialGroup group{*home, {*home, *home}, subtree.Withheld};
			if (subtree.Coverage && subtree.Coverage->Contains(*home)) group.Reach = *subtree.Coverage;
			const auto index = static_cast<uint32_t>(groups.size());
			groups.push_back(group);
			rows.push_back({subtree.Root.Id, index});
			store.EachDescendant(subtree.Root, [&](Entity below) { rows.push_back({below.Id, index}); });
			if (subtree.Lead == NULL_ENTITY) continue;
			const Vector3 at = store.Get<engine::scene::Transform>(subtree.Lead)->Frame.Position;
			Movers.emplace(subtree.Lead.Id, Mover{index, subtree.Pivot - at});
		}
		std::sort(rows.begin(), rows.end(), [](const SpatialRow &left, const SpatialRow &right) {
			return left.Entity < right.Entity;
		});
		Spatial.Regroup(grid, std::move(groups), std::move(rows));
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
		if (now != Taken) {
			Regroup(store);
			TransformVersion = store.ComponentChangeVersion<engine::scene::Transform>();
			Taken = now;
		} else {
			FollowMoves(store);
		}

		engine::scene::PortalClosure portals;
		for (const CellViewer &viewer : viewers) {
			Standing &standing = Bodies[viewer.Client.Index];
			if (standing.Generation != viewer.Client.Generation) standing = {viewer.Client.Generation, {}};
			Sources.clear();
			engine::scene::AppendCharacterInterest(store, Settings, viewer.Player, Sources, &portals);
			if (!Sources.empty()) {
				standing.Body = Sources;
				// A body that is gone has stopped moving.
				for (engine::world::InterestSource &source : standing.Body)
					source.Velocity = {};
			} else if (!standing.Body.empty()) {
				Sources = standing.Body;
			} else {
				// Nobody has seen this player yet, so the world around the spawn
				// is what it will need first.
				engine::world::InterestSource spawn;
				spawn.Name = store.InstanceNameOf(viewer.Player);
				spawn.Kind = engine::world::InterestKind::Character;
				spawn.Needs = engine::world::CellNeed::Replication;
				spawn.Class = engine::world::CellPriority::JoinCritical;
				spawn.Position = engine::scene::FindSpawn(store, viewer.Player).Position;
				spawn.NearRange = Settings.NearRange;
				spawn.EnterRange = Settings.StreamingRange;
				spawn.LeaveRange = Settings.LeaveRange;
				Sources.push_back(spawn);
			}
			engine::scene::AppendLeaseInterest(store, viewer.Player, false, Sources);
			engine::scene::AppendLeaseInterest(store, NULL_ENTITY, false, Sources);
			Spatial.Observe(viewer.Client, Sources, viewer.Behind);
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
		Spatial.Observe(VISITOR, Sources, false);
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
}
