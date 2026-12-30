#include "CellInterest.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/MembershipJournal.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/replication/Authority.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/streaming/PortalInterest.hpp>
#include <engine/scene/streaming/ShardPassenger.hpp>
#include <engine/scene/streaming/StreamingLeases.hpp>

#include <algorithm>
#include <array>
#include <limits>
#include <utility>

namespace server {

	using engine::core::Vector3;
	using engine::ecs::Entity;
	using engine::ecs::NULL_ENTITY;
	using engine::ecs::Store;
	using engine::replication::SpatialGroup;
	using engine::replication::SpatialRow;

	namespace {
		// Sent to everybody, as what stands where no cell is.
		constexpr engine::world::CellCoordinate NO_CELL{
			std::numeric_limits<int32_t>::max(),
			std::numeric_limits<int32_t>::max(),
			std::numeric_limits<int32_t>::max()
		};
	}

	uint32_t CellInterest::GroupFor(Entity root) {
		const auto joined = Spatial.GroupOf(root);
		if (joined && *joined < Subtrees.size() && Subtrees[*joined].Root == root) return *joined;
		uint32_t group = static_cast<uint32_t>(Subtrees.size());
		if (FreeSubtrees.empty()) {
			Subtrees.emplace_back();
		} else {
			group = FreeSubtrees.back();
			FreeSubtrees.pop_back();
		}
		Subtrees[group] = {.Root = root};
		return group;
	}

	void CellInterest::Touch(uint32_t group) {
		if (group >= Subtrees.size() || Subtrees[group].Touched) return;
		Subtrees[group].Touched = true;
		Touched.push_back(group);
	}

	void CellInterest::Retire(uint32_t group) {
		Subtree &subtree = Subtrees[group];
		if (subtree.Lead != NULL_ENTITY) Movers.erase(subtree.Lead.Id);
		// It may still be in `Touched`, where a group without a root is passed over.
		subtree = {};
		Spatial.Drop(group);
		FreeSubtrees.push_back(group);
	}

	SpatialGroup CellInterest::Place(const Store &store, uint32_t group) {
		Subtree &subtree = Subtrees[group];
		if (subtree.Lead != NULL_ENTITY) Movers.erase(subtree.Lead.Id);
		subtree.Lead = NULL_ENTITY;
		const auto found = engine::scene::StreamedSubtreeAt(store, subtree.Root, Exceptions);
		if (!found) return {NO_CELL, {}, false};
		subtree.Pivot = found->Pivot;
		if (found->Lead != NULL_ENTITY) {
			subtree.Lead = found->Lead;
			subtree.Offset = found->Pivot - store.Get<engine::scene::Transform>(found->Lead)->Frame.Position;
			Movers.insert_or_assign(found->Lead.Id, group);
		}
		// Somewhere no cell is has no range to be in, so everybody has it.
		const auto home = Space.OwnerOf(found->Pivot);
		if (!home) return {NO_CELL, {}, found->Withheld};
		SpatialGroup placed{*home, {*home, *home}, found->Withheld};
		if (found->Coverage && found->Coverage->Contains(*home)) placed.Reach = *found->Coverage;
		return placed;
	}

	template <class Put>
	void CellInterest::Settle(const Store &store, Entity instance, uint32_t parent, Put &&put) {
		std::vector<std::pair<Entity, uint32_t>> open{{instance, parent}};
		while (!open.empty()) {
			const auto [at, above] = open.back();
			open.pop_back();
			uint32_t now = above;
			if (above == HOLDER) {
				switch (engine::scene::StreamPlaceOf(store, at)) {
				case engine::scene::StreamPlace::Root:
					now = GroupFor(at);
					break;
				case engine::scene::StreamPlace::Holder:
					now = HOLDER;
					break;
				case engine::scene::StreamPlace::Outside:
					now = OUTSIDE;
					break;
				}
			}
			if (put(at, now)) store.EachChild(at, [&, now](Entity child) { open.emplace_back(child, now); });
		}
	}

