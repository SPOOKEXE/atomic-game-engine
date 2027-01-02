#include "scatter/CoatDraws.hpp"

#include "ContentHash.hpp"

#include <engine/core/Profiling.hpp>

#include <algorithm>
#include <cmath>
#include <numeric>

namespace engine::render {
	uint32_t CoatSeen::LayerStep() const {
		return static_cast<uint32_t>(std::ceil(std::log2(Layers + 1.0f)));
	}

	bool CoatSeen::Joins(const CoatSeen &other) const {
		return Pieces == other.Pieces && Blurred == other.Blurred && LayerStep() == other.LayerStep();
	}

	void CoatSeen::Take(const CoatSeen &other) {
		Layers = std::max(Layers, other.Layers);
		Pixels = std::max(Pixels, other.Pixels);
		Distance = std::min(Distance, other.Distance);
	}

	size_t CoatDraws::KeyHash::operator()(const Key &key) const {
		return ContentHash().Add(key.Pieces).Add(uint64_t(key.Look) << 32u | key.Kind).Value();
	}

	void CoatDraws::Clear() {
		Parts.clear();
		Draws.clear();
		Order.clear();
		Known.clear();
	}

	void CoatDraws::Add(uint32_t look, uint32_t slot, const CoatSeen &seen) {
		const Key key{seen.Pieces, look, seen.LayerStep() * 2u + (seen.Blurred ? 1u : 0u)};
		// Neighbours mostly go together.
		uint32_t draw = Parts.empty() ? 0 : Parts.back().Draw;
		if (Parts.empty() || key != LastKey) {
			const auto [known, fresh] = Known.try_emplace(key, static_cast<uint32_t>(Draws.size()));
			if (fresh) Draws.push_back({.Look = look, .Seen = seen});
			draw = known->second;
			LastKey = key;
		}
		Draws[draw].Seen.Take(seen);
		++Draws[draw].Count;
		Parts.push_back({draw, slot, seen.Distance});
	}

	std::span<const CoatDraws::Draw> CoatDraws::Sort() {
		ENGINE_PROFILE_CAT("coat draws.sort", core::ProfileCategory::Render);
		// `Places` first says which draw comes where, and then where the next part of each goes.
		Places.resize(Draws.size());
		std::iota(Places.begin(), Places.end(), 0u);
		std::ranges::sort(Places, [this](uint32_t left, uint32_t right) {
			const float a = Draws[left].Seen.Distance, b = Draws[right].Seen.Distance;
			return a != b ? a < b : left < right;
		});
		Sorted.clear();
		uint32_t first = 0;
		for (const uint32_t draw : Places) {
			Sorted.push_back(Draws[draw]);
			Sorted.back().First = first;
			first += Draws[draw].Count;
		}
		for (size_t place = 0; place < Sorted.size(); ++place)
			Draws[Places[place]].First = Sorted[place].First;
		// Each part goes to the next place of its draw, so those of one draw stay in the order they
		// came in. Only what has depth of its own is worth sorting by distance: skins hide each other
		// as plain parts do.
		for (size_t draw = 0; draw < Draws.size(); ++draw)
			Places[draw] = Draws[draw].First;
		Placed.resize(Parts.size());
		for (const Part &part : Parts)
			Placed[Places[part.Draw]++] = part;
		for (const Draw &draw : Sorted)
			if (draw.Seen.Layers > 0.0f)
				std::ranges::sort(
					std::span(Placed).subspan(draw.First, draw.Count),
					[](const Part &left, const Part &right) {
						return left.Distance != right.Distance ? left.Distance < right.Distance
															   : left.Slot < right.Slot;
					}
				);
		Order.resize(Placed.size());
		std::ranges::transform(Placed, Order.begin(), &Part::Slot);
		return Sorted;
	}
}
