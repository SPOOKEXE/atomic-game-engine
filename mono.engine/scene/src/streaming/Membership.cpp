#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/streaming/StreamingRegions.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <algorithm>
#include <cmath>
#include <map>

namespace engine::scene {

	namespace {
		using world::CellCoordinate;
		using world::CellSpan;

		bool StreamingFinite(const core::Vector3 &value) {
			return std::isfinite(value.X) && std::isfinite(value.Y) && std::isfinite(value.Z);
		}

		// The world box of one placed instance. A region is a place and no thing.
		std::optional<core::AABB> PlacedBounds(const ecs::Store &store, ecs::Entity instance) {
			const Transform *placed = store.Get<Transform>(instance);
			const Bounds *size = store.Get<Bounds>(instance);
			if (placed == nullptr || size == nullptr || store.Has<StreamingRegion>(instance))
				return std::nullopt;
			const core::CFrame &frame = placed->Frame;
			const core::Vector3 right = frame.VectorToWorldSpace({size->HalfExtent.X, 0.0f, 0.0f});
			const core::Vector3 up = frame.VectorToWorldSpace({0.0f, size->HalfExtent.Y, 0.0f});
			const core::Vector3 back = frame.VectorToWorldSpace({0.0f, 0.0f, size->HalfExtent.Z});
			const core::Vector3 half{
				std::abs(right.X) + std::abs(up.X) + std::abs(back.X),
				std::abs(right.Y) + std::abs(up.Y) + std::abs(back.Y),
				std::abs(right.Z) + std::abs(up.Z) + std::abs(back.Z)
			};
			if (!StreamingFinite(frame.Position) || !StreamingFinite(half)) return std::nullopt;
			return core::AABB::FromCentre(frame.Position, half);
		}

		StreamingMode ModeOf(const ecs::Store &store, ecs::Entity instance) {
			const auto *row = store.Get<StreamingOverride>(instance);
			return row == nullptr ? StreamingMode::Automatic : row->Mode;
		}

		// A character is live gameplay, whoever drives it.
		bool IsCharacterModel(const ecs::Store &store, ecs::Entity instance) {
			if (store.Has<Character>(instance) || store.Has<Humanoid>(instance)) return true;
			bool found = false;
			store.EachChild(instance, [&](ecs::Entity child) {
				found = found || store.Has<Humanoid>(child);
			});
			return found;
		}
	}

	StreamPlace StreamPlaceOf(const ecs::Store &store, ecs::Entity instance) {
		static const ecs::ClassId placedClass = ecs::Classes::Find(core::Name("PVInstance"));
		static const ecs::ClassId folderClass = ecs::Classes::Find(core::Name("Folder"));
		static const ecs::ClassId cameraClass = ecs::Classes::Find(core::Name("Camera"));
		static const ecs::ClassId terrainClass = ecs::Classes::Find(core::Name("Terrain"));
		const StreamingMode mode = ModeOf(store, instance);
		if (mode == StreamingMode::AlwaysLoaded || store.Has<ecs::ClientLocal>(instance) ||
			ecs::Classes::Describe(store.ClassOf(instance)).RuntimeLocal ||
			store.IsA(instance, cameraClass) || store.IsA(instance, terrainClass))
			return StreamPlace::Outside;
		if (mode == StreamingMode::Children || store.IsA(instance, folderClass) ||
			store.Has<StreamingRegion>(instance))
			return StreamPlace::Holder;
		return store.IsA(instance, placedClass) ? StreamPlace::Root : StreamPlace::Outside;
	}

	namespace {
		ecs::Entity StreamedWorkspaceOf(const ecs::Store &store) {
			static const ecs::ClassId workspaceClass = ecs::Classes::Find(core::Name("Workspace"));
			return ServiceOf(store, workspaceClass);
		}

		// Calls `body` for each subtree root that may have a home cell, in tree
		// order, and for characters, which have a place and never a home.
		template <class Body> void EachStreamableRoot(const ecs::Store &store, Body &&body) {
			const ecs::Entity workspace = StreamedWorkspaceOf(store);
			if (workspace == ecs::NULL_ENTITY) return;

			std::vector<ecs::Entity> open{workspace};
			std::vector<ecs::Entity> children;
			while (!open.empty()) {
				const ecs::Entity parent = open.back();
				open.pop_back();
				children.clear();
				store.EachChild(parent, [&](ecs::Entity child) { children.push_back(child); });
				// Containers go on the stack backwards, so they come off in tree
				// order.
				const size_t first = open.size();
				for (const ecs::Entity child : children) {
					const StreamPlace place = StreamPlaceOf(store, child);
					if (place == StreamPlace::Holder) open.push_back(child);
					if (place == StreamPlace::Root) body(child);
				}
				std::reverse(open.begin() + static_cast<std::ptrdiff_t>(first), open.end());
			}
		}