	void CellInterest::Regroup(const Store &store) {
		ENGINE_PROFILE_CAT("Server::GroupCells", engine::core::ProfileCategory::Network);
		ENGINE_DELTA("server.cells.rows.group");
		Space = Regions.Space;
		Exceptions = engine::scene::StreamingExceptionsOf(store);
		Subtrees.clear();
		FreeSubtrees.clear();
		Touched.clear();
		Movers.clear();
		Spatial.Regroup(Space, {}, {});
		std::vector<SpatialRow> rows;
		if (Taken.Workspace != NULL_ENTITY) {
			rows.push_back({Taken.Workspace.Id, HOLDER});
			store.EachChild(Taken.Workspace, [&](Entity child) {
				Settle(store, child, HOLDER, [&](Entity at, uint32_t group) {
					rows.push_back({at.Id, group});
					return true;
				});
			});
		}
		std::vector<SpatialGroup> groups(Subtrees.size());
		for (uint32_t group = 0; group < groups.size(); group++)
			groups[group] = Place(store, group);
		Spatial.Regroup(Space, std::move(groups), std::move(rows));
	}

	void CellInterest::FollowTree(Store &store) {
		ENGINE_PROFILE_CAT("Server::FollowTree", engine::core::ProfileCategory::Network);
		if (!Changed.empty()) ENGINE_DELTA("server.cells.tree.follow");
		for (const Entity instance : Changed) {
			if (instance == Taken.Workspace) continue;
			const auto before = Spatial.GroupOf(instance);
			const auto leave = [&](uint32_t group) {
				if (group >= Subtrees.size()) return;
				if (Subtrees[group].Root == instance)
					Retire(group);
				else
					Touch(group);
			};
			if (!store.Alive(instance)) {
				if (before) leave(*before);
				Spatial.Leave(instance);
				continue;
			}
			const auto above = Spatial.GroupOf(store.ParentOf(instance));
			if (!above) {
				// Not in Workspace, and neither is anything in it. A parent that
				// has yet to be looked at brings it back.
				if (!before) continue;
				leave(*before);
				Spatial.Leave(instance);
				store.EachDescendant(instance, [&](Entity below) { Spatial.Leave(below); });
				continue;
			}
			Settle(store, instance, *above, [&](Entity at, uint32_t group) {
				const auto was = Spatial.GroupOf(at);
				Touch(group);
				if (was == group) return false;
				if (was && *was < Subtrees.size()) {
					if (Subtrees[*was].Root == at)
						Retire(*was);
					else
						Touch(*was);
				}
				Spatial.Join(at, group);
				return true;
			});
		}
		Changed.clear();

		// A region that came, went or moved takes what stands in it from the cells
		// around it.
		if (!(Space == Regions.Space)) {
			Space = Regions.Space;
			Spatial.Respace(Space);
			for (uint32_t group = 0; group < Subtrees.size(); group++) {
				const Subtree &subtree = Subtrees[group];
				if (subtree.Root == NULL_ENTITY) continue;
				const auto *placed =
					subtree.Lead == NULL_ENTITY ? nullptr : store.Get<engine::scene::Transform>(subtree.Lead);
				const auto home = Space.OwnerOf(
					placed == nullptr ? subtree.Pivot : placed->Frame.Position + subtree.Offset
				);
				const auto is = Spatial.HomeOf(group);
				const auto to = home.value_or(NO_CELL);
				if (to != is && (engine::world::IsGroup(to) || engine::world::IsGroup(is))) Touch(group);
			}
		}

		for (const uint32_t group : Touched) {
			Subtrees[group].Touched = false;
			if (Subtrees[group].Root != NULL_ENTITY) Spatial.Put(group, Place(store, group));
		}
		Touched.clear();
	}

