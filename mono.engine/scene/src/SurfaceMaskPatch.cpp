// Paint as a difference: the tiles one edit changed, as text.
//
// An editor keeps one of these for each stroke and sends it to the others
// working on the same game. The whole paint of a large terrain would be
// megabytes a stroke, and would put back what somebody else painted meanwhile.

#include "SurfaceMaskCodec.hpp"
#include "SurfaceMaskGrid.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/SurfaceMasks.hpp>

#include <algorithm>
#include <string>

namespace engine::scene {
	namespace {
		bool SameGrid(const SurfaceMasks &one, const SurfaceMasks &other) {
			return one.CellSize == other.CellSize && one.PaintedSize == other.PaintedSize;
		}

		// Walks two layers by key, either of which may be missing, and calls
		// `body(key, tile or null, tile or null)`.
		template <class Body>
		void EachTilePair(const SurfaceMaskLayer *one, const SurfaceMaskLayer *other, Body &&body) {
			const size_t ones = one != nullptr ? one->Keys.size() : 0;
			const size_t others = other != nullptr ? other->Keys.size() : 0;
			size_t left = 0, right = 0;
			while (left < ones || right < others) {
				const bool takesLeft =
					left < ones && (right == others || one->Keys[left] <= other->Keys[right]);
				const bool takesRight =
					right < others && (left == ones || other->Keys[right] <= one->Keys[left]);
				const uint64_t key = takesLeft ? one->Keys[left] : other->Keys[right];
				body(
					key, takesLeft ? &one->Tiles[left] : nullptr, takesRight ? &other->Tiles[right] : nullptr
				);
				left += takesLeft ? 1 : 0;
				right += takesRight ? 1 : 0;
			}
		}

		// The tiles of `after` that `before` has otherwise, a bare one for each
		// tile that is gone.
		SurfaceMaskLayer
		ChangedTiles(const core::Name &mask, const SurfaceMaskLayer *before, const SurfaceMaskLayer *after) {
			SurfaceMaskLayer changed;
			changed.Mask = mask;
			EachTilePair(before, after, [&](uint64_t key, const MaskTile *was, const MaskTile *is) {
				if (was != nullptr && is != nullptr && *was == *is) return;
				changed.Keys.push_back(key);
				changed.Tiles.push_back(is != nullptr ? *is : MaskTile{});
			});
			return changed;
		}
	}

	std::string SurfaceMaskPatch(const SurfaceMasks *before, const SurfaceMasks *after) {
		ENGINE_PROFILE("surface mask patch");
		if (before == nullptr && after == nullptr) return {};
		// An unpainted instance has the default cells and whatever size is asked.
		SurfaceMasks bare;
		bare.PaintedSize = (after != nullptr ? after : before)->PaintedSize;
		const SurfaceMasks &from = before != nullptr ? *before : bare;
		const SurfaceMasks &to = after != nullptr ? *after : bare;
		if (!SameGrid(from, to)) return after != nullptr ? detail::SaveMasks(*after) : std::string{};

		SurfaceMasks patch;
		patch.CellSize = to.CellSize;
		patch.PaintedSize = to.PaintedSize;
		const auto add = [&](const core::Name &mask) {
			SurfaceMaskLayer changed = ChangedTiles(mask, from.Find(mask), to.Find(mask));
			if (SurfaceMaskLayer *layer =
					changed.Keys.empty() ? nullptr : detail::LayerForWriting(patch, mask))
				*layer = std::move(changed);
		};
		for (const SurfaceMaskLayer &layer : to.Layers)
			add(layer.Mask);
		for (const SurfaceMaskLayer &layer : from.Layers)
			if (to.Find(layer.Mask) == nullptr) add(layer.Mask);
		return detail::SavePatch(patch);
	}

	namespace detail {
		bool ApplyMaskPatch(ecs::Store &store, ecs::Entity instance, const SurfaceMasks &patch) {
			const SurfaceMasks *held = store.Get<SurfaceMasks>(instance);
			if (held != nullptr && !SameGrid(*held, patch)) return false;
			SurfaceMasks masks;
			if (held != nullptr) {
				masks = *held;
			} else {
				masks.CellSize = patch.CellSize;
				masks.PaintedSize = patch.PaintedSize;
			}
			for (const SurfaceMaskLayer &change : patch.Layers) {
				if (!RegisterSurfaceMask(store, change.Mask)) return false;
				SurfaceMaskLayer merged;
				merged.Mask = change.Mask;
				EachTilePair(
					masks.Find(change.Mask),
					&change,
					[&](uint64_t key, const MaskTile *was, const MaskTile *is) {
						const MaskTile &tile = is != nullptr ? *is : *was;
						if (tile == MaskTile{}) return;
						merged.Keys.push_back(key);
						merged.Tiles.push_back(tile);
					}
				);
				if (merged.Keys.empty()) {
					std::erase_if(masks.Layers, [&](const SurfaceMaskLayer &layer) {
						return layer.Mask == change.Mask;
					});
					continue;
				}
				SurfaceMaskLayer *into = LayerForWriting(masks, change.Mask);
				if (into == nullptr) return false;
				merged.Revision = TakeMaskRevision(store);
				*into = std::move(merged);
			}
			if (TilesOf(masks) > MAXIMUM_MASK_TILES) return false;
			StoreMasks(store, instance, std::move(masks));
			return true;
		}
	}
}