		struct Placement {
			ecs::Entity Root;
			CellCoordinate Home;
			CellSpan Span;
		};

		// What every subtree root should carry. Roots without a cell are counted
		// and left out.
		std::vector<Placement>
		PlaceRoots(const ecs::Store &store, const world::CellSpace &space, CellAssignment &report) {
			const world::CellGrid &grid = space.Grid();
			std::vector<Placement> placements;
			EachStreamableRoot(store, [&](ecs::Entity root) {
				if (IsCharacterModel(store, root)) return;
				const std::optional<CellCoordinate> home = space.OwnerOf(StreamingPivotOf(store, root));
				if (!home) {
					report.Unplaced++;
					return;
				}
				// A group has what is in it whole, however far that sticks out.
				if (world::IsGroup(*home)) {
					placements.push_back({root, *home, {*home, *home}});
					return;
				}
				CellSpan span{*home, *home};
				if (const std::optional<core::AABB> bounds = SubtreeBoundsOf(store, root)) {
					const std::optional<CellSpan> touched = grid.SpanOf(*bounds);
					if (!touched) {
						report.Unplaced++;
						return;
					}
					span.Minimum = {
						std::min(home->X, touched->Minimum.X),
						std::min(home->Y, touched->Minimum.Y),
						std::min(home->Z, touched->Minimum.Z)
					};
					span.Maximum = {
						std::max(home->X, touched->Maximum.X),
						std::max(home->Y, touched->Maximum.Y),
						std::max(home->Z, touched->Maximum.Z)
					};
				}
				// Something that covers a whole region of cells is not scenery
				// in one of them.
				if (span.Count() > world::cell_limits::COVERAGE_CELLS) {
					report.Unplaced++;
					return;
				}
				placements.push_back({root, *home, span});
			});
			return placements;
		}

		// Writes only what differs, so a repeated pass over an unchanged world
		// moves no version.
		void
		WriteMembership(ecs::Store &store, const std::vector<Placement> &placements, CellAssignment &report) {
			std::vector<ecs::Entity> kept;
			kept.reserve(placements.size());
			for (const Placement &placement : placements)
				kept.push_back(placement.Root);
			const auto byId = [](ecs::Entity left, ecs::Entity right) { return left.Id < right.Id; };
			std::sort(kept.begin(), kept.end(), byId);

			std::vector<ecs::Entity> stale;
			store.Each<const CellMember>([&](ecs::Entity entity, const CellMember &) {
				if (!std::binary_search(kept.begin(), kept.end(), entity, byId)) stale.push_back(entity);
			});
			for (const ecs::Entity entity : stale) {
				store.Remove<CellMember>(entity);
				if (store.Has<CellCoverage>(entity)) store.Remove<CellCoverage>(entity);
			}

			for (const Placement &placement : placements) {
				report.Members++;
				const CellMember member{placement.Home};
				const CellMember *now = store.Get<CellMember>(placement.Root);
				if (now == nullptr || *now != member) store.Set(placement.Root, member);
				const bool covers = placement.Span != CellSpan{placement.Home, placement.Home};
				const CellCoverage *coverage = store.Get<CellCoverage>(placement.Root);
				if (covers) {
					report.Covering++;
					const CellCoverage wanted{placement.Span};
					if (coverage == nullptr || *coverage != wanted) store.Set(placement.Root, wanted);
				} else if (coverage != nullptr) {
					store.Remove<CellCoverage>(placement.Root);
				}
			}
		}
	}

	core::Vector3 StreamingPivotOf(const ecs::Store &store, ecs::Entity root) {
		// A model nobody placed still sits at zero, which is not where its
		// parts are: the world's zero, or the origin's when it was made after
		// the origin moved.
		const Transform *placed = store.Get<Transform>(root);
		const bool sized = store.Has<Bounds>(root);
		if (placed != nullptr &&
			(sized || (placed->Frame.Position != core::Vector3{} &&
					   placed->Frame.Position != world::LocalPositionOf(store, world::WorldPoint{}))))
			return PivotOf(store, root).Position;
		const std::optional<core::AABB> bounds = SubtreeBoundsOf(store, root);
		return bounds ? bounds->Centre() : core::Vector3{};
	}

	std::optional<core::AABB> SubtreeBoundsOf(const ecs::Store &store, ecs::Entity root) {
		std::optional<core::AABB> all = PlacedBounds(store, root);
		store.EachDescendant(root, [&](ecs::Entity below) {
			if (const std::optional<core::AABB> one = PlacedBounds(store, below))
				all = all ? all->Union(*one) : *one;
		});
		return all;
	}