	void CellInterest::FollowMoves(const Store &store) {
		using engine::scene::Transform;
		const uint64_t version = store.ComponentChangeVersion<Transform>();
		if (version != 0 && version == TransformVersion) return;
		const auto follow = [&](Entity lead, uint32_t group) {
			if (const Transform *placed = store.Get<Transform>(lead))
				Spatial.Move(group, placed->Frame.Position + Subtrees[group].Offset);
		};
		// The list of what moved since the last clear is enough only when nothing
		// was cleared unseen.
		if (version != 0 && store.ComponentClearedChangeVersion<Transform>() <= TransformVersion) {
			for (const Entity moved : store.ChangedEntitiesOf<Transform>())
				if (const auto found = Movers.find(moved.Id); found != Movers.end())
					follow(moved, found->second);
		} else {
			for (const auto &[lead, group] : Movers)
				follow(Entity{lead}, group);
		}
		TransformVersion = version;
	}

	bool CellInterest::TakeChanges(Store &store) {
		using namespace engine::ecs;
		using namespace engine::scene;
		// What says which instance is under which, and which of them is the root
		// of something.
		static const std::array SUBJECTS{
			Components::Of<Hierarchy>(),
			Components::Of<CellMember>(),
			Components::Of<CellCoverage>(),
			Components::Of<StreamingOverride>(),
			Components::Of<StreamingRegion>(),
			Components::Of<ClientLocal>(),
			Components::Of<Character>(),
			Components::Of<Humanoid>(),
			Components::Of<Bounds>(),
		};
		static const std::array WRITTEN{
			Components::Of<Hierarchy>(),
			Components::Of<CellMember>(),
			Components::Of<CellCoverage>(),
			Components::Of<StreamingOverride>(),
			Components::Of<Character>(),
		};
		store.Observe<Hierarchy>();
		store.Observe<CellMember>();
		store.Observe<CellCoverage>();
		store.Observe<StreamingOverride>();
		store.Observe<Character>();
		const bool listed =
			TakeMembership(store, engine::core::Name("server.cells"), SUBJECTS, Changed, WRITTEN);
		const auto add = [&](std::span<const Entity> written) {
			Changed.insert(Changed.end(), written.begin(), written.end());
		};
		add(store.ChangedEntitiesOf<Hierarchy>());
		add(store.ChangedEntitiesOf<CellMember>());
		add(store.ChangedEntitiesOf<CellCoverage>());
		add(store.ChangedEntitiesOf<StreamingOverride>());
		add(store.ChangedEntitiesOf<Character>());
		return listed;
	}

	void CellInterest::Prepare(Store &store, std::span<const CellViewer> viewers, uint64_t tick) {
		Settings = engine::scene::StreamingSettingsOf(store);
		Streaming = Settings.Enabled;
		if (!Streaming) {
			Taken = {};
			return;
		}
		ENGINE_PROFILE_CAT("Server::PrepareCells", engine::core::ProfileCategory::Network);
		ENGINE_DELTA("server.cells.viewers.observe");
		const uint32_t refused = Regions.Refused;
		Regions = engine::scene::StreamingRegionsOf(store);
		if (Regions.Refused > refused)
			ENGINE_WARN(
				"streaming: {} regions do nothing: a world has {} at most, and one inside something that "
				"streams itself does not count",
				Regions.Refused,
				engine::world::cell_limits::REGIONS
			);
		const Key now{
			.Identity = store.Identity(),
			.Declarations = engine::scene::StreamingDeclarationVersion(store),
			.Workspace = engine::scene::WorkspaceOf(store),
			.Grid = Regions.Space.Grid(),
		};
		const bool listed = TakeChanges(store);
		if (!listed || now != Taken) {
			Taken = now;
			Changed.clear();
			Regroup(store);
			TransformVersion = store.ComponentChangeVersion<engine::scene::Transform>();
		} else {
			FollowTree(store);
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
		for (uint32_t group = 0; group < Subtrees.size(); group++) {
			const Entity root = Subtrees[group].Root;
			if (root == NULL_ENTITY || Spatial.HomeOf(group) != engine::world::GroupCell(number) ||
				Spatial.IsWithheld(group) || store.Has<engine::scene::Character>(root))
				continue;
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
			if (!engine::scene::IsHere(store, viewer.Player)) continue;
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
