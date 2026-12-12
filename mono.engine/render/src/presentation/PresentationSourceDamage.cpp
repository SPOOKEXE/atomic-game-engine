#include "presentation/PresentationSourceDamage.hpp"

#include "presentation/PresentationSourceDamageTable.hpp"

#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/cameras/Visibility.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/characters/Skinning.hpp>

#include <algorithm>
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
	}

	PresentationSourceDamage CollectPresentationSourceDamage(
		ecs::Store &store, DrawList &drawList, size_t matching, size_t skeletons, size_t bones
	) {
		PresentationSourceDamage damage;
		damage.Full = !drawList.SourcesReady || matching != drawList.SourceEntityCount ||
					  skeletons != drawList.SkeletonCount || bones != drawList.BoneCount;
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