	CellAssignment AssignCells(ecs::Store &store) {
		ENGINE_PROFILE_CAT("scene.AssignCells", core::ProfileCategory::ECS);
		ENGINE_DELTA("scene.cells.roots.assign");
		CellAssignment report;
		(void)NumberRegions(store);
		WriteMembership(store, PlaceRoots(store, StreamingSpaceOf(store), report), report);
		return report;
	}

	bool IsUntouchedCell(const StreamingCellDeclaration &cell) {
		return cell.Policy == world::CellPolicy::Streamed &&
			   cell.Simulation == world::CellSimulation::Automatic && cell.PriorityBias == 0.0f &&
			   cell.Placeholder == ecs::NULL_ENTITY;
	}

	ecs::Entity
	DeclareCell(ecs::Store &store, const CellCoordinate &coordinate, std::optional<CellSpan> reach) {
		const ecs::Entity service = WorldStreamingServiceOf(store);
		if (service == ecs::NULL_ENTITY) return ecs::NULL_ENTITY;
		const std::string name = world::IsGroup(coordinate)
									 ? "Group " + std::to_string(coordinate.Y)
									 : "Cell " + std::to_string(coordinate.X) + " " +
										   std::to_string(coordinate.Y) + " " + std::to_string(coordinate.Z);
		const ecs::Entity row = store.CreateInstance(StreamingCellClass(), name);
		StreamingCellDeclaration cell;
		cell.Coordinate = coordinate;
		cell.Reach = reach.value_or(CellSpan{coordinate, coordinate});
		store.Set(row, cell);
		(void)store.SetParent(row, service);
		return row;
	}

	CellAssignment DeclareCells(ecs::Store &store) {
		ENGINE_PROFILE_CAT("scene.DeclareCells", core::ProfileCategory::ECS);
		CellAssignment report;
		(void)NumberRegions(store);
		const world::CellSpace space = StreamingSpaceOf(store);
		std::vector<Placement> placements = PlaceRoots(store, space, report);
		const ecs::Entity service = WorldStreamingServiceOf(store);
		if (service == ecs::NULL_ENTITY) {
			WriteMembership(store, placements, report);
			return report;
		}

		std::map<CellCoordinate, CellSpan> occupied;
		// A group is declared with nothing in it yet, because a running world puts
		// things in it.
		for (const world::CellGroup &group : space.Groups())
			occupied.try_emplace(
				world::GroupCell(group.Number),
				CellSpan{world::GroupCell(group.Number), world::GroupCell(group.Number)}
			);
		for (const Placement &placement : placements) {
			const auto [entry, fresh] = occupied.try_emplace(placement.Home, placement.Span);
			if (fresh) continue;
			CellSpan &reach = entry->second;
			reach.Minimum = {
				std::min(reach.Minimum.X, placement.Span.Minimum.X),
				std::min(reach.Minimum.Y, placement.Span.Minimum.Y),
				std::min(reach.Minimum.Z, placement.Span.Minimum.Z)
			};
			reach.Maximum = {
				std::max(reach.Maximum.X, placement.Span.Maximum.X),
				std::max(reach.Maximum.Y, placement.Span.Maximum.Y),
				std::max(reach.Maximum.Z, placement.Span.Maximum.Z)
			};
		}

		std::vector<ecs::Entity> rows;
		store.EachChild(service, [&](ecs::Entity child) {
			if (store.Has<StreamingCellDeclaration>(child)) rows.push_back(child);
		});
		size_t declared = 0;
		for (const ecs::Entity row : rows) {
			const StreamingCellDeclaration cell = *store.Get<StreamingCellDeclaration>(row);
			const auto found = occupied.find(cell.Coordinate);
			if (found == occupied.end()) {
				// A cell an author has touched keeps its settings while it is
				// empty.
				if (IsUntouchedCell(cell) && store.DestroyAuthored(row))
					report.Removed++;
				else
					declared++;
				continue;
			}
			declared++;
			if (cell.Reach != found->second) {
				StreamingCellDeclaration updated = cell;
				updated.Reach = found->second;
				store.Set(row, updated);
			}
			occupied.erase(found);
		}

		for (const auto &[coordinate, reach] : occupied) {
			if (declared >= world::cell_limits::CELLS_PER_WORLD) {
				// No cell, so the subtree is not streamed and stays loaded.
				std::erase_if(placements, [&](const Placement &placement) {
					return placement.Home == coordinate;
				});
				report.Refused++;
				continue;
			}
			(void)DeclareCell(store, coordinate, reach);
			declared++;
			report.Declared++;
		}
		WriteMembership(store, placements, report);
		return report;
	}

	void EachStreamedRoot(const ecs::Store &store, const std::function<void(ecs::Entity)> &body) {
		EachStreamableRoot(store, body);
	}

