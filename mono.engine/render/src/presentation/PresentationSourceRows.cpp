#include "presentation/PresentationSourceRows.hpp"

#include "presentation/PresentationSource.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/cameras/Visibility.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>

#include <algorithm>
#include <atomic>

namespace engine::render {
	size_t RefreshPresentationSourceRows(ecs::Store &store, DrawList &drawList, float alpha, size_t grain) {
		using scene::Bounds;
		using scene::CharacterLimb;
		using scene::LocalTransparency;
		using scene::PreviousTransform;
		using scene::SurfaceAppearance;
		using scene::Tags;
		using scene::Transform;
		using scene::Visual;

		std::atomic_bool hasInterpolation = false;
		std::atomic_bool sourceOrderChanged = false;
		scene::DrawInstance *const out = drawList.Instances.data();
		const size_t capacity = drawList.Instances.size();
		const auto write = [out, capacity, alpha, &hasInterpolation, &sourceOrderChanged](
							   size_t base,
							   size_t first,
							   size_t rows,
							   const ecs::Entity *entities,
							   const Transform *transforms,
							   const PreviousTransform *previous
						   ) {
			const size_t at = base + first;
			if (at >= capacity) return;
			rows = std::min(rows, capacity - at);
			bool foundInterpolation = false;
			for (size_t row = 0; row < rows; row++) {
				if (out[at + row].Source != entities[row].Id) {
					sourceOrderChanged.store(true, std::memory_order_relaxed);
					continue;
				}
				const bool moving = !SamePresentedFrame(previous[row].Frame, transforms[row].Frame);
				foundInterpolation |= moving;
				out[at + row].Frame =
					moving ? previous[row].Frame.NLerp(transforms[row].Frame, alpha) : transforms[row].Frame;
			}
			if (foundInterpolation) hasInterpolation.store(true, std::memory_order_relaxed);
		};

		size_t loose = 0;
		{
			ENGINE_PROFILE_CAT("update draw frames.loose query/join", core::ProfileCategory::Simulation);
			loose = PresentationSource::QueryWorldDrawables(store)
						.Without<CharacterLimb>()
						.EachBatchEntitiesParallel(
							[&write](
								size_t first,
								size_t rows,
								const ecs::Entity *entities,
								const Transform *transforms,
								const PreviousTransform *previous,
								const Bounds *,
								const Visual *,
								const SurfaceAppearance *,
								const Tags *,
								const LocalTransparency *
							) { write(0, first, rows, entities, transforms, previous); },
							grain
						);
		}
		size_t rigged = 0;
		{
			ENGINE_PROFILE_CAT("update draw frames.rigged query/join", core::ProfileCategory::Simulation);
			rigged = PresentationSource::QueryRiggedWorldDrawables(store).EachBatchEntitiesParallel(
				[&write, loose](
					size_t first,
					size_t rows,
					const ecs::Entity *entities,
					const Transform *transforms,
					const PreviousTransform *previous,
					const Bounds *,
					const Visual *,
					const SurfaceAppearance *,
					const Tags *,
					const LocalTransparency *,
					const CharacterLimb *
				) { write(loose, first, rows, entities, transforms, previous); },
				grain
			);
		}
		drawList.HasInterpolation = hasInterpolation.load(std::memory_order_relaxed);
		return sourceOrderChanged.load(std::memory_order_relaxed) ? 0 : loose + rigged;
	}
}
