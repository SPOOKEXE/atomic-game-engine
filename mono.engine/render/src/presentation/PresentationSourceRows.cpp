#include "presentation/PresentationSourceRows.hpp"

#include "presentation/PresentationSource.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/cameras/Visibility.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

namespace engine::render {
	namespace {
		uint32_t RowAt(const DrawList &drawList, size_t place) {
			return drawList.SourceRows.empty() ? static_cast<uint32_t>(place) : drawList.SourceRows[place];
		}

		// Rows looked up one at a time cost several times what a walk over the
		// columns does, so past this share of the list the walk is taken.
		constexpr size_t LOOKUP_SHARE = 8;
	}

	bool RefreshPresentationSourceRows(
		ecs::Store &store, DrawList &drawList, float alpha, size_t grain, bool moved, bool &changed
	) {
		using scene::Bounds;
		using scene::CharacterLimb;
		using scene::LocalTransparency;
		using scene::PreviousTransform;
		using scene::SurfaceAppearance;
		using scene::Tags;
		using scene::Transform;
		using scene::Visual;

		const size_t capacity = drawList.DrawableSourceOrder.size();
		if (!moved && drawList.SourceMoves.size() == capacity &&
			drawList.MovingSources * LOOKUP_SHARE < capacity) {
			ENGINE_PROFILE_CAT("update draw frames.moving", core::ProfileCategory::Simulation);
			size_t went = 0;
			for (size_t place = 0; place < capacity; place++) {
				if (drawList.SourceMoves[place] == 0) continue;
				const ecs::Entity source(drawList.DrawableSourceOrder[place]);
				const auto *transform = store.Get<Transform>(source);
				const auto *previous = store.Get<PreviousTransform>(source);
				if (transform == nullptr || previous == nullptr) return false;
				core::CFrame &frame = drawList.Instances[RowAt(drawList, place)].Frame;
				const core::CFrame presented = PresentedFrame(previous->Frame, transform->Frame, alpha);
				went += SamePresentedFrame(frame, presented) ? 0 : 1;
				frame = presented;
			}
			changed |= went > 0;
			drawList.RowsPlaced += drawList.MovingSources;
			ENGINE_DELTA_ROWS("render.draws.place", drawList.MovingSources, went);
			return true;
		}

		drawList.SourceMoves.assign(capacity, 0);
		std::atomic_size_t movingSources = 0;
		std::atomic_bool sourceOrderChanged = false;
		std::atomic_bool placed = false;
		scene::DrawInstance *const out = drawList.Instances.data();
		const auto write = [out, capacity, alpha, &drawList, &movingSources, &sourceOrderChanged, &placed](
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
			const uint64_t *const order = drawList.DrawableSourceOrder.data() + at;
			const uint32_t *const shown =
				drawList.SourceRows.empty() ? nullptr : drawList.SourceRows.data() + at;
			uint8_t *const moves = drawList.SourceMoves.data() + at;
			size_t foundMoving = 0;
			bool foundPlaced = false;
			for (size_t row = 0; row < rows; row++) {
				if (order[row] != entities[row].Id) {
					sourceOrderChanged.store(true, std::memory_order_relaxed);
					return;
				}
				const size_t slot = shown == nullptr ? at + row : shown[row];
				if (slot == DrawList::NO_ROW) continue;
				// The rows are public, and a frame must never land on another part.
				if (out[slot].Source != entities[row].Id) {
					sourceOrderChanged.store(true, std::memory_order_relaxed);
					return;
				}
				core::CFrame &frame = out[slot].Frame;
				const core::CFrame &target = transforms[row].Frame;
				if (SamePresentedFrame(previous[row].Frame, target)) {
					if (SamePresentedFrame(frame, target)) continue;
					frame = target;
				} else {
					moves[row] = 1;
					foundMoving++;
					frame = previous[row].Frame.NLerp(target, alpha);
				}
				foundPlaced = true;
			}
			if (foundMoving != 0) movingSources.fetch_add(foundMoving, std::memory_order_relaxed);
			if (foundPlaced) placed.store(true, std::memory_order_relaxed);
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
		drawList.MovingSources = movingSources.load(std::memory_order_relaxed);
		drawList.HasInterpolation = drawList.MovingSources != 0;
		drawList.RowsPlaced += loose + rigged;
		ENGINE_DELTA_ROWS("render.draws.place", loose + rigged, drawList.MovingSources);
		changed |= placed.load(std::memory_order_relaxed);
		return !sourceOrderChanged.load(std::memory_order_relaxed) && loose + rigged == capacity;
	}

	bool PatchPresentationSourceRows(
		const ecs::Store &store,
		DrawList &drawList,
		std::span<const ecs::Entity> sources,
		float alpha,
		bool &changed
	) {
		const std::vector<uint64_t> &ids = drawList.DrawableSourceIds;
		constexpr size_t FEW = 64;
		if (!drawList.DrawableSourcesReady || sources.size() > std::max(FEW, ids.size() / LOOKUP_SHARE))
			return false;
		ENGINE_PROFILE_CAT("patch draw rows", core::ProfileCategory::Simulation);
		size_t renewed = 0;
		for (const ecs::Entity source : sources) {
			const auto found = std::lower_bound(ids.begin(), ids.end(), source.Id);
			if (found == ids.end() || *found != source.Id) continue;
			const auto *transform = store.Get<scene::Transform>(source);
			const auto *previous = store.Get<scene::PreviousTransform>(source);
			if (transform == nullptr || previous == nullptr) return false;
			scene::DrawInstance made = PresentationSource::MakeDrawInstance(
				store, source, PresentedFrame(previous->Frame, transform->Frame, alpha)
			);
			drawList.RowsMade++;
			const uint32_t slot =
				RowAt(drawList, drawList.DrawableSourcePositions[static_cast<size_t>(found - ids.begin())]);
			if ((made.Transparency >= 1.0f) != (slot == DrawList::NO_ROW)) return false;
			if (slot == DrawList::NO_ROW) continue;
			if (const auto *reveal = store.Get<scene::LocalReveal>(source)) made.Reveal = reveal->Share;
			if (const auto *cut = store.Get<scene::PlacementCut>(source))
				made.Cuts = static_cast<uint16_t>(cut->Count);
			// What later steps of a collection wrote on the row. The skin run is not
			// kept: palettes are collected again after a patch.
			scene::DrawInstance &row = drawList.Instances[slot];
			if (row.Source != source.Id) return false;
			made.ObjectLabel = row.ObjectLabel;
			made.SemanticLabel = row.SemanticLabel;
			made.PartLabel = row.PartLabel;
			// A write of what was there is no new list, or all that follows would look at it again.
			if (std::memcmp(&row, &made, sizeof(row)) == 0) continue;
			row = made;
			changed = true;
			renewed++;
		}
		ENGINE_DELTA_ROWS("render.draws.patch", sources.size(), renewed);
		return true;
	}
}