	bool IsStreamingException(const StreamingSettings &settings, const StreamingCellDeclaration &cell) {
		return cell.Policy == world::CellPolicy::AlwaysLoaded ||
			   (cell.Policy == world::CellPolicy::PresentationOnly && settings.SceneryFromBundles &&
				cell.IsBaked());
	}

	StreamingExceptions StreamingExceptionsOf(const ecs::Store &store) {
		const StreamingSettings settings = StreamingSettingsOf(store);
		StreamingExceptions exceptions;
		if (const ecs::Entity service = WorldStreamingServiceOf(store); service != ecs::NULL_ENTITY) {
			store.EachChild(service, [&](ecs::Entity row) {
				const auto *cell = store.Get<StreamingCellDeclaration>(row);
				if (cell != nullptr && IsStreamingException(settings, *cell))
					exceptions.emplace(cell->Coordinate, cell->Policy);
			});
		}
		return exceptions;
	}

	std::optional<StreamedSubtree>
	StreamedSubtreeAt(const ecs::Store &store, ecs::Entity root, const StreamingExceptions &exceptions) {
		StreamedSubtree subtree;
		subtree.Root = root;
		const bool character = IsCharacterModel(store, root);
		if (const auto *member = store.Get<CellMember>(root); member != nullptr && !character) {
			const auto found = exceptions.find(member->Home);
			if (found != exceptions.end() && found->second == world::CellPolicy::AlwaysLoaded)
				return std::nullopt;
			subtree.Withheld = found != exceptions.end();
			if (const auto *coverage = store.Get<CellCoverage>(root)) subtree.Coverage = coverage->Span;
		}
		if (const auto *rig = store.Get<Character>(root); rig != nullptr && store.Has<Transform>(rig->Root)) {
			subtree.Lead = rig->Root;
		} else if (store.Has<Bounds>(root) && store.Has<Transform>(root)) {
			subtree.Lead = root;
		} else {
			store.EachDescendant(root, [&](ecs::Entity below) {
				if (subtree.Lead == ecs::NULL_ENTITY && store.Has<Bounds>(below) &&
					store.Has<Transform>(below))
					subtree.Lead = below;
			});
		}
		subtree.Pivot = character && subtree.Lead != ecs::NULL_ENTITY
							? store.Get<Transform>(subtree.Lead)->Frame.Position
							: StreamingPivotOf(store, root);
		return subtree;
	}

	void CollectStreamedSubtrees(const ecs::Store &store, std::vector<StreamedSubtree> &out) {
		out.clear();
		const StreamingExceptions exceptions = StreamingExceptionsOf(store);
		EachStreamableRoot(store, [&](ecs::Entity root) {
			if (const auto subtree = StreamedSubtreeAt(store, root, exceptions)) out.push_back(*subtree);
		});
	}

	ecs::Entity CellRootOf(const ecs::Store &store, ecs::Entity instance) {
		for (ecs::Entity at = instance; at != ecs::NULL_ENTITY; at = store.ParentOf(at))
			if (store.Has<CellMember>(at)) return at;
		return ecs::NULL_ENTITY;
	}

	ecs::Entity StreamedRootOf(const ecs::Store &store, ecs::Entity instance) {
		const ecs::Entity workspace = StreamedWorkspaceOf(store);
		if (workspace == ecs::NULL_ENTITY) return ecs::NULL_ENTITY;
		std::vector<ecs::Entity> chain;
		ecs::Entity at = instance;
		for (; at != ecs::NULL_ENTITY && at != workspace; at = store.ParentOf(at))
			chain.push_back(at);
		if (at != workspace) return ecs::NULL_ENTITY;
		for (auto link = chain.rbegin(); link != chain.rend(); ++link) {
			const StreamPlace place = StreamPlaceOf(store, *link);
			if (place == StreamPlace::Root) return *link;
			if (place == StreamPlace::Outside) return ecs::NULL_ENTITY;
		}
		return ecs::NULL_ENTITY;
	}

	bool IsSceneryOnly(const ecs::Store &store, ecs::Entity root) {
		const ecs::ClassId source = ecs::Classes::Find(core::Name("LuaSourceContainer"));
		const auto scenery = [&](ecs::Entity instance) {
			if (source.IsValid() && store.IsA(instance, source)) return false;
			if (store.Has<Constraint>(instance) || store.Has<Humanoid>(instance)) return false;
			if (store.Has<Simulated>(instance) || store.Has<Motion>(instance)) return false;
			const Collider *collider = store.Get<Collider>(instance);
			return collider == nullptr ||
				   (collider->Trigger && !collider->CanQuery && collider->TouchDisabled);
		};
		if (!scenery(root)) return false;
		bool only = true;
		store.EachDescendant(root, [&](ecs::Entity below) { only = only && scenery(below); });
		return only;
	}
}
