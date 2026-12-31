#include "presentation/PresentationSourceRows.hpp"

#include "presentation/PresentationSource.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Name.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/MembershipJournal.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/cameras/Visibility.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>

#include <algorithm>
#include <array>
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

		// Lists the sources that may stand somewhere else since the last call: those whose
		// placement was written, those that joined or left what is drawn, the bodies or the
		// limbs, and all bodies and limbs, which are moved by walks that mark no row.
		//
		// @return False when nobody kept that, or when it is no less work to look at all rows.
		bool ListPlaced(ecs::Store &store, size_t rows, std::vector<ecs::Entity> &placed) {
			static const core::Name READER("render.DrawPlaces");
			const std::array placements{
				ecs::Components::Of<scene::Transform>(), ecs::Components::Of<scene::PreviousTransform>()
			};
			const ecs::ComponentId motion = ecs::Components::Of<scene::Motion>();
			const std::array joined{
				motion, ecs::Components::Of<scene::CharacterLimb>(), ecs::Components::Of<scene::Rendered>()
			};
			const bool known = ecs::TakeMembership(store, READER, joined, placed, placements, motion);
			const auto few = [&](size_t more) { return (placed.size() + more) * LOOKUP_SHARE < rows; };
			const auto transforms = store.ChangedEntitiesOf<scene::Transform>();
			const auto previous = store.ChangedEntitiesOf<scene::PreviousTransform>();
			if (!known || !few(
							  transforms.size() + previous.size() + store.CountMatching<scene::Motion>() +
							  store.CountMatching<scene::CharacterLimb>()
						  ))
				return false;
			placed.insert(placed.end(), transforms.begin(), transforms.end());
			placed.insert(placed.end(), previous.begin(), previous.end());
			store.Each<const scene::Motion>([&](ecs::Entity entity, const scene::Motion &) {
				placed.push_back(entity);
			});
			store.Each<const scene::CharacterLimb>([&](ecs::Entity entity, const scene::CharacterLimb &) {
				placed.push_back(entity);
			});
			return true;
		}

		// Has the places of these sources looked at as if they were on their way.
		//
		// @return False when one of them needs a row it does not have, or the other way round.
		bool WatchPlaces(const ecs::Store &store, DrawList &drawList, std::span<const ecs::Entity> sources) {
			const std::vector<uint64_t> &ids = drawList.DrawableSourceIds;
			for (const ecs::Entity source : sources) {
				const auto found = std::lower_bound(ids.begin(), ids.end(), source.Id);
				const bool listed = found != ids.end() && *found == source.Id;
				if (listed != PresentationSource::IsWorldDrawable(store, source)) return false;
				if (!listed) continue;
				const uint32_t place =
					drawList.DrawableSourcePositions[static_cast<size_t>(found - ids.begin())];
				const uint32_t slot = RowAt(drawList, place);
				if (slot == DrawList::NO_ROW) continue;
				// Limbs stand after all other rows, each with the rig it belongs to.
				const auto *limb = store.Get<scene::CharacterLimb>(source);
				if (drawList.Instances[slot].Rig != (limb == nullptr ? 0 : limb->Root.Id)) return false;
				drawList.MovingSources += drawList.SourceMoves[place] == 0 ? 1 : 0;
				drawList.SourceMoves[place] = 1;
			}
			return true;
		}
	}

	bool RefreshPresentationSourceRows(
		ecs::Store &store,
		DrawList &drawList,
		float alpha,
		size_t grain,
		bool moved,
		bool &changed,
		WrittenRows &written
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
		bool few =
			drawList.SourceMoves.size() == capacity && drawList.MovingSources * LOOKUP_SHARE < capacity;
		if (moved) {
			static thread_local std::vector<ecs::Entity> placed;
			// Asked for even if the walk is taken, so that what was seen does not pile up.
			few = ListPlaced(store, capacity, placed) && few && drawList.DrawableSourcesReady;
			if (few && !WatchPlaces(store, drawList, placed)) return false;
		}
		if (few) {
			ENGINE_PROFILE_CAT("update draw frames.moving", core::ProfileCategory::Simulation);
			const size_t looked = drawList.MovingSources;
			const uint32_t listed = written.Count;
			size_t went = 0;
			for (size_t place = 0; place < capacity; place++) {
				if (drawList.SourceMoves[place] == 0) continue;
				const ecs::Entity source(drawList.DrawableSourceOrder[place]);
				const auto *transform = store.Get<Transform>(source);
				const auto *previous = store.Get<PreviousTransform>(source);
				if (transform == nullptr || previous == nullptr) return false;
				const uint32_t slot = RowAt(drawList, place);
				scene::DrawInstance &row = drawList.Instances[slot];
				if (row.Source != source.Id) return false;
				const core::CFrame presented = PresentedFrame(previous->Frame, transform->Frame, alpha);
				if (!SamePresentedFrame(row.Frame, presented)) {
					row.Frame = presented;
					written.Add(slot);
					went++;
				}
				// Only a call that knows what was written may let go of a row: a limb that
				// stands for a tick is moved on without a mark.
				if (moved && SamePresentedFrame(previous->Frame, transform->Frame)) {
					drawList.SourceMoves[place] = 0;
					drawList.MovingSources--;
				}
			}
			changed |= went > 0;
			if (listed <= WrittenRows::MOST && written.Count > WrittenRows::MOST) {
				written.Count = listed;
				written.Moved = true;
			}
			drawList.HasInterpolation = drawList.MovingSources != 0;
			drawList.RowsPlaced += looked;
			ENGINE_DELTA_ROWS("render.draws.place", looked, went);
			return true;
		}

		drawList.SourceMoves.assign(capacity, 0);
		// The rows that got another place, for those who read only what was written. Each
		// batch adds its own in one go. More than a list can tell are only counted.
		struct {
			std::array<uint32_t, WrittenRows::MOST> Rows;
			std::atomic_size_t Count = 0;
		} placed;
		std::atomic_size_t movingSources = 0;
		std::atomic_bool sourceOrderChanged = false;
		scene::DrawInstance *const out = drawList.Instances.data();
		// A source that woke or slept stands in another table of the world, and all behind it
		// one place further on. The list keeps its order, and such a source is looked up.
		const auto placeOf = [&drawList](uint64_t source, size_t guess) -> size_t {
			const std::vector<uint64_t> &order = drawList.DrawableSourceOrder;
			if (guess < order.size() && order[guess] == source) return guess;
			const std::vector<uint64_t> &ids = drawList.DrawableSourceIds;
			const auto found = std::lower_bound(ids.begin(), ids.end(), source);
			if (!drawList.DrawableSourcesReady || found == ids.end() || *found != source) return order.size();
			return drawList.DrawableSourcePositions[static_cast<size_t>(found - ids.begin())];
		};
		const auto write =
			[out, capacity, alpha, &drawList, &movingSources, &sourceOrderChanged, &placed, &placeOf](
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
				const uint64_t *const order = drawList.DrawableSourceOrder.data();
				const uint32_t *const shown =
					drawList.SourceRows.empty() ? nullptr : drawList.SourceRows.data();
				uint8_t *const moves = drawList.SourceMoves.data();
				size_t place = at;
				size_t foundMoving = 0;
				std::array<uint32_t, WrittenRows::MOST> found;
				size_t foundPlaced = 0;
				for (size_t row = 0; row < rows; row++, place++) {
					if (place >= capacity || order[place] != entities[row].Id) {
						place = placeOf(entities[row].Id, at + row);
						if (place >= capacity) {
							sourceOrderChanged.store(true, std::memory_order_relaxed);
							return;
						}
					}
					const size_t slot = shown == nullptr ? place : shown[place];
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
						moves[place] = 1;
						foundMoving++;
						frame = previous[row].Frame.NLerp(target, alpha);
					}
					if (foundPlaced < found.size()) found[foundPlaced] = static_cast<uint32_t>(slot);
					foundPlaced++;
				}
				if (foundMoving != 0) movingSources.fetch_add(foundMoving, std::memory_order_relaxed);
				if (foundPlaced == 0) return;
				const size_t before = placed.Count.fetch_add(foundPlaced, std::memory_order_relaxed);
				if (before + foundPlaced <= placed.Rows.size())
					std::copy_n(found.begin(), foundPlaced, placed.Rows.begin() + before);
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
		const size_t went = placed.Count.load(std::memory_order_relaxed);
		changed |= went != 0;
		if (written.Count + went <= WrittenRows::MOST) {
			for (size_t at = 0; at < went; at++)
				written.Add(placed.Rows[at]);
		} else
			written.Moved = true;
		return !sourceOrderChanged.load(std::memory_order_relaxed) && loose + rigged == capacity;
	}

	bool PatchPresentationSourceRows(
		const ecs::Store &store,
		DrawList &drawList,
		std::span<const ecs::Entity> sources,
		float alpha,
		bool &changed,
		WrittenRows &written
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
			written.Add(slot);
			changed = true;
			renewed++;
		}
		ENGINE_DELTA_ROWS("render.draws.patch", sources.size(), renewed);
		return true;
	}
}
