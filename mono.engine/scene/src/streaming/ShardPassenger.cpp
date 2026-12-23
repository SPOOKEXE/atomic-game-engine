#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/streaming/ShardGhosts.hpp>
#include <engine/scene/streaming/ShardPassenger.hpp>
#include <engine/scene/streaming/StreamingRegions.hpp>
#include <engine/scene/streaming/WorldShard.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

namespace engine::scene {

	std::vector<uint32_t> ShardsNear(const ecs::Store &store, const core::Vector3 &position, float distance) {
		const auto *shard = store.Resource<WorldShard>();
		if (shard == nullptr || !(distance > 0.0f)) return {};
		const world::CellSpace space = StreamingSpaceOf(store);
		const core::Vector3 size = space.Grid().Size;
		// Every cell on the way out, or a few samples of it where cells are small.
		constexpr int MOST_STEPS = 8;
		const auto along = [&](float cell) {
			const int steps =
				std::clamp(static_cast<int>(std::ceil(distance / std::max(cell, 1.0f))), 1, MOST_STEPS);
			return std::pair(steps, distance / static_cast<float>(steps));
		};
		const auto [wide, stepX] = along(size.X);
		const auto [high, stepY] = along(size.Y);
		const auto [deep, stepZ] = along(size.Z);
		std::vector<std::pair<float, uint32_t>> found;
		for (int x = -wide; x <= wide; x++)
			for (int y = -high; y <= high; y++)
				for (int z = -deep; z <= deep; z++) {
					const core::Vector3 away{
						static_cast<float>(x) * stepX,
						static_cast<float>(y) * stepY,
						static_cast<float>(z) * stepZ
					};
					const float far = away.Magnitude();
					if (far > distance) continue;
					const auto cell = space.OwnerOf(position + away);
					// What is outside every cell is the home shard's.
					const uint32_t owner = cell ? shard->Table.OwnerOf(*cell, space).Shard : 0;
					if (owner == shard->Shard) continue;
					const auto known =
						std::ranges::find(found, owner, [](const auto &entry) { return entry.second; });
					if (known == found.end())
						found.emplace_back(far, owner);
					else
						known->first = std::min(known->first, far);
				}
		// Whoever is in a cell that goes has to go ahead of it.
		if (shard->Leaving && shard->Leaving->Busy && space.OwnerOf(position) == shard->Leaving->Unit)
			found.emplace_back(-1.0f, *shard->Leaving->Busy);
		std::ranges::sort(found);
		std::vector<uint32_t> shards;
		for (const auto &entry : found)
			if (std::ranges::find(shards, entry.second) == shards.end()) shards.push_back(entry.second);
		return shards;
	}

	bool IsHere(const ecs::Store &store, ecs::Entity instance) {
		return store.Alive(instance) && store.ClassOf(instance).IsValid() && !store.Has<ShardGhost>(instance);
	}

	bool IsSealed(const ecs::Store &store, ecs::Entity instance) {
		const auto *shard = store.Resource<WorldShard>();
		return shard != nullptr && std::ranges::any_of(shard->Sealed, [&](const SealedSet &set) {
				   return std::ranges::find(set.Handles, instance.Id) != set.Handles.end();
			   });
	}

	ecs::Entity PassengerOf(
		const ecs::Store &store,
		const std::array<std::byte, 32> &token,
		const std::array<uint8_t, 32> &identity
	) {
		ecs::Entity found = ecs::NULL_ENTITY;
		store.EachChild(PlayersOf(store), [&](ecs::Entity player) {
			const auto *held = store.Get<ShardPassenger>(player);
			if (held == nullptr) return;
			const ShardPassenger &passenger = *held;
			// All of it is always read, so the time it takes says nothing of the token.
			unsigned difference = 0;
			for (size_t at = 0; at < token.size(); at++)
				difference |= std::to_integer<unsigned>(passenger.Token[at] ^ token[at]);
			if (difference == 0 && passenger.Identity == identity) found = player;
		});
		return found;
	}

	void RegisterShardPassengerComponent() {
		ecs::Components::Register<ShardPassenger>("scene.ShardPassenger");
	}
}
