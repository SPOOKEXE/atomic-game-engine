#include "presentation/PresentationSourceOrder.hpp"

#include "presentation/PresentationSource.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/scene/environment/PhysicalParticleField.hpp>
#include <engine/scene/lod/InheritedLod.hpp>

#include <algorithm>

namespace engine::render {
	void FinalizePresentationSourceRows(ecs::Store &store, DrawList &drawList, bool removeFullyTransparent) {
		// An ancestor walk a row, paid only when a world holds a LOD, hider or effect row.
		if (PresentationSource::AnyRenderState(store)) {
			for (scene::DrawInstance &instance : drawList.Instances) {
				PresentationSource::ApplyOptionalRenderState(store, ecs::Entity(instance.Source), instance);
			}
		}
		if (store.CountMatching<scene::LocalReveal>() != 0) {
			for (scene::DrawInstance &instance : drawList.Instances) {
				const auto *reveal = store.Get<scene::LocalReveal>(ecs::Entity(instance.Source));
				instance.Reveal = reveal != nullptr ? reveal->Share : 0.0f;
			}
		}
		if (store.CountMatching<scene::PlacementCut>() != 0) {
			for (scene::DrawInstance &instance : drawList.Instances) {
				const auto *cut = store.Get<scene::PlacementCut>(ecs::Entity(instance.Source));
				instance.Cuts = cut != nullptr ? static_cast<uint16_t>(cut->Count) : 0;
			}
		}
		// The ancestry those rows resolved against, so a later tree edit can be
		// answered for the rows it moved rather than by rebuilding every row.
		drawList.LodResolvedParents.clear();
		if (scene::AnyInheritedLod(store)) {
			for (const scene::DrawInstance &instance : drawList.Instances) {
				PresentationSource::RecordLodAncestry(
					store, ecs::Entity(instance.Source), drawList.LodResolvedParents
				);
			}
		}
		// A rebuild that walked the same rows in the same order keeps its sorted set.
		const bool sameOrder =
			drawList.DrawableSourceOrder.size() == drawList.Instances.size() &&
			std::equal(
				drawList.Instances.begin(),
				drawList.Instances.end(),
				drawList.DrawableSourceOrder.begin(),
				[](const scene::DrawInstance &instance, uint64_t id) { return instance.Source == id; }
			);
		if (!sameOrder) {
			drawList.DrawableSourceOrder.clear();
			drawList.DrawableSourceOrder.reserve(drawList.Instances.size());
			for (const scene::DrawInstance &instance : drawList.Instances) {
				drawList.DrawableSourceOrder.push_back(instance.Source);
			}
			drawList.DrawableSourceIds.assign(
				drawList.DrawableSourceOrder.begin(), drawList.DrawableSourceOrder.end()
			);
			std::sort(drawList.DrawableSourceIds.begin(), drawList.DrawableSourceIds.end());
			drawList.DrawableSourceIds.erase(
				std::unique(drawList.DrawableSourceIds.begin(), drawList.DrawableSourceIds.end()),
				drawList.DrawableSourceIds.end()
			);
		}
		drawList.DrawableSourcesReady = true;
		if (removeFullyTransparent) {
			std::erase_if(drawList.Instances, [](const scene::DrawInstance &instance) {
				return instance.Transparency >= 1.0f;
			});
		}
	}

	bool AppendPresentationDerivedRows(ecs::Store &store, DrawList &drawList) {
		// Physical particles move every step and are never source rows, so
		// they ride along with the per-collection rows.
		const size_t before = drawList.Instances.size();
		scene::AppendPhysicalParticleRows(store, drawList.Instances);
		return drawList.Instances.size() != before;
	}
}
