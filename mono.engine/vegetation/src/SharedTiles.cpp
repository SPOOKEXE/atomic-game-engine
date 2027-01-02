#include "SharedTiles.hpp"

#include <algorithm>
#include <map>
#include <mutex>
#include <tuple>
#include <utility>

namespace engine::vegetation {

	TileClaim ClaimTile(uint64_t rules, ChunkKey key, bool fine) {
		static std::mutex guard;
		static std::map<std::tuple<uint64_t, ChunkKey, bool>, std::weak_ptr<TilePlants>> tiles;
		// Once there are this many, those nobody holds are dropped.
		static size_t sweep = 1024;
		const std::lock_guard lock(guard);
		if (tiles.size() >= sweep) {
			std::erase_if(tiles, [](const auto &entry) { return entry.second.expired(); });
			sweep = std::max<size_t>(1024, tiles.size() * 2);
		}
		std::weak_ptr<TilePlants> &held = tiles[{rules, key, fine}];
		if (std::shared_ptr<TilePlants> plants = held.lock()) return {std::move(plants), false};
		auto plants = std::make_shared<TilePlants>();
		held = plants;
		return {std::move(plants), true};
	}
}
