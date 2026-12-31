#include "presentation/PresentationSourceDamage.hpp"

#include "presentation/PresentationSourceDamageTable.hpp"
#include "presentation/PresentationSourceRows.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Name.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/MembershipJournal.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/cameras/Visibility.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/lod/InheritedLod.hpp>
#include <engine/scene/meshes/Skinning.hpp>

#include <algorithm>
#include <iterator>
#include <span>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace engine::render {

	namespace {
		// Re-resolves the rows under every instance whose parent differs from the
		// one its rows were resolved against, and bumps the row revision when any
		// row's LOD state changed.
		void ResolveMovedLodRows(ecs::Store &store, DrawList &drawList) {
			std::unordered_map<uint64_t, uint64_t> &parents = drawList.LodResolvedParents;
			std::vector<ecs::Entity> moved;
			store.EachChanged<const ecs::Hierarchy>([&](ecs::Entity entity, const ecs::Hierarchy &) {
				const auto recorded = parents.find(entity.Id);
				if (recorded == parents.end()) return;
				if (!store.Alive(entity)) {
					parents.erase(recorded);
					return;
				}
				if (recorded->second != store.ParentOf(entity).Id) moved.push_back(entity);
			});
			if (moved.empty()) return;

			const size_t rows = std::min(drawList.BaseInstanceCount, drawList.Instances.size());
			std::unordered_map<uint64_t, size_t> rowOf;
			rowOf.reserve(rows);
			for (size_t row = 0; row < rows; ++row) {
				rowOf.emplace(drawList.Instances[row].Source, row);
			}
			bool changed = false;
			const auto resolve = [&](ecs::Entity entity) {
				const auto found = rowOf.find(entity.Id);
				if (found == rowOf.end()) return;
				scene::DrawInstance &row = drawList.Instances[found->second];
				const uint64_t before = scene::SignatureOf(std::span(&row, 1));
				PresentationSource::ApplyOptionalRenderState(store, entity, row);
				changed |= scene::SignatureOf(std::span(&row, 1)) != before;
			};
			for (const ecs::Entity entity : moved) {
				resolve(entity);
				store.EachDescendant(entity, resolve);
				PresentationSource::RecordLodAncestry(store, entity, parents);
			}
			if (changed) drawList.RowsRevision = NextDrawRowsRevision();
		}

		// The components of the sources that `wanted` accepts.
		std::vector<ecs::ComponentId> SourcesOf(auto wanted) {
			std::vector<ecs::ComponentId> found;
			const auto add = [&]<class Source>(const Source &) {
				if (wanted(Source::Damage, Source::Change))
					found.push_back(ecs::Components::Of<typename Source::ComponentType>());
			};
			std::apply(
				[&](const auto &...source) { (add(source), ...); },
				presentation_source_damage_detail::SOURCE_TABLE
			);
			return found;
		}

		// The components whose writes make single rows again, for the journal that
		// keeps the writes a tick clears before a picture is made.
		std::span<const ecs::ComponentId> RowSources() {
			using namespace presentation_source_damage_detail;
			static const std::vector<ecs::ComponentId> ids =
				SourcesOf([](DamageClass damage, ChangePolicy) { return damage == DamageClass::Rows; });
			return ids;
		}

		// The components whose coming and going matters on drawn things alone, for the
		// journal that names the things.
		std::span<const ecs::ComponentId> JoinedSources() {
			using namespace presentation_source_damage_detail;
			static const std::vector<ecs::ComponentId> ids = SourcesOf([](DamageClass, ChangePolicy change) {
				return change == ChangePolicy::ChangedRows;
			});
			return ids;
		}

		// The components that everything below their holder takes over.
		std::span<const ecs::ComponentId> InheritedSources() {
			using namespace presentation_source_damage_detail;
			static const std::vector<ecs::ComponentId> ids =
				SourcesOf([](DamageClass damage, ChangePolicy) { return damage == DamageClass::Below; });
			return ids;
		}

		// Adds the drawables that are, or stand below, a thing whose LOD or hide components
		// were written, came or went.
		//
		// @return False when that cannot be told, or when they are too many to be looked up.
		bool AddInheriting(
			ecs::Store &store, const DrawList &drawList, auto &&drawable, std::vector<ecs::Entity> &rows
		) {
			static const core::Name READER("render.DrawInherited");
			std::vector<ecs::Entity> holders;
			if (!ecs::TakeMembership(store, READER, InheritedSources(), holders, InheritedSources()))
				return false;
			// Nobody has kept whose parent is whose for the first of them.
			if (drawList.LodResolvedParents.empty() && scene::AnyInheritedLod(store)) return false;
			const auto addWritten = [&]<class Source>(const Source &) {
				if constexpr (Source::Damage == presentation_source_damage_detail::DamageClass::Below) {
					const auto written = store.ChangedEntitiesOf<typename Source::ComponentType>();
					holders.insert(holders.end(), written.begin(), written.end());
				}
			};
			std::apply(
				[&](const auto &...source) { (addWritten(source), ...); },
				presentation_source_damage_detail::SOURCE_TABLE
			);
			std::ranges::sort(holders, {}, &ecs::Entity::Id);
			const auto repeated = std::ranges::unique(holders, {}, &ecs::Entity::Id);
			holders.erase(repeated.begin(), repeated.end());
			const size_t most = rows.size() + MostPatchedRows(drawList);
			const auto add = [&](ecs::Entity entity) {
				if (rows.size() <= most && drawable(entity)) rows.push_back(entity);
			};
			for (const ecs::Entity holder : holders) {
				if (!store.Alive(holder)) continue;
				add(holder);
				store.EachDescendant(holder, add);
				if (rows.size() > most) return false;
			}
			return true;
		}
	}

	PresentationSourceDamage CollectPresentationSourceDamage(
		ecs::Store &store, DrawList &drawList, size_t matching, size_t skeletons, size_t bones
	) {
		PresentationSourceDamage damage;
		damage.Full =
			!drawList.SourcesReady || skeletons != drawList.SkeletonCount || bones != drawList.BoneCount;
		const auto drawable = [&store, &drawList](ecs::Entity entity) {
			if (drawList.DrawableSourcesReady) {
				return std::binary_search(
					drawList.DrawableSourceIds.begin(), drawList.DrawableSourceIds.end(), entity.Id
				);
			}
			return PresentationSource::IsWorldDrawable(store, entity);
		};
		std::apply(
			[&](const auto &...source) { (source.Collect(store, drawList, drawable, damage), ...); },
			presentation_source_damage_detail::SOURCE_TABLE
		);
		// A script that makes sounds, marks or empty holders joins things to these components
		// all the time, and no row comes of it. Taken on a rebuild as well, so that what was
		// seen does not pile up.
		if (damage.Full || damage.Joined) {
			static const core::Name READER("render.DrawJoins");
			std::vector<ecs::Entity> joined;
			const bool complete = ecs::TakeMembership(store, READER, JoinedSources(), joined);
			damage.Full |= !complete;
			if (!damage.Full) {
				std::ranges::sort(joined, {}, &ecs::Entity::Id);
				const auto repeated = std::ranges::unique(joined, {}, &ecs::Entity::Id);
				joined.erase(repeated.begin(), repeated.end());
				std::ranges::copy_if(joined, std::back_inserter(damage.Members), [&](ecs::Entity entity) {
					return drawable(entity) || PresentationSource::IsWorldDrawable(store, entity);
				});
				damage.Full = damage.Members.size() > MostPatchedRows(drawList);
				ENGINE_DELTA_ROWS("render.draws.joined", joined.size(), damage.Members.size());
			}
		}
		// Taken on a rebuild too, for the same reason.
		if (damage.Full || damage.Inherited)
			damage.Full |= !AddInheriting(store, drawList, drawable, damage.Rows);
		// Taken on a rebuild as well, which starts the journal over, and with any
		// write, so that rows already seen do not pile up in it.
		if (damage.Full || damage.RowsWritten || damage.Inherited) {
			static const core::Name READER("render.DrawList");
			std::vector<ecs::Entity> cleared;
			const bool complete = ecs::TakeMembership(store, READER, {}, cleared, RowSources());
			if (damage.RowsCleared) {
				damage.Full |= !complete;
				for (const ecs::Entity entity : cleared)
					if (drawable(entity)) damage.Rows.push_back(entity);
			}
			std::ranges::sort(damage.Rows, {}, &ecs::Entity::Id);
			const auto repeated = std::ranges::unique(damage.Rows, {}, &ecs::Entity::Id);
			damage.Rows.erase(repeated.begin(), repeated.end());
		}
		// Inherited LOD rows follow the tree. A tree edit re-resolves only the rows
		// under an instance whose recorded parent changed; spawning or moving
		// anything else leaves every row alone.
		{
			store.Observe<ecs::Hierarchy>();
			DrawList::SourceRevision &seen = drawList.Revisions.Hierarchy;
			const DrawList::SourceRevision now{
				store.ComponentChangeVersion<ecs::Hierarchy>(),
				store.ComponentMembershipVersion<ecs::Hierarchy>()
			};
			const bool moved = now.Writes != seen.Writes || now.Membership != seen.Membership;
			if (drawList.SourcesReady && !damage.Full && moved && !drawList.LodResolvedParents.empty()) {
				// A clear since the last look loses which instances moved.
				if (store.ComponentClearedChangeVersion<ecs::Hierarchy>() > seen.Writes) {
					damage.Full = true;
				} else {
					ResolveMovedLodRows(store, drawList);
				}
			}
			seen = now;
		}
		// A previewed pose moves no row, so it is pose damage while a preview is
		// installed and on the frame after one, which draws the authored pose again.
		const auto *preview = store.Resource<scene::AnimationPreview>();
		const bool previewed = preview != nullptr && !preview->WorldFrames.empty();
		damage.Pose = damage.Pose || previewed || drawList.PreviewPosed;
		drawList.PreviewPosed = previewed;
		drawList.SourceEntityCount = matching;
		drawList.SkeletonCount = skeletons;
		drawList.BoneCount = bones;
		drawList.SourcesReady = true;
		if (damage.Full) drawList.DrawableSourcesReady = false;
		return damage;
	}
}
